// Тесты ядра (экран, прокрутка, выделение, раскладка). Запускаются на любой ОС.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "../src/layout.h"
#include "../src/terminal_screen.h"

static int checks = 0, failures = 0;
#define CHECK(condition) \
    do { checks++; if (!(condition)) { failures++; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); } } while (0)

static void feed(TerminalScreen& screen, const std::string& text) { screen.feed(text.data(), text.size()); }

static std::string line_text(TerminalScreen& screen, int64_t line) {
    screen.select({line, 0}, {line, screen.columns() - 1});
    std::string text = screen.selected_text();
    screen.clear_selection();
    return text;
}

static void test_cyrillic_and_split_utf8() {
    TerminalScreen screen(5, 20, 100);
    std::string text = "Привет, мир";
    for (char byte : text) screen.feed(&byte, 1);  // UTF-8 разрезан между порциями
    CHECK(line_text(screen, 0) == text);
    CHECK(screen.cursor().col == 11);
}

static void test_scrollback() {
    TerminalScreen screen(4, 20, 10);
    for (int i = 0; i < 30; i++) feed(screen, "line" + std::to_string(i) + "\r\n");
    CHECK(screen.scrollback_size() == 10);
    CHECK(screen.live_top() == 27);
    CHECK(screen.first_line() == 17);
    CHECK(line_text(screen, 17) == "line17");
    CHECK(line_text(screen, 29) == "line29");
    screen.scroll_by(3);
    int64_t before = screen.view_top();
    feed(screen, "x\r\n");
    CHECK(screen.view_top() == before);       // вид не уезжает при новом выводе
    screen.scroll_by(1000);
    CHECK(screen.scroll_offset() == 10);
    screen.scroll_by(-1000);
    CHECK(screen.scroll_offset() == 0);
    int64_t live = screen.live_top();
    feed(screen, "\x1b[3J");
    CHECK(screen.scrollback_size() == 0 && screen.live_top() == live);
}

static void test_selection() {
    TerminalScreen screen(5, 10, 100);
    feed(screen, "abcdefghijKLM\r\nдва слова\r\n");
    screen.select({0, 0}, {2, 9});
    CHECK(screen.selected_text() == "abcdefghijKLM\nдва слова");  // перенос склеен
    screen.select({2, 2}, {2, 0});
    CHECK(screen.selected_text() == "два");
    screen.select_word({2, 6});
    CHECK(screen.selected_text() == "слова");
    CHECK(screen.is_selected({2, 5}) && !screen.is_selected({2, 3}));
    for (int i = 0; i < 20; i++) feed(screen, "\r\n");
    CHECK(screen.selected_text() == "слова");  // выделение едет вместе с текстом
    screen.select_line(2);
    CHECK(screen.selected_text() == "два слова");
}

static void test_alternate_screen() {
    TerminalScreen screen(3, 10, 100);
    feed(screen, "main");
    feed(screen, "\x1b[?1049h");
    CHECK(screen.alternate_screen());
    for (int i = 0; i < 10; i++) feed(screen, "alt\r\n");
    CHECK(screen.scrollback_size() == 0);
    feed(screen, "\x1b[?1049l");
    CHECK(!screen.alternate_screen() && line_text(screen, 0) == "main");
}

static void test_colors_and_title() {
    TerminalScreen screen(3, 10, 100);
    feed(screen, "\x1b[31mR\x1b[0mN\x1b[38;2;1;2;3mT\x1b]0;Заголовок\x07");
    std::vector<Cell> cells;
    screen.read_line(0, cells);
    CHECK(cells[0].foreground == (197u | 15u << 8 | 31u << 16));
    CHECK(cells[1].foreground == kDefaultColor);
    CHECK(cells[2].foreground == (1u | 2u << 8 | 3u << 16));
    CHECK(screen.title() == "Заголовок");
}

static void test_input_encoding() {
    TerminalScreen screen(5, 20, 0);
    std::string sent;
    screen.on_send = [&](const char* bytes, size_t length) { sent.append(bytes, length); };
    auto take = [&] { std::string copy = sent; sent.clear(); return copy; };
    screen.send_key(VTERM_KEY_UP, VTERM_MOD_NONE);       CHECK(take() == "\x1b[A");
    screen.send_key(VTERM_KEY_RIGHT, VTERM_MOD_CTRL);    CHECK(take() == "\x1b[1;5C");
    screen.send_key(VTERM_KEY_BACKSPACE, VTERM_MOD_NONE); CHECK(take() == "\x7f");
    screen.send_key(VTERM_KEY_BACKSPACE, VTERM_MOD_CTRL); CHECK(take() == "\b");
    screen.send_key(VTERM_KEY_ENTER, VTERM_MOD_SHIFT);   CHECK(take() == "\r");
    screen.send_key(VTERM_KEY_TAB, VTERM_MOD_SHIFT);     CHECK(take() == "\x1b[Z");
    feed(screen, "\x1b[?1h");
    screen.send_key(VTERM_KEY_UP, VTERM_MOD_NONE);       CHECK(take() == "\x1bOA");
    screen.send_char(0x44F, false);                      CHECK(take() == "я");
    screen.send_char('b', true);                         CHECK(take() == "\x1b" "b");
    screen.paste(U"а\r\nб\nв\x1b[31m");                  CHECK(take() == "а\rб\rв[31m");
    feed(screen, "\x1b[?2004h");
    screen.paste(U"x");                                  CHECK(take() == "\x1b[200~x\x1b[201~");
    feed(screen, "\x1b[c");                              CHECK(!take().empty());  // ответ на DA1
}

