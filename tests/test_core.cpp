// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Core tests (screen, scrollback, selection, layout). Run on any OS.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "../src/language.h"
#include "../src/layout.h"
#include "../src/session.h"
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
    for (char byte : text) screen.feed(&byte, 1);  // UTF-8 split between chunks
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
    CHECK(screen.view_top() == before);       // new output does not move the view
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
    CHECK(screen.selected_text() == "abcdefghijKLM\nдва слова");  // wrapped line is joined
    screen.select({2, 2}, {2, 0});
    CHECK(screen.selected_text() == "два");
    screen.select_word({2, 6});
    CHECK(screen.selected_text() == "слова");
    CHECK(screen.is_selected({2, 5}) && !screen.is_selected({2, 3}));
    for (int i = 0; i < 20; i++) feed(screen, "\r\n");
    CHECK(screen.selected_text() == "слова");  // selection moves with the text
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
    feed(screen, "\x1b[c");                              CHECK(!take().empty());  // reply to DA1
}

static void test_resize() {
    TerminalScreen screen(10, 20, 100);
    for (int i = 0; i < 9; i++) feed(screen, "r" + std::to_string(i) + "\r\n");
    screen.resize(4, 20);
    CHECK(screen.rows() == 4 && screen.scrollback_size() == 6);
    screen.resize(10, 20);
    CHECK(screen.scrollback_size() == 6);  // lines do not return to the screen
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
    CHECK(layout.rect_of(1).width() == 80);             // minimum
    CHECK(!layout.split(1, SplitKind::kLeftRight, 9));  // too small
    CHECK(layout.pane_at(700, 500) == 3);
    layout.arrange({0, 0, 30, 20});                     // below the minimum
    layout.arrange({0, 0, 804, 604});
    CHECK(layout.close(2) == 3);
    CHECK(layout.rect_of(3).height() == 604);
    CHECK(layout.close(1) == 3 && layout.rect_of(3).width() == 804);
    CHECK(layout.close(3) == 0 && layout.pane_ids().empty());
}

