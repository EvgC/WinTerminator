// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
// WinTerminator: window, panes, keys and mouse.
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "conpty_session.h"
#include "keys_dialog.h"
#include "language.h"
#include "layout.h"
#include "renderer.h"
#include "serial_dialog.h"
#include "serial_session.h"
#include "session.h"
#include "settings.h"
#include "terminal_screen.h"
#include "version.h"
#include "window_effects.h"
#include "window_look.h"

namespace {
constexpr wchar_t kAppName[] = L"WinTerminator";
constexpr wchar_t kVersion[] = L"" WT_VERSION_TEXT;
constexpr const wchar_t* kPlatform = sizeof(void*) == 8 ? L"x64" : L"x86";
constexpr size_t kScrollbackLines = 10000;
constexpr int kDefaultFontPoints = 11, kMinFontPoints = 6, kMaxFontPoints = 32;
constexpr int kWheelLines = 3;
constexpr UINT_PTR kSelectionTimer = 1;
constexpr UINT_PTR kSessionTimer = 2;
constexpr UINT kSessionSaveMs = 30000;
constexpr UINT_PTR kRecallTimer = 3;
constexpr UINT kRecallCheckMs = 300;
constexpr ULONGLONG kRecallLimitMs = 60000;
constexpr ULONGLONG kQuickExitMs = 2000;  // quick exit with an error: keep the pane open
constexpr ULONGLONG kFrameMs = 16;

struct Pane {
    int id = 0;
    PaneRect rect;
    std::unique_ptr<TerminalScreen> screen;
    std::unique_ptr<ConPtySession> session;  // null for a pane with a COM port
    std::wstring fallback_title;
    std::wstring directory;  // last known directory of the program
    bool reports_directory = false;  // the program shows its directory in the title
    ULONGLONG start_time = 0;
    // While cmd is given its old commands: nothing is drawn or recorded.
    bool recalling = false;
    ULONGLONG prompt_seen = 0;
    std::string recalled_history;
    bool finished = false;  // the program has exited, the pane waits for Enter
    bool dirty = true;

    // Pane with a COM port.
    std::unique_ptr<SerialSession> serial;
    SerialConfig serial_config;
    SerialState serial_state = SerialState::kConnecting;
    DWORD serial_error = 0;
    bool was_connected = false;
    bool port_lost = false;  // was connected, but the connection is gone
    SerialFormatter formatter{true};
    SerialLog log;
    LineEditor editor;
    // The pane where the port was opened. Its program keeps running and comes back when the port is closed.
    std::unique_ptr<Pane> covered;
};

enum MenuCommand : UINT {
    kMenuCopy = 1, kMenuPaste, kMenuSplitTopBottom, kMenuSplitLeftRight, kMenuZoom, kMenuBroadcast, kMenuClose, kMenuSession,
    kMenuKeys = 20, kMenuMini,
    kMenuOnTop = 30, kMenuBrightOnLoss, kMenuFadeAfterReturn,
    kMenuOpacityFirst = 40,  // followed by one id per value
    kMenuSerialLast = 50, kMenuSerialReconnect, kMenuSerialSettings, kMenuSerialWrap,
    kMenuSerialFirst = 60,  // followed by one id per port
    kMenuLanguageAuto = 100, kMenuLanguageFirst,  // followed by one id per language
};

class App {
public:
    bool create(const std::wstring& command, int show);
    int run();

private:
    enum class Drag { kNone, kDivider, kSelection, kScrollbar, kProgram };

    static LRESULT CALLBACK window_procedure(HWND window, UINT message, WPARAM wide, LPARAM low);
    LRESULT handle(UINT message, WPARAM wide, LPARAM low);

    // Panes.
    Pane* find(int pane_id);
    Pane* find_with_covered(int pane_id);
    Pane* active() { return find(active_id_); }
    bool open_pane(int pane_id, const PaneRect& rect, const std::wstring& directory, const std::string& history);
    bool is_plain_cmd() const { return command_ == L"cmd.exe" || command_ == L"cmd"; }
    std::unique_ptr<Pane> make_pane(int pane_id, const PaneRect& rect, const std::wstring& directory);
    void finish_recalls();
    void split(SplitKind kind);
    void read_directory_from_title(Pane& pane);
    std::wstring directory_of(Pane& pane);
    void close_pane(int pane_id);
    void close_port_or_pane();
    void set_active(int pane_id);
    void toggle_zoom();
    void shrink_to_pane();
    void leave_mini();
    void remember_mini_place();
    void name_mini();
    void start_window_drag(int hit);
    void drag_window();
    void end_window_drag();
    void set_broadcast(bool enabled);
    void start_broadcast();
    void relayout();
    PaneRect output_rect(const Pane& pane) const;  // the pane without its input field
    bool over_text(const Pane& pane, int x_pos, int y_pos) const;
    void grid_size(const PaneRect& rect, int& rows, int& columns) const;
    std::wstring title_of(const Pane& pane) const;
    void for_input_targets(const std::function<void(Pane&)>& action);

    // COM ports.
    void open_serial_pane(int pane_id, const PaneRect& rect, const std::wstring& directory, const std::string& history,
                          const SerialConfig& config);
    void start_serial(Pane& pane, const SerialConfig& config);
    void open_port(const SerialConfig& config);
    void close_port(Pane& pane);
    void put_in_place(int old_id, int new_id);
    void open_last_port();
    void edit_port();
    void edit_port(SerialConfig config);
    Pane* pane_of_port(const std::string& port);
    void reconnect_port(Pane& pane);
    void receive_serial(Pane& pane);
    void show_serial_text(Pane& pane, const SerialFormatter::Text& text);
    void add_to_log(Pane& pane, const std::string& note, const SYSTEMTIME& time);
    void note_port_closed(Pane& pane);
    void add_serial_note(Pane& pane, const std::string& note, const char* color, const SYSTEMTIME& time);
    void edit_line(Pane& pane, VTermKey key);
    void send_line(Pane& pane);

    // Session.
    bool restore_session(int show);
    void save_session();
    void release_session();

    // Input.
    bool key_down(const MSG& message);
    bool application_key(WPARAM key, bool control, bool shift, bool alt);
    void send_key(VTermKey key, VTermModifier modifiers);
    void type_character(wchar_t unit, bool alt);
    void before_input(Pane& pane);
    void copy();
    void paste();
    void paste_text(const std::u32string& text);
    void remember_selection(const Pane& pane);
    void middle_click(int x_pos, int y_pos);
    void right_click(int x_pos, int y_pos);
    void change_font(int points);

    // Mouse.
    void mouse_down(int x_pos, int y_pos, bool double_click);
    void mouse_move(int x_pos, int y_pos);
    void mouse_up(int x_pos, int y_pos);
    void mouse_wheel(int x_pos, int y_pos, int delta);
    void extend_selection(int x_pos, int y_pos);
    void drag_scrollbar(int y_pos);
    void show_menu(int x_pos, int y_pos);
    void choose_language(const std::string& code);
    TextPosition text_position(const Pane& pane, int x_pos, int y_pos) const;
    bool forward_mouse(Pane& pane, int x_pos, int y_pos, int button, bool pressed);

    // Output and drawing.
    void receive_output(int pane_id);
    void program_exited(int pane_id, DWORD exit_code);
    void paint();
    void repaint(Pane& pane);
    void repaint_all();
    void release_buffer();
    void update_window_title();
    void update_look();
    void change_look(const WindowLook& look);
    UINT window_dpi() const;

    HWND window_ = nullptr;
    std::wstring command_;
    HANDLE session_owner_ = nullptr;  // set in the only window that saves the session
    bool session_dirty_ = false;
    std::vector<std::string> commands_;  // typed in cmd in all panes, the newest is last
    Layout layout_;
    Renderer renderer_;
    std::map<int, std::unique_ptr<Pane>> panes_;
    int next_id_ = 1, active_id_ = 0, zoomed_id_ = 0;
    bool broadcast_ = false, focused_ = false;
    WindowLook look_;
    WindowOpacity opacity_;
    int shown_opacity_ = 100;

    // The window shrunk to one pane.
    // Only the user moves it: other programs, like Dell Display Manager, cannot.
    bool mini_ = false, mini_moved_ = false, mini_sized_ = false;
    bool user_moving_ = false;
    std::string mini_port_;  // whose place and size are saved
    int mini_pane_ = 0;
    int window_drag_ = 0;  // hit test code of the caption or the edge, 0 = the window is not dragged
    bool window_drag_started_ = false;
    POINT window_drag_from_ = {};
    RECT window_drag_rect_ = {};
    bool placing_ = false;  // several changes of size in a row need only one relayout
    WindowPlace big_place_;
    PaneRect big_area_;
    bool app_active_ = true;  // stays true while our dialogs and menus are open
    int font_points_ = kDefaultFontPoints;
    wchar_t high_surrogate_ = 0;

    Drag drag_ = Drag::kNone;
    int drag_pane_ = 0;
    LayoutNode* drag_node_ = nullptr;
    int drag_offset_ = 0;
    TextPosition selection_anchor_;
    bool selection_started_ = false;
    int wheel_remainder_ = 0;
    // Last selected text, like PRIMARY on Linux: stays when another program changes the clipboard.
    std::u32string primary_;