static void test_resize() {
    TerminalScreen screen(10, 20, 100);
    for (int i = 0; i < 9; i++) feed(screen, "r" + std::to_string(i) + "\r\n");
    screen.resize(4, 20);
    CHECK(screen.rows() == 4 && screen.scrollback_size() == 6);
    screen.resize(10, 20);
    CHECK(screen.scrollback_size() == 6);  // строки не возвращаются на экран
    CHECK(line_text(screen, 0) == "r0");
}

static void test_random_input_and_resize() {
    std::srand(1);
    TerminalScreen screen(10, 20, 50);
    const char* sequences[] = {"\x1b[2J", "\x1b[H", "\x1b[?1049h", "\x1b[?1049l", "\x1b[5;3r", "\x1b[r",
                               "\x1b[10L", "\x1b[3M", "\r\n", "漢字", "é", "\x1b[7m", "\x1b[99;99H", "\x1b#8", "\x1b[3J"};
    std::vector<Cell> cells;
    for (int i = 0; i < 40000; i++) {
        int choice = std::rand() % 20;
        if (choice < 15) feed(screen, sequences[choice]);
        else if (choice < 18) { char byte = static_cast<char>(std::rand()); screen.feed(&byte, 1); }
        else screen.resize(1 + std::rand() % 30, 2 + std::rand() % 60);
        if (i % 7 == 0) {
            screen.scroll_by(std::rand() % 20 - 10);
            for (int row = 0; row < screen.rows(); row++) screen.read_line(screen.view_top() + row, cells);
            screen.select({screen.first_line() - 3, 1}, {screen.live_top() + 50, 5});
            (void)screen.selected_text();
        }
    }
    CHECK(screen.scrollback_size() <= 50);
}

static void test_layout() {
    Layout layout;
    layout.set_metrics(80, 50, 4);
    layout.set_root(1);
    layout.arrange({0, 0, 804, 604});
    CHECK(layout.split(1, SplitKind::kLeftRight, 2));   // 1 | 2
    CHECK(layout.split(2, SplitKind::kTopBottom, 3));   // 1 | 2 / 3
    CHECK(layout.rect_of(1).right == 400 && layout.rect_of(2).left == 404);
    CHECK(layout.rect_of(2).bottom == 300 && layout.rect_of(3).top == 304);
    CHECK(layout.neighbour(1, Direction::kRight) == 2 || layout.neighbour(1, Direction::kRight) == 3);
    CHECK(layout.neighbour(3, Direction::kLeft) == 1);
    CHECK(layout.neighbour(3, Direction::kUp) == 2);
    CHECK(layout.neighbour(3, Direction::kDown) == 0);
    CHECK(layout.move_divider_by_key(3, Direction::kLeft, 50));
    CHECK(layout.rect_of(1).width() == 350);
    CHECK(layout.divider_at(352, 10, 2) != nullptr);
    CHECK(layout.divider_at(100, 100, 2) == nullptr);
    layout.drag_divider(layout.divider_at(352, 10, 2), 5, 10);
    CHECK(layout.rect_of(1).width() == 80);             // минимум
    CHECK(!layout.split(1, SplitKind::kLeftRight, 9));  // слишком мала
    CHECK(layout.pane_at(700, 500) == 3);
    layout.arrange({0, 0, 30, 20});                     // меньше минимума
    layout.arrange({0, 0, 804, 604});
    CHECK(layout.close(2) == 3);
    CHECK(layout.rect_of(3).height() == 604);
    CHECK(layout.close(1) == 3 && layout.rect_of(3).width() == 804);
    CHECK(layout.close(3) == 0 && layout.pane_ids().empty());
}

int main() {
    test_cyrillic_and_split_utf8();
    test_scrollback();
    test_selection();
    test_alternate_screen();
    test_colors_and_title();
    test_input_encoding();
    test_resize();
    test_random_input_and_resize();
    test_layout();
    std::printf("checks=%d failures=%d\n", checks, failures);
    return failures != 0;
}