static void test_languages() {
    CHECK(translate(Text::kMenuCopy) == "Copy");
    CHECK(select_language("ru") && translate(Text::kConfirmClose, {"3"}) == "Открыто панелей: 3. Закрыть все?");
    for (int i = 0; i < static_cast<int>(Text::kCount); i++) CHECK(!translate(static_cast<Text>(i)).empty());
    CHECK(!select_language("xx") && translate(Text::kMenuCopy) == "Copy");

    CHECK(add_language("de", "\xEF\xBB\xBF# comment\r\nlanguage.name = Deutsch\r\nmenu.copy=Kopieren\r\n"
                             "error.details = %3 (%2): %1\r\nunknown.key = x\r\nmenu.paste =\r\nbroken line"));
    CHECK(available_languages().size() == 3 && available_languages()[2].name == "Deutsch");
    CHECK(select_language("de") && translate(Text::kMenuCopy) == "Kopieren");
    CHECK(translate(Text::kMenuPaste) == "Paste");  // a missing text is taken from English
    CHECK(translate(Text::kErrorDetails, {"a %2", "5", "c"}) == "c (5): a %2");  // values are not expanded
    CHECK(translate(Text::kErrorDetails, {"a"}) == " (): a");
    CHECK(add_language("de", "menu.copy = K\x1b[31m2") && available_languages().size() == 3);
    CHECK(translate(Text::kMenuCopy) == "K[31m2");  // replaced, control characters removed
    CHECK(!add_language("../x", "menu.copy = a") && !add_language("", "menu.copy = a"));
    CHECK(!add_language("fr", "") && !add_language("fr", "language.name = F"));
    select_language("en");

    std::ifstream file("lang/template.txt", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    CHECK(text.find(english_template()) != std::string::npos);  // the template has every key
}

static void test_history() {
    TerminalScreen screen(4, 10, 100);
    std::string text = "Привет\n\n漢字 x\nabcdefghijKLM\nlast>";
    screen.restore_history(text);
    CHECK(screen.history_text() == text);  // everything is in the scrollback
    CHECK(screen.cursor().row == 0 && screen.cursor().col == 0);
    for (int row = 0; row < 4; row++) CHECK(line_text(screen, screen.live_top() + row).empty());
    feed(screen, "\x1b[2J\x1b[m\x1b[Hprompt>");  // what ConPTY does at start
    CHECK(screen.history_text() == text + "\nprompt>");
    feed(screen, "\x1b[?1049h" "editor");
    CHECK(screen.history_text() == text);

    TerminalScreen empty(4, 10, 100);
    CHECK(empty.history_text().empty());
    empty.restore_history("");
    CHECK(empty.scrollback_size() == 0);
    empty.restore_history("a\x1b[2Jb");
    CHECK(empty.history_text() == "a[2Jb");  // control characters are dropped

    TerminalScreen small(3, 20, 5);
    std::string many;
    for (int i = 0; i < 50; i++) many += (i ? "\n" : "") + std::string("row") + std::to_string(i);
    small.restore_history(many);
    CHECK(small.history_text() == "row45\nrow46\nrow47\nrow48\nrow49");
}

static void test_session() {
    Layout layout;
    layout.set_root(1);
    layout.arrange({0, 0, 804, 604});
    layout.split(1, SplitKind::kLeftRight, 2);
    layout.split(2, SplitKind::kTopBottom, 5);
    layout.move_divider_by_key(1, Direction::kLeft, 100);
    Layout copy;
    CHECK(copy.deserialize(layout.serialize()) && copy.serialize() == layout.serialize());
    copy.arrange({0, 0, 804, 604});
    for (int pane_id : {1, 2, 5}) CHECK(copy.rect_of(pane_id).left == layout.rect_of(pane_id).left &&
                                        copy.rect_of(pane_id).bottom == layout.rect_of(pane_id).bottom);
    CHECK(copy.close(2) == 5);  // parent links are restored
    std::string kept = copy.serialize();
    for (const char* damaged : {"", "P", "P 0", "P x", "H 500000 P 1", "H 500000 P 1 P 1", "H 2000000 P 1 P 2", "P 1 P 2", "Q 1"})
        CHECK(!copy.deserialize(damaged) && copy.serialize() == kept);

    SavedSession session;
    session.command = "cmd.exe";
    session.left = -100; session.top = 5; session.right = 900; session.bottom = 700;
    session.maximized = true;
    session.layout = layout.serialize();
    session.active_id = 2;
    session.panes = {{1, "e:\\Работа\\", "a\n\npane 7\nlines 3", {"dir", "pane 9"}}, {2, "", "", {}}, {5, "c:\\", "\n", {"x"}}};
    std::string text = serialize_session(session);
    SavedSession loaded;
    CHECK(parse_session(text, loaded));
    CHECK(loaded.left == -100 && loaded.maximized && loaded.active_id == 2 && loaded.layout == session.layout);
    CHECK(loaded.panes.size() == 3 && loaded.panes[0].history == session.panes[0].history);
    CHECK(loaded.panes[0].directory == session.panes[0].directory && loaded.panes[1].history.empty());
    CHECK(serialize_session(loaded) == text);
    for (size_t size = 0; size < text.size(); size++) CHECK(!parse_session(text.substr(0, size), loaded));  // cut file
}

static void test_commands() {
    CHECK(command_from_prompt("e:\\ST\\Work>python term_log.py COM4") == "python term_log.py COM4");
    CHECK(command_from_prompt("C:\\>dir > a.txt  ") == "dir > a.txt");
    CHECK(command_from_prompt("C:\\> login secret").empty());  // starts with a space: not saved
    CHECK(without_hidden_commands("e:\\w> login secret\n ok\n\ne:\\w>dir x\na > b") == "e:\\w>\n ok\n\ne:\\w>dir x\na > b");
    CHECK(without_hidden_commands("").empty() && without_hidden_commands("e:\\w> x\n") == "e:\\w>\n");
    {
        TerminalScreen narrow(4, 10, 100);  // a hidden command that takes two rows
        feed(narrow, "e:\\w> login secret\r\nok");
        CHECK(without_hidden_commands(narrow.history_text()) == "e:\\w>\nok");
        TerminalScreen moved(4, 10, 100);  // the same, but the wrap is not marked
        feed(moved, "e:\\w> logi\x1b[2;1Hn secret\r\nok");
        CHECK(moved.history_text() == "e:\\w> login secret\nok");
    }
    CHECK(command_from_prompt("e:\\Работа>echo привет") == "echo привет");
    for (const char* line : {"", "e:\\", "e:\\work>", "e:\\work>  ", "text e:\\>dir", "PS C:\\> dir", "c:/a>b", "e:\\a \"b\" >c"})
        CHECK(command_from_prompt(line).empty());
    std::vector<std::string> list;
    int extra = 10, total = static_cast<int>(kMaxCommands) + extra;
    for (int i = 0; i < total; i++) add_command(list, "c" + std::to_string(i));
    add_command(list, "c20");
    add_command(list, "");
    CHECK(list.size() == kMaxCommands && list.front() == "c10" && list.back() == "c20");

    TerminalScreen screen(6, 20, 100);
    feed(screen, "e:\\w>dir");
    CHECK(screen.take_prompt_lines().empty());  // not entered yet
    feed(screen, "\r\nfile\r\n\r\ne:\\w>");
    auto lines = screen.take_prompt_lines();
    CHECK(lines.size() == 1 && command_from_prompt(lines[0]) == "dir");
    feed(screen, "echo a long command here\r\na\r\ne:\\w>cls");
    lines = screen.take_prompt_lines();
    CHECK(lines.size() == 1 && command_from_prompt(lines[0]) == "echo a long command here");  // two rows
    feed(screen, "\x1b[2J\x1b[H" "e:\\w>one\r\ne:\\w>two\r\ne:\\w>");
    lines = screen.take_prompt_lines();  // the cursor went up
    CHECK(lines.size() == 2 && command_from_prompt(lines.back()) == "two");
    for (int i = 0; i < 50; i++) feed(screen, "x\r\n");  // the prompt itself is in the scrollback
    CHECK(screen.take_prompt_lines().size() == 1 && screen.take_prompt_lines().empty());

    TerminalScreen frozen(3, 20, 100);
    frozen.restore_history("old");
    frozen.freeze_scrollback(true);
    for (int i = 0; i < 20; i++) feed(frozen, "junk\r\n");
    feed(frozen, "\x1b[2J\x1b[3J\x1b[H");
    frozen.freeze_scrollback(false);
    CHECK(frozen.history_text() == "old");

    SavedSession session;
    CHECK(parse_session("WinTerminator session 1\ncommand cmd.exe\nwindow 0 0 1 1\nmaximized 0\nlayout P 1\nactive 1\n"
                        "panes 1\npane 1\ndirectory \nlines 2\ne:\\>dir\ntext\n", session));
    CHECK(session.panes[0].commands == std::vector<std::string>{"dir"});  // old format: taken from the text
}

static void test_directory_candidates() {
    using List = std::vector<std::string>;
    CHECK(directory_candidates("e:\\work\\f446") == List({"e:\\work\\f446"}));
    CHECK(directory_candidates("Administrator: e:\\a - b - python log.py COM4") ==
          List({"e:\\a - b - python log.py COM4", "e:\\a - b", "e:\\a"}));
    CHECK(directory_candidates("C:\\") == List({"C:\\"}));
    CHECK(directory_candidates("\\\\server\\share - dir") == List({"\\\\server\\share - dir", "\\\\server\\share"}));
    CHECK(directory_candidates("e:\\Работа") == List({"e:\\Работа"}));
    CHECK(directory_candidates("").empty() && directory_candidates("Command Prompt").empty() && directory_candidates("c:").empty());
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
    test_languages();
    test_history();
    test_session();
    test_directory_candidates();
    test_commands();
    std::printf("checks=%d failures=%d\n", checks, failures);
    return failures != 0;
}
