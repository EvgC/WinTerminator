// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// Core tests (screen, scrollback, selection, layout). Run on any OS.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "../src/language.h"
#include "../src/window_look.h"
#include "../src/layout.h"
#include "../src/line_editor.h"
#include "../src/serial_config.h"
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

    for (const char* code : {"bg", "de", "es", "fr", "he", "it", "ja", "ko", "pl", "pt", "ro", "uk", "zh"}) {
        std::ifstream translation(std::string("lang/") + code + ".lang", std::ios::binary);
        std::string lines((std::istreambuf_iterator<char>(translation)), std::istreambuf_iterator<char>());
        CHECK(add_language(code, lines) && select_language(code));
        for (Text item : {Text::kMenuCopy, Text::kMenuPaste, Text::kMenuSplitTopBottom, Text::kMenuSplitLeftRight,
                          Text::kMenuZoom, Text::kMenuBroadcast, Text::kMenuLanguage, Text::kMenuLanguageAuto,
                          Text::kMenuSession, Text::kMenuClose, Text::kMenuSerial, Text::kMenuSerialLast,
                          Text::kMenuSerialSettings, Text::kMenuSerialWrap, Text::kMenuSerialClose,
                          Text::kMenuLook, Text::kMenuOnTop, Text::kMenuInactive, Text::kMenuBrightOnLoss,
                          Text::kMenuFadeAfterReturn, Text::kMenuKeys, Text::kMenuMini, Text::kSerialReconnect}) {
            std::string translated = translate(item, {"COM4"});
            select_language("en");
            CHECK(translated != translate(item, {"COM4"}));
            select_language(code);
        }
        CHECK(translate(Text::kMenuSerialLast, {"COM4"}).find("COM4") != std::string::npos);
        CHECK(translate(Text::kSerialPort) == "Port");  // not translated: English
    }
    select_language("en");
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
    session.panes = {{1, "e:\\Работа\\", "a\n\npane 7\nlines 3", {"dir", "pane 9"}, ""}, {2, "", "", {}, "COM4"}, {5, "c:\\", "\n", {"x"}, ""}};
    std::string text = serialize_session(session);
    SavedSession loaded;
    CHECK(parse_session(text, loaded));
    CHECK(loaded.left == -100 && loaded.maximized && loaded.active_id == 2 && loaded.layout == session.layout);
    CHECK(loaded.panes.size() == 3 && loaded.panes[0].history == session.panes[0].history);
    CHECK(loaded.panes[0].directory == session.panes[0].directory && loaded.panes[1].history.empty());
    CHECK(serialize_session(loaded) == text && loaded.panes[1].serial_port == "COM4");
    CHECK(parse_session("WinTerminator session 2\ncommand cmd.exe\nwindow 0 0 1 1\nmaximized 0\nlayout P 1\nactive 1\n"
                        "panes 1\npane 1\ndirectory \nlines 0\ncommands 1\ndir\n", loaded));
    CHECK(loaded.panes[0].commands.size() == 1 && loaded.panes[0].serial_port.empty());  // file of 1.5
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

static void test_line_editor() {
    LineEditor editor;
    editor.insert(U"сttus");
    editor.home(); editor.right(); editor.right();
    editor.insert(U'a');
    CHECK(code_points_to_utf8(editor.text()) == "сtatus" && editor.cursor() == 3);
    editor.left(); editor.left(); editor.backspace(); editor.insert(U's');
    CHECK(code_points_to_utf8(editor.text()) == "status");
    CHECK(editor.take() == "status" && editor.empty() && editor.cursor() == 0);
    editor.insert(U"reset"); editor.take();
    editor.insert(U"dra");
    editor.previous(); CHECK(editor.text() == U"reset");
    editor.previous(); CHECK(editor.text() == U"status");
    editor.previous(); CHECK(editor.text() == U"status");
    editor.next(); editor.next(); CHECK(editor.text() == U"dra");  // the unfinished line comes back
    editor.next(); CHECK(editor.text() == U"dra");
    editor.end(); editor.erase(); editor.right(); CHECK(editor.text() == U"dra");
    editor.home(); editor.backspace(); editor.left(); editor.erase(); CHECK(editor.text() == U"ra");
    CHECK(LineEditor().take().empty());
    std::string mixed = "aя漢😀";
    CHECK(code_points_to_utf8(utf8_to_code_points(mixed)) == mixed);
    CHECK(utf8_to_code_points("\xFF" "a\xD0").size() == 3);  // damaged UTF-8 does not break anything
    CHECK(split_lines(U"one\r\ntwo\n\nthree\r\n\n").size() == 4);
    CHECK(split_lines(U"one\n") == std::vector<std::u32string>{U"one"});
    CHECK(split_lines(U"a\tb\x1b[31m") == std::vector<std::u32string>{U"a b[31m"});
    CHECK(split_lines(U"").empty() && split_lines(U"\n\n").empty());
}