    HDC buffer_context_ = nullptr;
    HBITMAP buffer_bitmap_ = nullptr;
    HGDIOBJ buffer_previous_ = nullptr;
    int buffer_width_ = 0, buffer_height_ = 0;
    bool frame_dirty_ = true;
    ULONGLONG last_paint_ = 0;
};

std::wstring text_of(Text text, std::initializer_list<std::string> values = {}) {
    return to_wide(translate(text, values));
}

std::string date_text(const SYSTEMTIME& time) {
    char text[32];
    wsprintfA(text, "%04d-%02d-%02d", time.wYear, time.wMonth, time.wDay);
    return text;
}

std::string time_text(const SYSTEMTIME& time) {
    char text[32];
    wsprintfA(text, "%02d:%02d:%02d.%03d", time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
    return text;
}

bool directory_exists(const std::wstring& path) {
    DWORD attributes = path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// Makes cmd put its directory into the title before every prompt. This is how the terminal
// learns the directory for new panes and for the session. Programs in panes inherit the variable.
void set_directory_prompt() {
    const std::wstring report = L"$E]0;$P\x07";
    wchar_t current[1024] = {};
    DWORD length = GetEnvironmentVariableW(L"PROMPT", current, 1024);
    if (length >= 1024) return;
    std::wstring prompt = length ? current : L"$P$G";
    if (prompt.compare(0, report.size(), report) != 0) SetEnvironmentVariableW(L"PROMPT", (report + prompt).c_str());
}

// Icon from the exe in the exact size, so that Windows does not have to scale it.
HICON load_icon(int width_metric, int height_metric) {
    return static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON,
                                         GetSystemMetrics(width_metric), GetSystemMetrics(height_metric), LR_SHARED));
}

bool pressed(int key) { return GetKeyState(key) < 0; }

VTermModifier current_modifiers() {
    int modifiers = VTERM_MOD_NONE;
    if (pressed(VK_SHIFT)) modifiers |= VTERM_MOD_SHIFT;
    if (pressed(VK_CONTROL)) modifiers |= VTERM_MOD_CTRL;
    if (pressed(VK_MENU)) modifiers |= VTERM_MOD_ALT;
    return static_cast<VTermModifier>(modifiers);
}

VTermKey translate_key(WPARAM key) {
    if (key >= VK_F1 && key <= VK_F12) return static_cast<VTermKey>(VTERM_KEY_FUNCTION(static_cast<int>(key - VK_F1 + 1)));
    switch (key) {
        case VK_RETURN: return VTERM_KEY_ENTER;
        case VK_BACK: return VTERM_KEY_BACKSPACE;
        case VK_TAB: return VTERM_KEY_TAB;
        case VK_ESCAPE: return VTERM_KEY_ESCAPE;
        case VK_UP: return VTERM_KEY_UP;
        case VK_DOWN: return VTERM_KEY_DOWN;
        case VK_LEFT: return VTERM_KEY_LEFT;
        case VK_RIGHT: return VTERM_KEY_RIGHT;
        case VK_INSERT: return VTERM_KEY_INS;
        case VK_DELETE: return VTERM_KEY_DEL;
        case VK_HOME: return VTERM_KEY_HOME;
        case VK_END: return VTERM_KEY_END;
        case VK_PRIOR: return VTERM_KEY_PAGEUP;
        case VK_NEXT: return VTERM_KEY_PAGEDOWN;
        default: return VTERM_KEY_NONE;
    }
}

bool arrow_direction(WPARAM key, Direction& direction) {
    switch (key) {
        case VK_LEFT: direction = Direction::kLeft; return true;
        case VK_RIGHT: direction = Direction::kRight; return true;
        case VK_UP: direction = Direction::kUp; return true;
        case VK_DOWN: direction = Direction::kDown; return true;
        default: return false;
    }
}

// UTF-16 to Unicode code points, up to a zero or limit.
std::u32string to_code_points(const wchar_t* source, size_t limit) {
    std::u32string text;
    for (size_t i = 0; i < limit && source[i]; i++) {
        uint32_t unit = source[i];
        if (unit >= 0xD800 && unit < 0xDC00 && i + 1 < limit && source[i + 1] >= 0xDC00 && source[i + 1] < 0xE000) {
            unit = 0x10000 + ((unit - 0xD800) << 10) + (source[i + 1] - 0xDC00u);
            i++;
        } else if (unit >= 0xD800 && unit < 0xE000) {
            unit = 0xFFFD;
        }
        text += static_cast<char32_t>(unit);
    }
    return text;
}

// ---------------------------------------------------------------- Panes

Pane* App::find(int pane_id) {
    auto found = panes_.find(pane_id);
    return found == panes_.end() ? nullptr : found->second.get();
}

PaneRect App::output_rect(const Pane& pane) const {
    PaneRect rect = pane.rect;
    if (pane.serial) rect.bottom = std::max(rect.top, rect.bottom - renderer_.input_height());
    return rect;
}

bool App::over_text(const Pane& pane, int x_pos, int y_pos) const {
    PaneRect output = output_rect(pane);
    return renderer_.grid_rect(output).contains(x_pos, y_pos) || (pane.serial && y_pos >= output.bottom);
}

std::wstring App::title_of(const Pane& pane) const {
    if (pane.serial) {
        const std::string& port = pane.serial_config.port;
        switch (pane.serial_state) {
            case SerialState::kAbsent: return text_of(Text::kSerialOffline, {port});
            case SerialState::kBusy: return text_of(Text::kSerialBusy, {port});
            case SerialState::kFailed: return text_of(Text::kSerialFailed, {port, std::to_string(pane.serial_error)});
            case SerialState::kReconnecting: return text_of(Text::kSerialReconnecting, {port});
            default: return to_wide(describe(pane.serial_config));
        }
    }
    return pane.screen->title().empty() ? pane.fallback_title : to_wide(pane.screen->title());
}

// Also finds a program whose pane is covered by a COM port.
Pane* App::find_with_covered(int pane_id) {
    if (Pane* pane = find(pane_id)) return pane;
    for (auto& [port_id, pane] : panes_)
        if (pane->covered && pane->covered->id == pane_id) return pane->covered.get();
    return nullptr;
}

void App::grid_size(const PaneRect& rect, int& rows, int& columns) const {
    PaneRect grid = renderer_.grid_rect(rect);
    rows = std::clamp(grid.height() / renderer_.cell_height(), 1, 1000);
    columns = std::clamp(grid.width() / renderer_.cell_width(), 2, 1000);
}

// The Up key in cmd uses a list that lives in the console and cannot be loaded from outside.
// But lines read by "set /p" get into the same list, so a new cmd first reads the old commands
// this way. They are only stored in a variable, never executed.
std::wstring recall_command(size_t count, int limit) {
    // "# text" is a comment, like in bash: it is remembered but does nothing. The fixed word
    // after rem is needed: "rem & command" would run the command.
    std::wstring command = L"cmd.exe /k \"doskey #=rem # $*&doskey /listsize=" + std::to_wstring(limit);
    if (count)
        command += L"&(for /l %a in (1,1," + std::to_wstring(count) + L") do @set /p \"WT_LINE=\")&set \"WT_LINE=\"&cls";
    return command + L"\"";
}

std::unique_ptr<Pane> App::make_pane(int pane_id, const PaneRect& rect, const std::wstring& directory) {
    auto pane = std::make_unique<Pane>();
    pane->id = pane_id;
    pane->rect = rect;
    pane->start_time = GetTickCount64();
    pane->directory = directory;
    return pane;
}

bool App::open_pane(int pane_id, const PaneRect& rect, const std::wstring& directory, const std::string& history) {
    std::unique_ptr<Pane> pane = make_pane(pane_id, rect, directory);
    pane->fallback_title = command_;
    int rows, columns;
    grid_size(rect, rows, columns);
    pane->screen = std::make_unique<TerminalScreen>(rows, columns, kScrollbackLines);
    pane->screen->restore_history(history);
    pane->session = std::make_unique<ConPtySession>();
    ConPtySession* session = pane->session.get();
    pane->screen->on_send = [session](const char* bytes, size_t length) { session->write(bytes, length); };
    pane->screen->on_bell = [] { MessageBeep(MB_OK); };
    std::wstring error;
    // Every new pane knows the commands of all the others, like a new shell in Linux.
    int limit = recall_limit();
    size_t count = std::min(commands_.size(), static_cast<size_t>(limit));
    bool recall = is_plain_cmd() && count > 0;
    if (!session->start(is_plain_cmd() ? recall_command(count, limit) : command_, directory, rows, columns, window_, pane_id, error)) {
        MessageBoxW(window_, error.c_str(), kAppName, MB_ICONERROR);
        return false;
    }
    if (recall) {
        std::string lines;
        for (size_t i = commands_.size() - count; i < commands_.size(); i++) lines += commands_[i] + "\r";
        session->write(lines.data(), lines.size());
        pane->recalling = true;
        pane->recalled_history = history;
        pane->screen->freeze_scrollback(true);
        SetTimer(window_, kRecallTimer, kRecallCheckMs, nullptr);
    }
    pane->screen->skip_prompt_lines();
    panes_[pane_id] = std::move(pane);
    return true;
}

// cmd reports its directory with the first prompt. Wait a little more for the rest of the output.
void App::finish_recalls() {
    bool waiting = false;
    ULONGLONG now = GetTickCount64();
    for (auto& [pane_id, shown] : panes_) {
        Pane* pane = shown->covered ? shown->covered.get() : shown.get();
        if (!pane->recalling) continue;
        bool ready = pane->prompt_seen && now - pane->prompt_seen >= kRecallCheckMs;
        if (!ready && now - pane->start_time < kRecallLimitMs) {
            waiting = true;
            continue;
        }
        pane->recalling = false;
        pane->recalled_history.clear();
        pane->screen->freeze_scrollback(false);
        pane->screen->skip_prompt_lines();
        repaint(*pane);
    }
    if (!waiting) KillTimer(window_, kRecallTimer);
}

void App::read_directory_from_title(Pane& pane) {
    for (const std::string& candidate : directory_candidates(pane.screen->title())) {
        std::wstring directory = to_wide(candidate);
        if (!directory_exists(directory)) continue;
        pane.directory = directory;
        pane.reports_directory = true;
        if (!pane.prompt_seen) pane.prompt_seen = GetTickCount64();
        return;
    }
}

// Last known directory. Asks the process only if the title has never shown it.
std::wstring App::directory_of(Pane& pane) {
    if (pane.session && !pane.reports_directory) {
        std::wstring directory = pane.session->current_directory();
        if (!directory.empty()) pane.directory = directory;
    }
    return pane.directory;
}

void App::split(SplitKind kind) {
    if (zoomed_id_ || mini_) toggle_zoom();
    int new_id = next_id_++;
    int source_id = active_id_;
    if (!layout_.split(source_id, kind, new_id)) {
        MessageBeep(MB_ICONWARNING);  // the pane is too small
        return;
    }
    // Give the new pane its final size and the directory of the pane being split.
    if (!open_pane(new_id, layout_.rect_of(new_id), directory_of(*find(source_id)), "")) {
        layout_.close(new_id);
        relayout();
        return;
    }
    relayout();
    set_active(new_id);
}

void App::close_pane(int pane_id) {
    if (!find(pane_id)) return;
    if (drag_ != Drag::kNone) {  // layout nodes may disappear
        drag_ = Drag::kNone;
        drag_node_ = nullptr;
        ReleaseCapture();
    }
    if (panes_.size() == 1) save_session();  // the last pane: the window is about to close
    if (find(pane_id)->serial) save_sent_lines(find(pane_id)->serial_config.port, find(pane_id)->editor.history());
    if (session_owner_ && !find(pane_id)->serial && panes_.size() > 1) {
        forget_mini_window(pane_id);
        if (mini_pane_ == pane_id) mini_moved_ = false;
    }
    int next_focus = layout_.close(pane_id);
    panes_.erase(pane_id);
    if (panes_.empty()) {
        DestroyWindow(window_);
        return;
    }
    if (panes_.size() == 1) broadcast_ = false;  // the next split must ask again
    if (zoomed_id_ == pane_id) {
        zoomed_id_ = 0;
        if (mini_) leave_mini();
    }
    if (active_id_ == pane_id) {
        active_id_ = 0;
        if (zoomed_id_) next_focus = zoomed_id_;
        set_active(next_focus);
    }
    relayout();
    update_window_title();
    update_look();
}

void App::set_active(int pane_id) {
    if (!find(pane_id) || pane_id == active_id_) return;
    if (Pane* previous = active()) {
        if (focused_) previous->screen->focus_changed(false);
        repaint(*previous);
    }
    active_id_ = pane_id;
    session_dirty_ = true;
    high_surrogate_ = 0;
    if (focused_) active()->screen->focus_changed(true);
    repaint(*active());
    update_window_title();
}

// The opposite of the maximized pane: the window gets as small as the active pane and stays on top.
void App::shrink_to_pane() {
    if (mini_) {
        leave_mini();
        return;
    }
    if (!active()) return;
    big_place_ = window_place(window_);
    RECT client;
    GetClientRect(window_, &client);
    big_area_ = {0, 0, static_cast<int>(client.right), static_cast<int>(client.bottom)};
    PaneRect pane = layout_.rect_of(active_id_);
    RECT area = {pane.left, pane.top, pane.right, pane.bottom};
    MapWindowPoints(window_, nullptr, reinterpret_cast<POINT*>(&area), 2);
    mini_ = placing_ = true;
    mini_moved_ = mini_sized_ = false;
    name_mini();
    zoomed_id_ = panes_.size() > 1 ? active_id_ : 0;
    fit_client_area(window_, area);
    SavedRect saved;
    if (load_mini_window(mini_port_, mini_pane_, saved)) {
        mini_sized_ = saved.right - saved.left >= 50 && saved.bottom - saved.top >= 50;
        RECT own;
        GetWindowRect(window_, &own);
        if (!mini_sized_) {
            saved.right = saved.left + own.right - own.left;
            saved.bottom = saved.top + own.bottom - own.top;
        }
        // Twice: a monitor with another scale changes the size on the way.
        for (int i = 0; i < 2; i++) move_window(window_, {saved.left, saved.top, saved.right, saved.bottom});
    }
    placing_ = false;
    relayout();
    update_look();
    update_window_title();
}

void App::leave_mini() {
    if (!mini_) return;
    if (window_drag_) end_window_drag();
    remember_mini_place();
    placing_ = true;
    restore_window(window_, big_place_);
    mini_ = placing_ = false;
    zoomed_id_ = 0;
    relayout();
    update_look();
    update_window_title();
}

// The small window can get another program: a COM port was opened or closed in it.
void App::name_mini() {
    Pane* pane = active();
    if (!mini_ || !pane) return;
    remember_mini_place();
    mini_moved_ = false;
    mini_port_ = pane->serial ? pane->serial_config.port : "";
    mini_pane_ = pane->id;
}

// Only a place chosen by the user is saved; before that the window shrinks where the pane is.
void App::remember_mini_place() {
    if (!mini_ || !mini_moved_ || IsZoomed(window_) || IsIconic(window_)) return;
    RECT rect;
    GetWindowRect(window_, &rect);
    if (mini_port_.empty() && !session_owner_) return;  // numbers of panes in the second window mean nothing
    if (!mini_sized_) rect.right = rect.left, rect.bottom = rect.top;
    save_mini_window(mini_port_, mini_pane_, {rect.left, rect.top, rect.right, rect.bottom});
}

int edges_of(int hit) {
    switch (hit) {
        case HTLEFT: return kDragLeft;
        case HTRIGHT: return kDragRight;
        case HTTOP: return kDragTop;
        case HTBOTTOM: return kDragBottom;
        case HTTOPLEFT: return kDragTop | kDragLeft;
        case HTTOPRIGHT: return kDragTop | kDragRight;
        case HTBOTTOMLEFT: return kDragBottom | kDragLeft;
        case HTBOTTOMRIGHT: return kDragBottom | kDragRight;
        default: return kDragMove;
    }
}

// The small window is dragged by the terminal and not by Windows. Window managers watch for
// the dragging by Windows and put the window into their zones after it.
void App::start_window_drag(int hit) {
    window_drag_ = hit;
    window_drag_started_ = false;
    GetCursorPos(&window_drag_from_);
    GetWindowRect(window_, &window_drag_rect_);
    SetCapture(window_);
}

void App::drag_window() {
    POINT cursor;
    GetCursorPos(&cursor);
    long x_shift = cursor.x - window_drag_from_.x, y_shift = cursor.y - window_drag_from_.y;
    if (!window_drag_started_ && std::abs(x_shift) < GetSystemMetrics(SM_CXDRAG) &&
        std::abs(y_shift) < GetSystemMetrics(SM_CYDRAG)) return;  // a click, not a movement
    window_drag_started_ = true;
    const RECT& from = window_drag_rect_;
    int edges = edges_of(window_drag_);
    DragRect rect = dragged({from.left, from.top, from.right, from.bottom}, edges, x_shift, y_shift,
                            GetSystemMetrics(SM_CXMINTRACK), GetSystemMetrics(SM_CYMINTRACK));
    mini_moved_ = true;
    if (edges != kDragMove) mini_sized_ = true;
    user_moving_ = true;
    move_window(window_, {rect.left, rect.top, rect.right, rect.bottom});
    user_moving_ = false;
}

void App::end_window_drag() {
    window_drag_ = 0;
    if (GetCapture() == window_) ReleaseCapture();
}

void App::toggle_zoom() {
    if (mini_) {
        leave_mini();
        return;
    }
    zoomed_id_ = zoomed_id_ ? 0 : (panes_.size() > 1 ? active_id_ : 0);
    relayout();
    update_window_title();
}

void App::set_broadcast(bool enabled) {
    broadcast_ = enabled;
    repaint_all();
    update_window_title();
}

// Typing in all panes is easy to start by accident, so it asks first. Enter cancels.
void App::start_broadcast() {
    if (broadcast_) return;
    if (panes_.size() < 2) {
        MessageBeep(MB_ICONWARNING);
        return;
    }
    std::wstring question = text_of(Text::kConfirmBroadcast, {std::to_string(panes_.size())});
    std::string ports;
    for (auto& [pane_id, pane] : panes_)
        if (pane->serial) ports += (ports.empty() ? "" : ", ") + pane->serial_config.port;
    if (!ports.empty()) question += L"\n" + text_of(Text::kConfirmBroadcastPorts, {ports});
    if (MessageBoxW(window_, question.c_str(), kAppName, MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) != IDOK) return;
    // A program could exit while the question was open.
    if (panes_.size() > 1) set_broadcast(true);
}

void App::relayout() {
    if (placing_) return;
    RECT client;
    GetClientRect(window_, &client);
    if (client.right <= 0 || client.bottom <= 0) return;  // the window is minimized
    PaneRect area = {0, 0, static_cast<int>(client.right), static_cast<int>(client.bottom)};
    layout_.set_metrics(renderer_.scaled(13) + 10 * renderer_.cell_width(),
                        renderer_.title_height() + 2 * renderer_.cell_height(), renderer_.scaled(4));
    layout_.arrange(mini_ && zoomed_id_ ? big_area_ : area);  // hidden panes stay as in the big window
    session_dirty_ = true;
    for (auto& [pane_id, pane] : panes_) {
        if (zoomed_id_ && pane_id != zoomed_id_) continue;  // hidden panes keep their size
        pane->rect = zoomed_id_ ? area : layout_.rect_of(pane_id);
        int rows, columns;
        grid_size(output_rect(*pane), rows, columns);
        if (rows != pane->screen->rows() || columns != pane->screen->columns()) {
            pane->screen->resize(rows, columns);
            if (pane->session) pane->session->resize(rows, columns);
        }
    }
    repaint_all();
}

void App::for_input_targets(const std::function<void(Pane&)>& action) {
    if (!broadcast_) {
        if (Pane* pane = active()) action(*pane);
        return;
    }
    for (auto& [pane_id, pane] : panes_) action(*pane);
}

// Closing a port brings back the pane where it was opened; the next time that pane is closed.
void App::close_port_or_pane() {
    Pane* pane = active();
    if (!pane) return;
    if (pane->serial) close_port(*pane);
    else close_pane(pane->id);
}

// ---------------------------------------------------------------- COM ports

void App::open_serial_pane(int pane_id, const PaneRect& rect, const std::wstring& directory, const std::string& history,
                           const SerialConfig& config) {
    std::unique_ptr<Pane> pane = make_pane(pane_id, rect, directory);
    pane->screen = std::make_unique<TerminalScreen>(1, 2, kScrollbackLines);
    pane->screen->set_reflow(true);
    // Answers of the terminal to queries of the device are not sent: only Enter sends.
    pane->screen->on_send = [](const char*, size_t) {};
    pane->screen->on_bell = [] { MessageBeep(MB_OK); };
    start_serial(*pane, config);
    int rows, columns;
    grid_size(output_rect(*pane), rows, columns);
    pane->screen->resize(rows, columns);
    pane->screen->restore_history(history);
    panes_[pane_id] = std::move(pane);
}

// Opens the port in the pane or restarts it with new settings; the text stays.
void App::start_serial(Pane& pane, const SerialConfig& config) {
    note_port_closed(pane);
    if (pane.serial_config.port != config.port) {
        pane.log.close();
        pane.editor.set_history(load_sent_lines(config.port));
    }
    // A changed folder needs a new file; after a failure the settings window gives another try.
    if (!config.write_log || pane.log.failed() || pane.serial_config.log_folder != config.log_folder) pane.log.close();
    pane.serial.reset();
    pane.serial_config = config;
    pane.screen->set_wrap(config.wrap_lines);
    pane.serial_state = SerialState::kConnecting;
    pane.was_connected = pane.port_lost = false;
    update_look();
    pane.formatter = SerialFormatter(config.show_time);
    pane.serial = std::make_unique<SerialSession>(config, window_, pane.id);
}

// Turns the active pane into a terminal of the port. An already open port is only activated.
void App::open_port(const SerialConfig& config) {
    for (auto& [pane_id, pane] : panes_) {
        if (!pane->serial || pane->serial_config.port != config.port) continue;
        if (zoomed_id_ && zoomed_id_ != pane_id) toggle_zoom();
        set_active(pane_id);
        return;
    }
    Pane* pane = active();
    if (!pane) return;
    if (pane->serial) {
        save_sent_lines(pane->serial_config.port, pane->editor.history());
        start_serial(*pane, config);
    } else {
        int old_id = pane->id, new_id = next_id_++;
        open_serial_pane(new_id, pane->rect, directory_of(*pane), "", config);
        if (focused_) pane->screen->focus_changed(false);
        panes_[new_id]->covered = std::move(panes_[old_id]);
        put_in_place(old_id, new_id);
    }
    save_serial_config(config);
    name_mini();
    relayout();
    update_window_title();
}

// The new pane is already in panes_; it takes the place of the old one.
void App::put_in_place(int old_id, int new_id) {
    if (drag_ != Drag::kNone) {
        drag_ = Drag::kNone;
        drag_node_ = nullptr;
        ReleaseCapture();
    }
    layout_.replace_id(old_id, new_id);
    panes_.erase(old_id);
    if (active_id_ == old_id) active_id_ = new_id;
    if (zoomed_id_ == old_id) zoomed_id_ = new_id;
    high_surrogate_ = 0;
}

void App::close_port(Pane& pane) {
    save_sent_lines(pane.serial_config.port, pane.editor.history());
    note_port_closed(pane);
    int old_id = pane.id, new_id = 0;
    if (pane.covered) {
        new_id = pane.covered->id;
        pane.covered->rect = pane.rect;
        panes_[new_id] = std::move(pane.covered);
        if (focused_) panes_[new_id]->screen->focus_changed(true);
    } else {
        // The port was restored with the session, or its program has exited: start a new one there.
        new_id = next_id_++;
        if (!open_pane(new_id, pane.rect, directory_of(pane), "")) return;
    }
    put_in_place(old_id, new_id);
    name_mini();
    relayout();
    update_window_title();
    update_look();
}

void App::open_last_port() {
    std::string last = last_serial_port();
    if (last.empty()) {
        edit_port();
        return;
    }
    Pane* open = pane_of_port(last);
    if (open && open->id != active_id_) {
        // The last port is in use in another pane, so the user wants one more port.
        for (const SerialPort& port : available_serial_ports()) {
            if (pane_of_port(port.name)) continue;
            edit_port(load_serial_config(port.name));
            return;
        }
    }
    open_port(load_serial_config(last));
}

Pane* App::pane_of_port(const std::string& port) {
    for (auto& [pane_id, pane] : panes_)
        if (pane->serial && pane->serial_config.port == port) return pane.get();
    return nullptr;
}

void App::edit_port() {
    Pane* pane = active();
    if (!pane) return;
    std::string port = pane->serial ? pane->serial_config.port : last_serial_port();
    edit_port(port.empty() ? SerialConfig() : load_serial_config(port));
}

void App::edit_port(SerialConfig config) {
    if (!edit_serial_config(window_, config)) return;
    save_serial_config(config);
    for (auto& [pane_id, open] : panes_)
        if (open->serial && open->serial_config.port == config.port) start_serial(*open, config);
    open_port(config);
    repaint_all();
}

void App::reconnect_port(Pane& pane) { pane.serial->reconnect(); }

void App::show_serial_text(Pane& pane, const SerialFormatter::Text& text) {
    pane.screen->feed(text.screen.data(), text.screen.size());
    session_dirty_ = true;
    if (pane.serial_config.write_log && !pane.log.append(pane.serial_config, text.log)) {
        std::string note = "\r\n\x1b[0;93m" + translate(Text::kSerialNoLog, {to_utf8(log_folder_of(pane.serial_config))}) + "\x1b[0m\r\n";
        pane.screen->feed(note.data(), note.size());
    }
}

// Only to the file, not to the screen.
void App::add_to_log(Pane& pane, const std::string& note, const SYSTEMTIME& time) {
    std::string text;
    pane.formatter.add_log_note("--- " + note + " ---", date_text(time), time_text(time), text);
    if (pane.serial_config.write_log) pane.log.append(pane.serial_config, text);
}

// Shows in the log how long the port was open.
void App::note_port_closed(Pane& pane) {
    if (!pane.serial || !pane.log.is_open()) return;
    receive_serial(pane);  // what has come but is not shown yet
    SYSTEMTIME now;
    GetLocalTime(&now);
    add_to_log(pane, translate(Text::kSerialClosed, {pane.serial_config.port}), now);
}

void App::add_serial_note(Pane& pane, const std::string& note, const char* color, const SYSTEMTIME& time) {
    SerialFormatter::Text text;
    pane.formatter.add_note(note, date_text(time), time_text(time), text);
    size_t start = text.screen.compare(0, 2, "\r\n") == 0 ? 2 : 0;
    text.screen.insert(start, color);
    text.screen += "\x1b[0m";
    show_serial_text(pane, text);
}

void App::receive_serial(Pane& pane) {
    bool state_changed = false;
    for (const SerialEvent& event : pane.serial->take_events()) {
        const std::string& port = pane.serial_config.port;
        if (event.kind == SerialEvent::Kind::kBytes) {
            SerialFormatter::Text text;
            pane.formatter.add_bytes(event.bytes, date_text(event.time), time_text(event.time), text);
            show_serial_text(pane, text);
            continue;
        }
        if (event.kind == SerialEvent::Kind::kSilence) {
            add_to_log(pane, translate(Text::kSerialSilence, {port, event.bytes}), event.time);
            continue;
        }
        std::string note;
        if (event.kind == SerialEvent::Kind::kNotSent) {
            note = translate(Text::kSerialNotSent, {port});
        } else {
            pane.serial_state = event.state;
            pane.serial_error = event.error;
            // A manual reconnection is not a loss, so kReconnecting changes nothing.
            if (event.state == SerialState::kConnected) {
                pane.was_connected = true;
                pane.port_lost = false;
            } else if (event.state != SerialState::kReconnecting && event.state != SerialState::kConnecting) {
                pane.port_lost = pane.was_connected;
            }
            state_changed = true;
            note = event.state == SerialState::kConnected ? translate(Text::kSerialConnected, {describe(pane.serial_config)})
                                                          : to_utf8(title_of(pane));
        }
        add_serial_note(pane, "--- " + note + " ---", "\x1b[0;93m", event.time);
    }
    repaint(pane);
    if (state_changed && pane.id == active_id_) update_window_title();
    if (state_changed) update_look();
    if (GetTickCount64() - last_paint_ >= kFrameMs) UpdateWindow(window_);
}

void App::edit_line(Pane& pane, VTermKey key) {
    LineEditor& editor = pane.editor;
    switch (key) {
        case VTERM_KEY_ENTER: send_line(pane); break;
        case VTERM_KEY_BACKSPACE: editor.backspace(); break;
        case VTERM_KEY_DEL: editor.erase(); break;
        case VTERM_KEY_LEFT: editor.left(); break;
        case VTERM_KEY_RIGHT: editor.right(); break;
        case VTERM_KEY_HOME: editor.home(); break;
        case VTERM_KEY_END: editor.end(); break;
        case VTERM_KEY_UP: editor.previous(); break;
        case VTERM_KEY_DOWN: editor.next(); break;
        case VTERM_KEY_ESCAPE: editor.clear(); break;
        default: return;
    }
    repaint(pane);
}

void App::send_line(Pane& pane) {
    if (pane.serial_state != SerialState::kConnected) {
        MessageBeep(MB_ICONWARNING);  // the line stays in the field
        return;
    }
    std::string line = pane.editor.take();
    if (pane.serial_config.show_sent && !line.empty()) {
        SYSTEMTIME now;
        GetLocalTime(&now);
        add_serial_note(pane, "> " + line, "\x1b[0;96m", now);
    }
    pane.serial->write(line + line_end_bytes(pane.serial_config.line_end));
    before_input(pane);
}

// ---------------------------------------------------------------- Session

// Returns false if there is nothing to restore; the window is then set up as new.
bool App::restore_session(int show) {
    SavedSession session;
    if (!session_owner_ || !session_enabled() || !parse_session(load_session_text(), session)) return false;
    if (session.command != to_utf8(command_)) return false;
    Layout loaded;
    if (!loaded.deserialize(session.layout)) return false;
    std::vector<int> ids = loaded.pane_ids();
    if (ids.size() != session.panes.size()) return false;
    for (const SavedPane& saved : session.panes)
        if (std::find(ids.begin(), ids.end(), saved.id) == ids.end()) return false;

    if (session.right - session.left >= 200 && session.bottom - session.top >= 100) {
        WINDOWPLACEMENT placement = {};
        placement.length = sizeof(placement);
        placement.rcNormalPosition = {session.left, session.top, session.right, session.bottom};
        placement.showCmd = session.maximized ? SW_SHOWMAXIMIZED : static_cast<UINT>(show);
        SetWindowPlacement(window_, &placement);
    } else {
        ShowWindow(window_, show);
    }
    layout_.deserialize(session.layout);
    relayout();
    for (const SavedPane& saved : session.panes)
        for (const std::string& command : saved.commands) add_command(commands_, command);
    for (const SavedPane& saved : session.panes) {
        next_id_ = std::max(next_id_, saved.id + 1);
        std::wstring directory = to_wide(saved.directory);
        if (!directory_exists(directory)) directory.clear();
        if (is_port_name(saved.serial_port)) {
            open_serial_pane(saved.id, layout_.rect_of(saved.id), directory, saved.history,
                             load_serial_config(saved.serial_port));
            continue;
        }
        // A pane that did not start is removed; the error has already been shown.
        if (!open_pane(saved.id, layout_.rect_of(saved.id), directory, saved.history)) layout_.close(saved.id);
    }
    if (panes_.empty()) return true;
    set_active(find(session.active_id) ? session.active_id : panes_.begin()->first);
    relayout();
    return true;
}

void App::save_session() {
    if (!session_owner_ || panes_.empty() || !session_enabled()) return;
    SavedSession session;
    session.command = to_utf8(command_);
    // The next start opens the big window with all panes.
    WINDOWPLACEMENT placement = mini_ ? big_place_.placement : window_place(window_).placement;
    if (placement.rcNormalPosition.right > placement.rcNormalPosition.left) {
        const RECT& normal = placement.rcNormalPosition;
        session.left = normal.left;
        session.top = normal.top;
        session.right = normal.right;
        session.bottom = normal.bottom;
        session.maximized = placement.showCmd == SW_SHOWMAXIMIZED;
    }
    session.layout = layout_.serialize();
    session.active_id = active_id_;
    for (auto& [pane_id, pane] : panes_) {
        SavedPane saved = {pane_id, to_utf8(directory_of(*pane)), {}, {}, {}};
        if (pane->serial) {
            saved.history = pane->screen->history_text();
            saved.serial_port = pane->serial_config.port;
            save_sent_lines(saved.serial_port, pane->editor.history());
        } else {
            saved.history = pane->recalling ? pane->recalled_history
                                            : without_hidden_commands(pane->screen->history_text());
        }
        session.panes.push_back(std::move(saved));
    }
    session.panes.front().commands = commands_;  // one list for all panes
    if (save_session_text(serialize_session(session))) session_dirty_ = false;
}

// Lets the next window own the session while this process is still closing programs.
void App::release_session() {
    if (session_owner_) CloseHandle(session_owner_);
    session_owner_ = nullptr;
}

// ---------------------------------------------------------------- Input

void App::before_input(Pane& pane) {
    pane.screen->clear_selection();
    pane.screen->scroll_to(0);
    repaint(pane);
}

void App::send_key(VTermKey key, VTermModifier modifiers) {
    Pane* current = active();
    if (current && current->finished) {
        if (key == VTERM_KEY_ENTER) close_pane(current->id);
        return;
    }
    for_input_targets([&](Pane& pane) {
        if (pane.finished) return;
        if (pane.serial) {
            edit_line(pane, key);
            return;
        }
        before_input(pane);
        pane.screen->send_key(key, modifiers);
    });
}

void App::type_character(wchar_t unit, bool alt) {
    uint32_t code_point = unit;
    if (unit >= 0xD800 && unit < 0xDC00) {
        high_surrogate_ = unit;
        return;
    }
    if (unit >= 0xDC00 && unit < 0xE000) {
        if (!high_surrogate_) return;
        code_point = 0x10000 + ((high_surrogate_ - 0xD800u) << 10) + (unit - 0xDC00u);
    }
    high_surrogate_ = 0;
    for_input_targets([&](Pane& pane) {
        if (pane.finished) return;
        if (pane.serial) {
            // Nothing goes to the port without Enter, so control characters are ignored.
            if (alt || code_point < 0x20 || code_point == 0x7F) return;
            pane.editor.insert(static_cast<char32_t>(code_point));
            repaint(pane);
            return;
        }
        before_input(pane);
        pane.screen->send_char(code_point, alt);
    });
}

void App::copy() {
    Pane* pane = active();
    if (!pane || !pane->screen->has_selection()) return;
    std::wstring text;
    for (wchar_t unit : to_wide(pane->screen->selected_text())) {
        if (unit == L'\n') text += L'\r';
        text += unit;
    }
    if (text.empty() || !OpenClipboard(window_)) return;
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(memory), text.c_str(), bytes);
        GlobalUnlock(memory);
        if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

void App::paste() {
    if (!OpenClipboard(window_)) return;
    std::u32string text;
    if (HANDLE memory = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* source = static_cast<const wchar_t*>(GlobalLock(memory))) {
            text = to_code_points(source, GlobalSize(memory) / sizeof(wchar_t));
            GlobalUnlock(memory);
        }
    }
    CloseClipboard();
    paste_text(text);
}

void App::paste_text(const std::u32string& text) {
    if (text.empty()) return;
    std::vector<std::u32string> lines = split_lines(text);
    bool to_port = false;
    for_input_targets([&](Pane& pane) { to_port = to_port || pane.serial; });
    if (to_port && lines.size() > 1) {
        std::wstring question = text_of(Text::kConfirmPaste, {std::to_string(lines.size())});
        if (MessageBoxW(window_, question.c_str(), kAppName, MB_OKCANCEL | MB_ICONWARNING) != IDOK) return;
    }
    for_input_targets([&](Pane& pane) {
        if (pane.finished) return;
        if (pane.serial) {
            if (lines.size() > 1 && pane.serial_state != SerialState::kConnected) {
                MessageBeep(MB_ICONWARNING);
                return;
            }
            for (const std::u32string& line : lines) {
                pane.editor.insert(line);
                if (lines.size() > 1) send_line(pane);
            }
            repaint(pane);
            return;
        }
        before_input(pane);
        pane.screen->paste(text);
    });
}

void App::remember_selection(const Pane& pane) {
    std::wstring text = to_wide(pane.screen->selected_text());
    if (text.empty()) return;
    primary_ = to_code_points(text.data(), text.size());
    copy();  // like PuTTY: selected means copied
}

// Right button pastes, like in PuTTY: selecting has already copied the text.
// With Ctrl, or on the pane title, it opens the menu.
void App::right_click(int x_pos, int y_pos) {
    if (drag_ != Drag::kNone) return;
    Pane* pane = find(zoomed_id_ ? zoomed_id_ : layout_.pane_at(x_pos, y_pos));
    if (!pane) return;
    set_active(pane->id);
    bool on_text = over_text(*pane, x_pos, y_pos);
    if (!on_text || pressed(VK_CONTROL)) {
        show_menu(x_pos, y_pos);
    } else if (forward_mouse(*pane, x_pos, y_pos, 3, true)) {
        forward_mouse(*pane, x_pos, y_pos, 3, false);
    } else {
        paste();
    }
}