static void test_serial() {
    CHECK(is_port_name("COM4") && is_port_name("COM12") && !is_port_name("COM") && !is_port_name("COM0"));
    CHECK(!is_port_name("LPT1") && !is_port_name("COM4\\x") && !is_port_name("../COM4"));
    SerialConfig config;
    config.port = "COM4";
    CHECK(describe(config) == "COM4 115200" && line_end_bytes(config.line_end) == "\r\n");
    config.data_bits = 7; config.parity = 'E';
    CHECK(describe(config) == "COM4 115200 7E1");

    std::string folder = "d:\\Логи 100%\\'a' ";
    CHECK(unescape_value(escape_value(folder)) == folder);
    CHECK(escape_value("d:\\a b") == "d:\\a%20b" && unescape_value("50%") == "50%" && unescape_value("%zz%4") == "%zz%4");
    CHECK(is_full_path("d:\\logs") && is_full_path("\\\\server\\logs") && !is_full_path("logs") && !is_full_path("d:logs"));
    CHECK(!is_full_path("") && !is_full_path("\\logs"));

    SerialFormatter formatter(true);
    SerialFormatter::Text text;
    formatter.add_bytes("one\r", "D", "T1", text);  // CR and LF in different chunks
    formatter.add_bytes("\ntw", "D", "T2", text);
    formatter.add_bytes("o\n\nthree", "D", "T3", text);
    CHECK(text.screen == "T1  one\r\nT2  two\r\n\r\nT3  three");
    CHECK(text.log == "D T1  one\r\nD T2  two\r\n\r\nD T3  three");
    text = {};
    formatter.add_note("> status", "D", "T4", text);  // breaks an unfinished line
    formatter.add_note("--- lost ---", "D", "T5", text);
    CHECK(text.screen == "\r\nT4  > status\r\nT5  --- lost ---\r\n");
    CHECK(text.log == "\r\nD T4  > status\r\nD T5  --- lost ---\r\n");
    text = {};
    formatter.add_bytes("\x1b[31mred\x1b[0m\r\n", "D", "T6", text);
    CHECK(text.log == "D T6  red\r\n" && text.screen == "T6  \x1b[31mred\x1b[0m\r\n");
    text = {};
    formatter.add_bytes("10%\r20%\r\n", "D", "T7", text);  // progress on one line
    CHECK(text.screen == "T7  10%\rT7  20%\r\n" && text.log == "D T7  10%\r\nD T7  20%\r\n");
    SerialFormatter plain(false);
    text = {};
    plain.add_bytes("a\n", "D", "T", text);
    CHECK(text.screen == "a\r\n" && text.log == "D T  a\r\n");

    Layout layout;
    layout.set_root(1);
    layout.arrange({0, 0, 804, 604});
    layout.split(1, SplitKind::kLeftRight, 2);
    PaneRect place = layout.rect_of(2);
    layout.replace_id(2, 7);
    CHECK(layout.rect_of(7).left == place.left && layout.pane_ids() == std::vector<int>({1, 7}));
}