// Middle button: paste the last selection, or the clipboard if there is none.
void App::middle_click(int x_pos, int y_pos) {
    if (drag_ != Drag::kNone) return;
    Pane* pane = find(zoomed_id_ ? zoomed_id_ : layout_.pane_at(x_pos, y_pos));
    if (!pane || !over_text(*pane, x_pos, y_pos)) return;
    set_active(pane->id);
    if (forward_mouse(*pane, x_pos, y_pos, 2, true)) {
        forward_mouse(*pane, x_pos, y_pos, 2, false);
        return;
    }
    if (primary_.empty()) paste();
    else paste_text(primary_);
}

void App::change_font(int points) {
    font_points_ = std::clamp(points, kMinFontPoints, kMaxFontPoints);
    renderer_.set_scale(window_dpi(), font_points_);
    relayout();
}

// Keys of the terminal itself. Matched by key code, so the keyboard layout does not matter.
bool App::application_key(WPARAM key, bool control, bool shift, bool alt) {
    Pane* pane = active();
    if (!pane) return false;
    Direction direction;
    bool is_arrow = arrow_direction(key, direction);
    if (control && shift && !alt) {
        if (is_arrow) {
            bool sideways = direction == Direction::kLeft || direction == Direction::kRight;
            if (!zoomed_id_ && layout_.move_divider_by_key(active_id_, direction,
                    sideways ? renderer_.cell_width() : renderer_.cell_height())) relayout();
            return true;
        }
        switch (key) {
            case 'O': split(SplitKind::kTopBottom); return true;
            case 'E': split(SplitKind::kLeftRight); return true;
            case 'W': close_port_or_pane(); return true;
            case 'X': toggle_zoom(); return true;
            case 'M': shrink_to_pane(); return true;
            case 'C': copy(); return true;
            case 'S': open_last_port(); return true;
            case 'R': if (!pane->serial) return false; reconnect_port(*pane); return true;
            case 'V': paste(); return true;
            case VK_HOME: pane->screen->scroll_to(pane->screen->scrollback_size()); repaint(*pane); return true;
            case VK_END: pane->screen->scroll_to(0); repaint(*pane); return true;
            default: return false;
        }
    }
    if (alt && !control && !shift) {
        if (is_arrow) {
            int target = layout_.neighbour(active_id_, direction);
            if (target && (zoomed_id_ || mini_)) toggle_zoom();
            if (target) set_active(target);
            return true;
        }
        if (key == 'A') { start_broadcast(); return true; }
        if (key == 'O') { set_broadcast(false); return true; }
    }
    if (shift && !control && !alt) {
        if (key == VK_PRIOR || key == VK_NEXT) {
            int page = std::max(1, pane->screen->rows() - 1);
            pane->screen->scroll_by(key == VK_PRIOR ? page : -page);
            repaint(*pane);
            return true;
        }
        if (key == VK_INSERT) { paste(); return true; }
    }
    if (control && !shift && !alt) {
        switch (key) {
            case VK_INSERT: copy(); return true;
            case VK_OEM_PLUS: case VK_ADD: change_font(font_points_ + 1); return true;
            case VK_OEM_MINUS: case VK_SUBTRACT: change_font(font_points_ - 1); return true;
            case '0': case VK_NUMPAD0: change_font(kDefaultFontPoints); return true;
            default: break;
        }
    }
    return false;
}