static void test_reflow() {
    // Long lines are wrapped again and come back, with colors, in the screen and in the scrollback.
    for (int count : {3, 40}) {
        TerminalScreen screen(8, 60, 1000);
        screen.set_reflow(true);
        screen.set_wrap(true);
        std::string expected;
        for (int i = 0; i < count; i++) {
            std::string line = std::to_string(i) + " ";
            while (line.size() < static_cast<size_t>(20 + i * 7 % 150)) line += static_cast<char>('a' + (line.size() + i) % 26);
            std::string bytes = "\x1b[91m" + line + "\x1b[0m\r\n";
            screen.feed(bytes.data(), bytes.size());
            expected += line + "\n";
        }
        std::string before = screen.history_text();
        CHECK(before.find(expected.substr(0, expected.size() - 1)) == 0);
        for (int columns : {30, 100, 21, 47, 200, 60}) {
            screen.resize(columns % 2 ? 5 : 11, columns);
            CHECK(screen.history_text() == before);
            CHECK(screen.cursor().col == 0);
        }
        std::vector<Cell> cells;
        screen.read_line(screen.first_line(), cells);
        CHECK(cells[0].chars[0] == '0' && cells[0].foreground == 0x005648E7);
        screen.feed("next", 4);
        CHECK(screen.history_text() == before + (before.back() == '\n' ? "" : "\n") + "next");
        // An unfinished line continues after the change of width.
        screen.resize(8, 25);
        screen.feed(" word", 5);
        CHECK(screen.history_text().find("next word") != std::string::npos);
    }
    TerminalScreen wide(4, 24, 100);
    wide.set_reflow(true);
    wide.set_wrap(true);
    std::string text = "漢字漢字漢字漢字漢字漢字漢字漢字漢字漢字x\r\nпривет e\xCC\x81\r\n";
    wide.feed(text.data(), text.size());
    std::string before = wide.history_text();
    for (int columns : {21, 40, 33, 24}) wide.resize(4, columns);
    CHECK(wide.history_text() == before);
    // The view stays at the same line when scrolled up.
    TerminalScreen view(5, 50, 1000);
    view.set_reflow(true);
    view.set_wrap(true);
    for (int i = 0; i < 100; i++) {
        std::string line = "line " + std::to_string(i) + std::string(60, '.') + "\r\n";
        view.feed(line.data(), line.size());
    }
    std::string top;
    for (int offset = 100; top.find("line") != 0; offset++) {
        view.scroll_to(offset);
        view.select_line(view.view_top());
        top = view.selected_text();
    }
    view.resize(5, 90);
    view.select_line(view.view_top());
    CHECK(view.selected_text().find(top) == 0 && view.selected_text().size() > top.size());
    // Without wrapping a long line takes one row, its hidden end is not lost.
    TerminalScreen cut(6, 40, 1000);
    cut.set_reflow(true);
    std::string all;
    for (int i = 0; i < 30; i++) {
        std::string line = "row " + std::to_string(i) + std::string(static_cast<size_t>(i * 6), '#') + "|end";
        all += (i ? "\n" : "") + line;
        cut.feed((line + "\r\n").data(), line.size() + 2);
        if (i == 15) cut.resize(6, 30);
    }
    CHECK(cut.columns() == 30 && cut.scrollback_size() == 25 && cut.history_text() == all);
    std::vector<Cell> row;
    cut.read_line(cut.live_top(), row);
    CHECK(row.size() == 30 && row[29].chars[0] == '#');
    cut.select_line(cut.live_top());
    CHECK(cut.selected_text().find("|end") != std::string::npos);  // the whole line is copied
    cut.set_wrap(true);
    CHECK(cut.scrollback_size() > 60 && cut.history_text() == all);
    cut.set_wrap(false);
    CHECK(cut.scrollback_size() == 25 && cut.history_text() == all);
    cut.resize(9, 7);
    cut.resize(6, 200);
    CHECK(cut.history_text() == all);
    cut.read_line(cut.live_top() + 4, row);
    CHECK(row.size() == 200 && row[6 + 29 * 6 + 3].chars[0] == 'd');

    // Without the mode nothing changes for programs that redraw the screen themselves.
    TerminalScreen usual(5, 40, 100);
    usual.feed("0123456789012345678901234567890123456789", 40);
    usual.resize(5, 30);
    CHECK(usual.history_text().find("012345678901234567890123456789") == 0 && usual.scrollback_size() == 0);
    // Random output and sizes: no crash, sizes are right.
    unsigned seed = 7;
    auto random = [&](int limit) { seed = seed * 1103515245u + 12345u; return static_cast<int>((seed >> 16) % static_cast<unsigned>(limit)); };
    TerminalScreen fuzz(10, 40, 300);
    fuzz.set_reflow(true);
    fuzz.set_wrap(true);
    const char* parts[] = {"abc", "\r\n", "\n", "\r", "漢字", "\x1b[31m", "\x1b[H", "\x1b[5;5H", "\x1b[2J", "\x1b[K", "\x1b[?1049h",
                           "\x1b[?1049l", "\t", "\b", "e\xCC\x81", "\x1b[2;4r", "\x1b[r", "\x1b[?7l", "\x1b[3J", "0123456789012345678901234567890123456789"};
    for (int i = 0; i < 20000; i++) {
        const char* part = parts[random(20)];
        fuzz.feed(part, std::strlen(part));
        if (random(8) == 0) fuzz.resize(1 + random(30), 1 + random(120));
        if (random(20) == 0) fuzz.set_wrap(random(2) == 0);
        if (random(5) == 0) fuzz.scroll_to(random(200));
        std::vector<Cell> cells;
        fuzz.read_line(fuzz.view_top(), cells);
        if (static_cast<int>(cells.size()) != fuzz.columns()) { CHECK(false); break; }
    }
    CHECK(fuzz.scrollback_size() >= 0);
}