// true = message handled, TranslateMessage is not needed.
bool App::key_down(const MSG& message) {
    WPARAM key = message.wParam;
    bool control = pressed(VK_CONTROL), shift = pressed(VK_SHIFT), alt = pressed(VK_MENU);
    if (application_key(key, control, shift, alt)) return true;
    if (alt && !control && (key == VK_F4 || key == VK_SPACE)) return false;
    VTermKey special = translate_key(key);
    if (special != VTERM_KEY_NONE) {
        if (alt && (key == VK_TAB || key == VK_ESCAPE)) return false;  // system shortcuts
        send_key(special, current_modifiers());
        return true;
    }
    // Send Ctrl+letter ourselves: this way Ctrl+C also works in the Russian layout.
    if (control && !alt && key >= 'A' && key <= 'Z') {
        type_character(static_cast<wchar_t>(key - 'A' + 1), false);
        return true;
    }
    if (control && !alt && key == VK_SPACE) {
        type_character(0, false);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- Mouse

TextPosition App::text_position(const Pane& pane, int x_pos, int y_pos) const {
    PaneRect grid = renderer_.grid_rect(output_rect(pane));
    int column = std::clamp((x_pos - grid.left) / renderer_.cell_width(), 0, pane.screen->columns() - 1);
    int row = std::clamp((y_pos - grid.top) / renderer_.cell_height(), 0, pane.screen->rows() - 1);
    return {pane.screen->view_top() + row, column};
}

bool App::forward_mouse(Pane& pane, int x_pos, int y_pos, int button, bool is_pressed) {
    if (pane.serial || pane.screen->mouse_mode() == VTERM_PROP_MOUSE_NONE || pressed(VK_SHIFT) || pane.finished) return false;
    TextPosition position = text_position(pane, x_pos, y_pos);
    pane.screen->send_mouse(static_cast<int>(position.line - pane.screen->view_top()), position.column, button,
                            is_pressed, current_modifiers());
    return true;
}

void App::mouse_down(int x_pos, int y_pos, bool double_click) {
    if (!zoomed_id_) {
        if (LayoutNode* node = layout_.divider_at(x_pos, y_pos, renderer_.scaled(2))) {
            drag_ = Drag::kDivider;
            drag_node_ = node;
            SetCapture(window_);
            return;
        }
    }
    int pane_id = zoomed_id_ ? zoomed_id_ : layout_.pane_at(x_pos, y_pos);
    Pane* pane = find(pane_id);
    if (!pane) return;
    set_active(pane_id);
    drag_pane_ = pane_id;
    if (pane->serial && renderer_.button_rect(pane->rect, text_of(Text::kSerialReconnect)).contains(x_pos, y_pos)) {
        if (!double_click) reconnect_port(*pane);
        return;
    }
    if (renderer_.scrollbar_rect(output_rect(*pane)).contains(x_pos, y_pos)) {
        PaneRect thumb = renderer_.scrollbar_thumb(output_rect(*pane), *pane->screen);
        drag_ = Drag::kScrollbar;
        drag_offset_ = y_pos >= thumb.top && y_pos < thumb.bottom ? y_pos - thumb.top : thumb.height() / 2;
        SetCapture(window_);
        drag_scrollbar(y_pos);
        return;
    }
    if (!renderer_.grid_rect(output_rect(*pane)).contains(x_pos, y_pos)) return;
    SetCapture(window_);
    if (forward_mouse(*pane, x_pos, y_pos, 1, true)) {
        drag_ = Drag::kProgram;
        return;
    }
    TextPosition position = text_position(*pane, x_pos, y_pos);
    pane->screen->clear_selection();
    drag_ = Drag::kSelection;
    selection_anchor_ = position;
    selection_started_ = false;
    if (double_click) {
        pane->screen->select_word(position);
        remember_selection(*pane);
        drag_ = Drag::kNone;
        ReleaseCapture();
    } else {
        SetTimer(window_, kSelectionTimer, 50, nullptr);  // scrolls when dragged past the edge
    }
    repaint(*pane);
}

void App::extend_selection(int x_pos, int y_pos) {
    Pane* pane = find(drag_pane_);
    if (!pane) return;
    TextPosition position = text_position(*pane, x_pos, y_pos);
    if (!selection_started_ && position == selection_anchor_) return;
    selection_started_ = true;
    pane->screen->select(selection_anchor_, position);
    repaint(*pane);
}

void App::drag_scrollbar(int y_pos) {
    Pane* pane = find(drag_pane_);
    if (!pane) return;
    PaneRect track = renderer_.scrollbar_rect(output_rect(*pane));
    int travel = track.height() - renderer_.scrollbar_thumb(output_rect(*pane), *pane->screen).height();
    if (travel <= 0) return;
    int above = MulDiv(std::clamp(y_pos - drag_offset_ - track.top, 0, travel), pane->screen->scrollback_size(), travel);
    pane->screen->scroll_to(pane->screen->scrollback_size() - above);
    repaint(*pane);
}

void App::mouse_move(int x_pos, int y_pos) {
    switch (drag_) {
        case Drag::kDivider:
            layout_.drag_divider(drag_node_, x_pos, y_pos);
            relayout();
            break;
        case Drag::kSelection: extend_selection(x_pos, y_pos); break;
        case Drag::kScrollbar: drag_scrollbar(y_pos); break;
        case Drag::kProgram:
        case Drag::kNone: {
            int pane_id = drag_ == Drag::kProgram ? drag_pane_ : zoomed_id_ ? zoomed_id_ : layout_.pane_at(x_pos, y_pos);
            Pane* pane = find(pane_id);
            if (!pane || pane->finished || pane->screen->mouse_mode() == VTERM_PROP_MOUSE_NONE) break;
            TextPosition position = text_position(*pane, x_pos, y_pos);
            pane->screen->send_mouse_move(static_cast<int>(position.line - pane->screen->view_top()),
                                          position.column, current_modifiers());
            break;
        }
    }
}

void App::mouse_up(int x_pos, int y_pos) {
    Drag finished_drag = drag_;
    drag_ = Drag::kNone;
    drag_node_ = nullptr;
    KillTimer(window_, kSelectionTimer);
    if (GetCapture() == window_) ReleaseCapture();
    if (finished_drag == Drag::kSelection && selection_started_)
        if (Pane* pane = find(drag_pane_)) remember_selection(*pane);
    if (finished_drag == Drag::kProgram)
        if (Pane* pane = find(drag_pane_)) forward_mouse(*pane, x_pos, y_pos, 1, false);
}

void App::mouse_wheel(int x_pos, int y_pos, int delta) {
    if (pressed(VK_CONTROL)) {
        change_font(font_points_ + (delta > 0 ? 1 : -1));
        return;
    }
    Pane* pane = find(zoomed_id_ ? zoomed_id_ : layout_.pane_at(x_pos, y_pos));
    if (!pane) return;
    wheel_remainder_ += delta;
    int notches = wheel_remainder_ / WHEEL_DELTA;
    wheel_remainder_ -= notches * WHEEL_DELTA;
    if (!notches) return;
    for (int i = 0; i < std::abs(notches); i++) {
        if (forward_mouse(*pane, x_pos, y_pos, notches > 0 ? 4 : 5, true)) continue;
        if (pane->session && pane->screen->alternate_screen() && !pane->finished) {
            for (int step = 0; step < kWheelLines; step++)
                pane->screen->send_key(notches > 0 ? VTERM_KEY_UP : VTERM_KEY_DOWN, VTERM_MOD_NONE);
        } else {
            pane->screen->scroll_by(notches > 0 ? kWheelLines : -kWheelLines);
        }
    }
    repaint(*pane);
}

void App::show_menu(int x_pos, int y_pos) {
    HMENU menu = CreatePopupMenu();
    UINT copy_state = active()->screen->has_selection() ? MF_ENABLED : MF_GRAYED;
    AppendMenuW(menu, MF_STRING | copy_state, kMenuCopy, (text_of(Text::kMenuCopy) + L"\tCtrl+Shift+C").c_str());
    AppendMenuW(menu, MF_STRING, kMenuPaste, (text_of(Text::kMenuPaste) + L"\tCtrl+Shift+V").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuSplitTopBottom, (text_of(Text::kMenuSplitTopBottom) + L"\tCtrl+Shift+O").c_str());
    AppendMenuW(menu, MF_STRING, kMenuSplitLeftRight, (text_of(Text::kMenuSplitLeftRight) + L"\tCtrl+Shift+E").c_str());
    AppendMenuW(menu, MF_STRING | (zoomed_id_ && !mini_ ? MF_CHECKED : 0), kMenuZoom, (text_of(Text::kMenuZoom) + L"\tCtrl+Shift+X").c_str());
    AppendMenuW(menu, MF_STRING | (mini_ ? MF_CHECKED : 0), kMenuMini, (text_of(Text::kMenuMini) + L"\tCtrl+Shift+M").c_str());
    AppendMenuW(menu, MF_STRING | (broadcast_ ? MF_CHECKED : 0) | (broadcast_ || panes_.size() > 1 ? 0 : MF_GRAYED), kMenuBroadcast,
                (text_of(Text::kMenuBroadcast) + (broadcast_ ? L"\tAlt+O" : L"\tAlt+A")).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuClose,
                ((active()->serial ? text_of(Text::kMenuSerialClose, {active()->serial_config.port}) : text_of(Text::kMenuClose)) +
                 L"\tCtrl+Shift+W").c_str());
    std::vector<LanguageInfo> languages = available_languages();
    std::string saved = saved_language();
    HMENU language_menu = CreatePopupMenu();
    AppendMenuW(language_menu, MF_STRING | (saved.empty() ? MF_CHECKED : 0), kMenuLanguageAuto,
                text_of(Text::kMenuLanguageAuto).c_str());
    for (size_t i = 0; i < languages.size(); i++)
        AppendMenuW(language_menu, MF_STRING | (languages[i].code == saved ? MF_CHECKED : 0), kMenuLanguageFirst + i,
                    to_wide(languages[i].name).c_str());
    // The submenu is destroyed together with the menu.
    InsertMenuW(menu, kMenuClose, MF_BYCOMMAND | MF_POPUP, reinterpret_cast<UINT_PTR>(language_menu),
                text_of(Text::kMenuLanguage).c_str());
    InsertMenuW(menu, kMenuClose, MF_BYCOMMAND | MF_STRING | (session_enabled() ? MF_CHECKED : 0), kMenuSession,
                text_of(Text::kMenuSession).c_str());
    WindowLook look = look_;
    UINT look_state = look.on_top || mini_ ? MF_ENABLED : MF_GRAYED;
    HMENU look_menu = CreatePopupMenu();
    AppendMenuW(look_menu, MF_STRING | (look.on_top ? MF_CHECKED : 0), kMenuOnTop, text_of(Text::kMenuOnTop).c_str());
    AppendMenuW(look_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(look_menu, MF_STRING | MF_GRAYED, 0, text_of(Text::kMenuInactive).c_str());
    constexpr UINT opacity_count = sizeof(kOpacities) / sizeof(kOpacities[0]);
    for (UINT i = 0; i < opacity_count; i++) {
        AppendMenuW(look_menu, MF_STRING | look_state, kMenuOpacityFirst + i, (std::to_wstring(kOpacities[i]) + L" %").c_str());
        if (kOpacities[i] == look.inactive_opacity)
            CheckMenuRadioItem(look_menu, kMenuOpacityFirst + i, kMenuOpacityFirst + i, kMenuOpacityFirst + i, MF_BYCOMMAND);
    }
    AppendMenuW(look_menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(look_menu, MF_STRING | look_state | (look.bright_on_loss ? MF_CHECKED : 0), kMenuBrightOnLoss,
                text_of(Text::kMenuBrightOnLoss).c_str());
    AppendMenuW(look_menu, MF_STRING | (look.bright_on_loss ? look_state : MF_GRAYED) | (look.fade_after_return ? MF_CHECKED : 0),
                kMenuFadeAfterReturn, text_of(Text::kMenuFadeAfterReturn).c_str());
    InsertMenuW(menu, kMenuSession, MF_BYCOMMAND | MF_POPUP, reinterpret_cast<UINT_PTR>(look_menu),
                text_of(Text::kMenuLook).c_str());
    InsertMenuW(menu, kMenuClose, MF_BYCOMMAND | MF_STRING, kMenuKeys, text_of(Text::kMenuKeys).c_str());
    HMENU serial_menu = CreatePopupMenu();
    std::vector<SerialPort> ports = available_serial_ports();
    std::string last_port = last_serial_port();
    if (!last_port.empty())
        AppendMenuW(serial_menu, MF_STRING, kMenuSerialLast,
                    (text_of(Text::kMenuSerialLast, {last_port}) + L"\tCtrl+Shift+S").c_str());
    if (active()->serial)
        AppendMenuW(serial_menu, MF_STRING, kMenuSerialReconnect,
                    (text_of(Text::kSerialReconnect) + L"\tCtrl+Shift+R").c_str());
    if (!last_port.empty() || active()->serial) AppendMenuW(serial_menu, MF_SEPARATOR, 0, nullptr);
    if (ports.size() > kMenuLanguageAuto - kMenuSerialFirst) ports.resize(kMenuLanguageAuto - kMenuSerialFirst);
    for (size_t i = 0; i < ports.size(); i++) {
        bool open = active()->serial && active()->serial_config.port == ports[i].name;
        std::wstring name = to_wide(ports[i].name) + (ports[i].description.empty() ? L"" : L" - " + ports[i].description);
        AppendMenuW(serial_menu, MF_STRING | (open ? MF_CHECKED : 0), kMenuSerialFirst + i, name.c_str());
    }
    if (!ports.empty()) AppendMenuW(serial_menu, MF_SEPARATOR, 0, nullptr);
    if (active()->serial)
        AppendMenuW(serial_menu, MF_STRING | (active()->serial_config.wrap_lines ? MF_CHECKED : 0), kMenuSerialWrap,
                    text_of(Text::kMenuSerialWrap).c_str());
    AppendMenuW(serial_menu, MF_STRING, kMenuSerialSettings, text_of(Text::kMenuSerialSettings).c_str());
    InsertMenuW(menu, kMenuSplitTopBottom, MF_BYCOMMAND | MF_POPUP, reinterpret_cast<UINT_PTR>(serial_menu),
                text_of(Text::kMenuSerial).c_str());
    POINT point = {x_pos, y_pos};
    ClientToScreen(window_, &point);
    UINT chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (!active()) return;
    if (chosen == kMenuLanguageAuto) choose_language("");
    if (chosen >= kMenuLanguageFirst && chosen - kMenuLanguageFirst < languages.size())
        choose_language(languages[chosen - kMenuLanguageFirst].code);
    if (chosen >= kMenuSerialFirst && chosen - kMenuSerialFirst < ports.size())
        open_port(load_serial_config(ports[chosen - kMenuSerialFirst].name));
    if (chosen >= kMenuOpacityFirst && chosen - kMenuOpacityFirst < opacity_count) {
        look.inactive_opacity = kOpacities[chosen - kMenuOpacityFirst];
        change_look(look);
    }
    switch (chosen) {
        case kMenuSerialLast: open_last_port(); break;
        case kMenuSerialReconnect: if (active()->serial) reconnect_port(*active()); break;
        case kMenuSerialSettings: edit_port(); break;
        case kMenuSerialWrap: {
            Pane* pane = active();
            if (!pane->serial) break;
            pane->serial_config.wrap_lines = !pane->serial_config.wrap_lines;
            pane->screen->set_wrap(pane->serial_config.wrap_lines);
            save_serial_config(pane->serial_config);
            repaint(*pane);
            break;
        }
        case kMenuCopy: copy(); break;
        case kMenuPaste: paste(); break;
        case kMenuSplitTopBottom: split(SplitKind::kTopBottom); break;
        case kMenuSplitLeftRight: split(SplitKind::kLeftRight); break;
        case kMenuZoom: toggle_zoom(); break;
        case kMenuMini: shrink_to_pane(); break;
        case kMenuBroadcast:
            if (broadcast_) set_broadcast(false);
            else start_broadcast();
            break;
        case kMenuKeys: show_keys(window_); break;
        case kMenuOnTop: look.on_top = !look.on_top; change_look(look); break;
        case kMenuBrightOnLoss: look.bright_on_loss = !look.bright_on_loss; change_look(look); break;
        case kMenuFadeAfterReturn: look.fade_after_return = !look.fade_after_return; change_look(look); break;
        case kMenuClose: close_port_or_pane(); break;
        case kMenuSession:
            enable_session(!session_enabled());
            save_session();
            break;
        default: break;
    }
}

void App::choose_language(const std::string& code) {
    change_language(code);
    update_window_title();
    repaint_all();
}

// ---------------------------------------------------------------- Output and drawing

void App::receive_output(int pane_id) {
    Pane* pane = find_with_covered(pane_id);
    if (!pane) return;
    if (pane->serial) {
        receive_serial(*pane);
        return;
    }
    std::string output = pane->session->take_output();
    if (output.empty()) return;
    std::string previous_title = pane->screen->title();
    pane->screen->feed(output.data(), output.size());
    session_dirty_ = true;
    if (is_plain_cmd() && !pane->recalling)
        for (const std::string& line : pane->screen->take_prompt_lines())
            add_command(commands_, command_from_prompt(line));
    if (!pane->recalling) repaint(*pane);
    if (pane->screen->title() != previous_title) {
        read_directory_from_title(*pane);
        if (pane_id == active_id_) update_window_title();
    }
    // Continuous output must not leave the window without repainting.
    if (GetTickCount64() - last_paint_ >= kFrameMs) UpdateWindow(window_);
}

void App::program_exited(int pane_id, DWORD exit_code) {
    Pane* pane = find(pane_id);
    if (!pane) {
        for (auto& [port_id, shown] : panes_)
            if (shown->covered && shown->covered->id == pane_id) shown->covered.reset();
        return;
    }
    receive_output(pane_id);
    if (exit_code == 0 || GetTickCount64() - pane->start_time > kQuickExitMs) {
        close_pane(pane_id);
        return;
    }
    pane->finished = true;
    std::string note = "\r\n\x1b[0;93m[" +
                       translate(Text::kPaneExited, {std::to_string(static_cast<int>(exit_code))}) + "]\x1b[0m\r\n";
    pane->screen->feed(note.data(), note.size());
    repaint(*pane);
}

void App::repaint(Pane& pane) {
    pane.dirty = true;
    RECT area = {pane.rect.left, pane.rect.top, pane.rect.right, pane.rect.bottom};
    InvalidateRect(window_, &area, FALSE);
}

void App::repaint_all() {
    frame_dirty_ = true;
    InvalidateRect(window_, nullptr, FALSE);
}

void App::release_buffer() {
    if (!buffer_context_) return;
    SelectObject(buffer_context_, buffer_previous_);
    DeleteObject(buffer_bitmap_);
    DeleteDC(buffer_context_);
    buffer_context_ = nullptr;
    buffer_bitmap_ = nullptr;
}

void App::paint() {
    PAINTSTRUCT paint_info;
    HDC context = BeginPaint(window_, &paint_info);
    RECT client;
    GetClientRect(window_, &client);
    if (client.right > 0 && client.bottom > 0) {
        if (!buffer_context_ || buffer_width_ != client.right || buffer_height_ != client.bottom) {
            release_buffer();
            buffer_context_ = CreateCompatibleDC(context);
            buffer_bitmap_ = CreateCompatibleBitmap(context, client.right, client.bottom);
            buffer_previous_ = SelectObject(buffer_context_, buffer_bitmap_);
            buffer_width_ = client.right;
            buffer_height_ = client.bottom;
            frame_dirty_ = true;
        }
        if (frame_dirty_) fill_rect(buffer_context_, {0, 0, buffer_width_, buffer_height_}, RGB(90, 94, 102));
        for (auto& [pane_id, pane] : panes_) {
            if (zoomed_id_ && pane_id != zoomed_id_) continue;
            if (!pane->dirty && !frame_dirty_) continue;
            PaneView view = {pane->screen.get(), pane->rect, title_of(*pane), focused_ && pane_id == active_id_,
                             focused_ && broadcast_, nullptr, L"", L""};
            if (pane->serial) {
                view.input = &pane->editor;
                view.prompt = to_wide(pane->serial_config.port) + L"> ";
                view.button = text_of(Text::kSerialReconnect);
            }
            renderer_.draw_pane(buffer_context_, view);
            pane->dirty = false;
        }
        frame_dirty_ = false;
        const RECT& area = paint_info.rcPaint;
        BitBlt(context, area.left, area.top, area.right - area.left, area.bottom - area.top,
               buffer_context_, area.left, area.top, SRCCOPY);
    }
    EndPaint(window_, &paint_info);
    last_paint_ = GetTickCount64();
}

void App::update_window_title() {
    Pane* pane = active();
    if (!pane) return;
    std::wstring title = title_of(*pane);
    title += std::wstring(L" - ") + kAppName + L" " + kVersion + L" " + kPlatform;
    if (zoomed_id_ && !mini_) title += L" [" + text_of(Text::kTitleZoomed, {std::to_string(panes_.size())}) + L"]";
    if (broadcast_) title += L" [" + text_of(Text::kTitleBroadcast) + L"]";
    SetWindowTextW(window_, title.c_str());
}

void App::update_look() {
    bool lost = false;
    for (auto& [pane_id, pane] : panes_) lost = lost || pane->port_lost;
    WindowLook look = look_;
    look.on_top = look.on_top || mini_;
    shown_opacity_ = opacity_.update(look, app_active_, lost);
    apply_window_look(window_, look, shown_opacity_);
}

void App::change_look(const WindowLook& look) {
    look_ = look;
    save_window_look(look_);
    update_look();
}

UINT App::window_dpi() const {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static const auto get_dpi = reinterpret_cast<GetDpiForWindowFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    UINT dpi = get_dpi ? get_dpi(window_) : 0;
    return dpi ? dpi : 96;
}

// ---------------------------------------------------------------- Window

LRESULT CALLBACK App::window_procedure(HWND window, UINT message, WPARAM wide, LPARAM low) {
    if (message == WM_NCCREATE) {
        auto* parameters = reinterpret_cast<CREATESTRUCTW*>(low);
        auto* created = static_cast<App*>(parameters->lpCreateParams);
        created->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return app ? app->handle(message, wide, low) : DefWindowProcW(window, message, wide, low);
}

LRESULT App::handle(UINT message, WPARAM wide, LPARAM low) {
    int x_pos = GET_X_LPARAM(low), y_pos = GET_Y_LPARAM(low);
    switch (message) {
        case kMessageOutput: receive_output(static_cast<int>(wide)); return 0;
        case kMessageExit: program_exited(static_cast<int>(wide), static_cast<DWORD>(low)); return 0;
        case WM_PAINT: paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: if (wide != SIZE_MINIMIZED) relayout(); return 0;
        // "Move" and "Size" of the system menu, with the keyboard.
        case WM_ENTERSIZEMOVE: user_moving_ = true; return 0;
        case WM_EXITSIZEMOVE:
            user_moving_ = false;
            if (mini_) mini_moved_ = mini_sized_ = true;
            return 0;
        case WM_ACTIVATEAPP:
            app_active_ = wide != 0;
            update_look();
            break;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            focused_ = message == WM_SETFOCUS;
            if (Pane* pane = active()) pane->screen->focus_changed(focused_);
            repaint_all();
            return 0;
        case WM_CHAR: type_character(static_cast<wchar_t>(wide), false); return 0;
        case WM_SYSCHAR:
            if (wide == L' ') break;  // Alt+Space: system menu
            type_character(static_cast<wchar_t>(wide), true);
            return 0;
        case WM_SYSCOMMAND:
            // A single Alt or F10 must not move focus to the window menu.
            if ((wide & 0xFFF0) == SC_KEYMENU && low != ' ') return 0;
            break;
        case WM_LBUTTONDOWN: mouse_down(x_pos, y_pos, false); return 0;
        case WM_LBUTTONDBLCLK: mouse_down(x_pos, y_pos, true); return 0;
        case WM_LBUTTONUP:
            if (window_drag_) end_window_drag();
            else mouse_up(x_pos, y_pos);
            return 0;
        case WM_NCLBUTTONDOWN:
            if (!mini_ || IsZoomed(window_) || (wide != HTCAPTION && edges_of(static_cast<int>(wide)) == kDragMove)) break;
            start_window_drag(static_cast<int>(wide));
            return 0;
        case WM_WINDOWPOSCHANGING: {
            constexpr UINT kStateChanged = 0x8000;  // minimized, maximized or restored
            auto* position = reinterpret_cast<WINDOWPOS*>(low);
            if (mini_ && !placing_ && !user_moving_ && !(position->flags & kStateChanged) && !IsIconic(window_) &&
                !IsZoomed(window_)) position->flags |= SWP_NOMOVE | SWP_NOSIZE;
            break;
        }
        case WM_DISPLAYCHANGE:
            // Windows could not move the small window from a disconnected monitor, so it is done here.
            if (mini_ && !IsIconic(window_) && !IsZoomed(window_)) {
                RECT rect;
                GetWindowRect(window_, &rect);
                user_moving_ = true;
                move_window(window_, rect);
                user_moving_ = false;
            }
            break;
        case WM_MBUTTONDOWN: middle_click(x_pos, y_pos); return 0;
        case WM_MBUTTONDBLCLK: middle_click(x_pos, y_pos); return 0;
        case WM_MOUSEMOVE:
            if (window_drag_) drag_window();
            else mouse_move(x_pos, y_pos);
            return 0;
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(low) != window_) {
                window_drag_ = 0;
                drag_ = Drag::kNone;
                drag_node_ = nullptr;
                KillTimer(window_, kSelectionTimer);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT point = {x_pos, y_pos};
            ScreenToClient(window_, &point);
            mouse_wheel(point.x, point.y, GET_WHEEL_DELTA_WPARAM(wide));
            return 0;
        }
        case WM_RBUTTONUP: right_click(x_pos, y_pos); return 0;
        case WM_TIMER:
            if (wide == kSessionTimer && session_dirty_) save_session();
            if (wide == kRecallTimer) finish_recalls();
            if (wide == kSelectionTimer && drag_ == Drag::kSelection) {
                Pane* pane = find(drag_pane_);
                POINT point;
                GetCursorPos(&point);
                ScreenToClient(window_, &point);
                if (!pane) return 0;
                PaneRect grid = renderer_.grid_rect(output_rect(*pane));
                if (point.y < grid.top) pane->screen->scroll_by(1);
                else if (point.y >= grid.bottom) pane->screen->scroll_by(-1);
                else return 0;
                extend_selection(point.x, point.y);
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(low) == HTCLIENT) {
                POINT point;
                GetCursorPos(&point);
                ScreenToClient(window_, &point);
                LayoutNode* node = zoomed_id_ ? nullptr : layout_.divider_at(point.x, point.y, renderer_.scaled(2));
                Pane* pane = find(zoomed_id_ ? zoomed_id_ : layout_.pane_at(point.x, point.y));
                const wchar_t* shape = IDC_ARROW;
                if (node) shape = node->kind == SplitKind::kLeftRight ? IDC_SIZEWE : IDC_SIZENS;
                // The I-beam inverts the background, so on a gray half-transparent window it cannot be seen.
                else if (shown_opacity_ == 100 && pane && over_text(*pane, point.x, point.y)) shape = IDC_IBEAM;
                SetCursor(LoadCursorW(nullptr, shape));
                return TRUE;
            }
            break;
        case WM_DPICHANGED: {
            renderer_.set_scale(HIWORD(wide), font_points_);
            const RECT* suggested = reinterpret_cast<const RECT*>(low);
            bool was_moving = user_moving_;
            user_moving_ = true;
            SetWindowPos(window_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            user_moving_ = was_moving;
            if (window_drag_) {  // the size has changed: continue from here
                GetCursorPos(&window_drag_from_);
                GetWindowRect(window_, &window_drag_rect_);
            }
            relayout();
            return 0;
        }
        case WM_CLOSE:
            if (panes_.size() > 1) {
                std::wstring question = text_of(Text::kConfirmClose, {std::to_string(panes_.size())});
                if (MessageBoxW(window_, question.c_str(), kAppName, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 0;
            }
            save_session();
            DestroyWindow(window_);
            return 0;
        case WM_ENDSESSION:
            if (wide) {
                save_session();
                remember_mini_place();
            }
            return 0;
        case WM_DESTROY:
            remember_mini_place();
            release_session();
            for (auto& [pane_id, pane] : panes_) note_port_closed(*pane);
            panes_.clear();
            release_buffer();
            PostQuitMessage(0);
            return 0;
        default: break;
    }
    return DefWindowProcW(window_, message, wide, low);
}

bool App::create(const std::wstring& command, int show) {
    command_ = command;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW window_class = {};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_DBLCLKS;
    window_class.lpfnWndProc = window_procedure;
    window_class.hInstance = instance;
    window_class.hIcon = load_icon(SM_CXICON, SM_CYICON);
    window_class.hIconSm = load_icon(SM_CXSMICON, SM_CYSMICON);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = kAppName;
    RegisterClassExW(&window_class);
    CreateWindowExW(0, kAppName, kAppName, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 640,
                    nullptr, nullptr, instance, this);
    if (!window_) return false;
    UINT dpi = window_dpi();
    renderer_.set_scale(dpi, font_points_);
    SetWindowPos(window_, nullptr, 0, 0, MulDiv(1000, dpi, 96), MulDiv(640, dpi, 96),
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    look_ = load_window_look();
    update_look();
    // Only one window works with the session; the others start empty and do not overwrite it.
    session_owner_ = CreateMutexW(nullptr, FALSE, L"Local\\WinTerminatorSession");
    if (GetLastError() == ERROR_ALREADY_EXISTS) release_session();
    if (restore_session(show)) {
        if (panes_.empty()) {
            DestroyWindow(window_);
            return false;
        }
        SetTimer(window_, kSessionTimer, kSessionSaveMs, nullptr);
        return true;
    }
    if (session_owner_) forget_mini_windows();
    int first_id = next_id_++;
    layout_.set_root(first_id);
    relayout();
    if (!open_pane(first_id, layout_.rect_of(first_id), L"", "")) {
        DestroyWindow(window_);
        return false;
    }
    set_active(first_id);
    ShowWindow(window_, show);
    SetTimer(window_, kSessionTimer, kSessionSaveMs, nullptr);
    return true;
}

int App::run() {
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        bool is_key = message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN;
        if (is_key && message.hwnd == window_ && key_down(message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

// Everything after the exe name is the pane command as is, with quotes.
std::wstring command_from_arguments() {
    const wchar_t* cursor = GetCommandLineW();
    bool quoted = false;
    for (; *cursor && (quoted || (*cursor != L' ' && *cursor != L'\t')); cursor++)
        if (*cursor == L'"') quoted = !quoted;
    while (*cursor == L' ' || *cursor == L'\t') cursor++;
    return *cursor ? cursor : L"cmd.exe";
}
}  // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int show) {
    initialize_language();
    if (!ConPtySession::supported()) {
        MessageBoxW(nullptr, text_of(Text::kErrorNoConPty).c_str(), kAppName, MB_ICONERROR);
        return 1;
    }
    // If we were started with redirection, programs in panes would inherit
    // foreign standard handles and their output would bypass the pane.
    for (DWORD stream : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) SetStdHandle(stream, nullptr);
    set_directory_prompt();
    int exit_code = 1;
    {
        App app;
        if (app.create(command_from_arguments(), show)) exit_code = app.run();
    }
    ConPtySession::wait_for_cleanup(3000);
    // Do not wait for hung programs: the system will close their pseudoconsole.
    ExitProcess(static_cast<UINT>(exit_code));
}