static void test_window_look() {
    WindowLook look;
    WindowOpacity opacity;
    CHECK(opacity.update(look, false, false) == 100 && opacity.update(look, false, true) == 100);  // off by default
    look.on_top = true;
    CHECK(opacity.update(look, true, false) == 100 && opacity.update(look, false, false) == 85);
    // The port is lost and comes back.
    CHECK(opacity.update(look, false, true) == 100 && opacity.update(look, false, false) == 85);
    // Used while the port is lost: opaque until it returns.
    CHECK(opacity.update(look, true, true) == 100 && opacity.update(look, false, true) == 100);
    CHECK(opacity.update(look, false, false) == 85);
    // Without the return: opaque until the window is used.
    look.fade_after_return = false;
    CHECK(opacity.update(look, false, false) == 85 && opacity.update(look, false, true) == 100);
    CHECK(opacity.update(look, false, false) == 100 && opacity.update(look, false, false) == 100);
    CHECK(opacity.update(look, true, false) == 100 && opacity.update(look, false, false) == 85);
    look.bright_on_loss = false;
    CHECK(opacity.update(look, false, true) == 85);
    look.bright_on_loss = true;
    CHECK(opacity.update(look, false, true) == 100);
    look.on_top = false;
    CHECK(opacity.update(look, false, false) == 100);
    look.on_top = true;
    look.inactive_opacity = 50;
    CHECK(opacity.update(look, false, false) == 50);  // turning it off forgets the old loss
}

static void test_window_drag() {
    auto same = [](DragRect a, DragRect b) {
        return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
    };
    DragRect start = {100, 100, 500, 400};
    CHECK(same(dragged(start, kDragMove, -300, 20, 150, 50), {-200, 120, 200, 420}));
    CHECK(same(dragged(start, kDragRight, 50, 99, 150, 50), {100, 100, 550, 400}));
    CHECK(same(dragged(start, kDragTop | kDragLeft, -10, -20, 150, 50), {90, 80, 500, 400}));
    CHECK(same(dragged(start, kDragBottom | kDragRight, -1000, -1000, 150, 50), {100, 100, 250, 150}));
    CHECK(same(dragged(start, kDragTop | kDragLeft, 1000, 1000, 150, 50), {350, 350, 500, 400}));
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
    test_line_editor();
    test_serial();
    test_reflow();
    test_window_look();
    test_window_drag();
    std::printf("checks=%d failures=%d\n", checks, failures);
    return failures != 0;
}
