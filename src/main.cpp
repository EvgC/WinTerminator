// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
// WinTerminator: window, panes, keys and mouse.
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "conpty_session.h"
#include "language.h"
#include "layout.h"
#include "renderer.h"
#include "session.h"
#include "settings.h"
#include "terminal_screen.h"

namespace {
constexpr wchar_t kAppName[] = L"WinTerminator";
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
    std::unique_ptr<ConPtySession> session;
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
};

enum MenuCommand : UINT {
    kMenuCopy = 1, kMenuPaste, kMenuSplitTopBottom, kMenuSplitLeftRight, kMenuZoom, kMenuBroadcast, kMenuClose, kMenuSession,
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
    Pane* active() { return find(active_id_); }
    bool open_pane(int pane_id, const PaneRect& rect, const std::wstring& directory, const std::string& history);
    bool is_plain_cmd() const { return command_ == L"cmd.exe" || command_ == L"cmd"; }
    void finish_recalls();
    void split(SplitKind kind);
    void read_directory_from_title(Pane& pane);
    std::wstring directory_of(Pane& pane);
    void close_pane(int pane_id);
    void set_active(int pane_id);
    void toggle_zoom();
    void set_broadcast(bool enabled);
    void relayout();
    void grid_size(const PaneRect& rect, int& rows, int& columns) const;
    void for_input_targets(const std::function<void(Pane&)>& action);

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

void App::grid_size(const PaneRect& rect, int& rows, int& columns) const {
    PaneRect grid = renderer_.grid_rect(rect);
    rows = std::clamp(grid.height() / renderer_.cell_height(), 1, 1000);
    columns = std::clamp(grid.width() / renderer_.cell_width(), 2, 1000);
}

// The Up key in cmd uses a list that lives in the console and cannot be loaded from outside.
// But lines read by "set /p" get into the same list, so a new cmd first reads the old commands
// this way. They are only stored in a variable, never executed.
std::wstring recall_command(size_t count, int limit) {
    std::wstring command = L"cmd.exe /k \"doskey /listsize=" + std::to_wstring(limit);
    if (count)
        command += L"&(for /l %a in (1,1," + std::to_wstring(count) + L") do @set /p \"WT_LINE=\")&set \"WT_LINE=\"&cls";
    return command + L"\"";
}

bool App::open_pane(int pane_id, const PaneRect& rect, const std::wstring& directory, const std::string& history) {
    auto pane = std::make_unique<Pane>();
    pane->id = pane_id;
    pane->rect = rect;
    pane->fallback_title = command_;
    pane->start_time = GetTickCount64();
    pane->directory = directory;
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
    for (auto& [pane_id, pane] : panes_) {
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
    if (!pane.reports_directory) {
        std::wstring directory = pane.session->current_directory();
        if (!directory.empty()) pane.directory = directory;
    }
    return pane.directory;
}

void App::split(SplitKind kind) {
    if (zoomed_id_) toggle_zoom();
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
    int next_focus = layout_.close(pane_id);
    panes_.erase(pane_id);
    if (panes_.empty()) {
        DestroyWindow(window_);
        return;
    }
    if (zoomed_id_ == pane_id) zoomed_id_ = 0;
    if (active_id_ == pane_id) {
        active_id_ = 0;
        if (zoomed_id_) next_focus = zoomed_id_;
        set_active(next_focus);
    }
    relayout();
    update_window_title();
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

void App::toggle_zoom() {
    zoomed_id_ = zoomed_id_ ? 0 : (panes_.size() > 1 ? active_id_ : 0);
    relayout();
    update_window_title();
}

void App::set_broadcast(bool enabled) {
    broadcast_ = enabled;
    repaint_all();
    update_window_title();
}

void App::relayout() {
    RECT client;
    GetClientRect(window_, &client);
    if (client.right <= 0 || client.bottom <= 0) return;  // the window is minimized
    PaneRect area = {0, 0, static_cast<int>(client.right), static_cast<int>(client.bottom)};
    layout_.set_metrics(renderer_.scaled(13) + 10 * renderer_.cell_width(),
                        renderer_.title_height() + 2 * renderer_.cell_height(), renderer_.scaled(4));
    layout_.arrange(area);
    session_dirty_ = true;
    for (auto& [pane_id, pane] : panes_) {
        if (zoomed_id_ && pane_id != zoomed_id_) continue;  // hidden panes keep their size
        pane->rect = zoomed_id_ ? area : layout_.rect_of(pane_id);
        int rows, columns;
        grid_size(pane->rect, rows, columns);
        if (rows != pane->screen->rows() || columns != pane->screen->columns()) {
            pane->screen->resize(rows, columns);
            pane->session->resize(rows, columns);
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
    WINDOWPLACEMENT placement = {};
    placement.length = sizeof(placement);
    if (GetWindowPlacement(window_, &placement)) {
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
        session.panes.push_back({pane_id, to_utf8(directory_of(*pane)),
                                 pane->recalling ? pane->recalled_history : pane->screen->history_text(), {}});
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
    for_input_targets([&](Pane& pane) {
        if (pane.finished) return;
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
    bool on_text = renderer_.grid_rect(pane->rect).contains(x_pos, y_pos);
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
    if (!pane || !renderer_.grid_rect(pane->rect).contains(x_pos, y_pos)) return;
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
            case 'W': close_pane(active_id_); return true;
            case 'X': toggle_zoom(); return true;
            case 'C': copy(); return true;
            case 'V': paste(); return true;
            case VK_HOME: pane->screen->scroll_to(pane->screen->scrollback_size()); repaint(*pane); return true;
            case VK_END: pane->screen->scroll_to(0); repaint(*pane); return true;
            default: return false;
        }
    }
    if (alt && !control && !shift) {
        if (is_arrow) {
            int target = layout_.neighbour(active_id_, direction);
            if (target && zoomed_id_) toggle_zoom();
            if (target) set_active(target);
            return true;
        }
        if (key == 'A') { set_broadcast(true); return true; }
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
    PaneRect grid = renderer_.grid_rect(pane.rect);
    int column = std::clamp((x_pos - grid.left) / renderer_.cell_width(), 0, pane.screen->columns() - 1);
    int row = std::clamp((y_pos - grid.top) / renderer_.cell_height(), 0, pane.screen->rows() - 1);
    return {pane.screen->view_top() + row, column};
}

bool App::forward_mouse(Pane& pane, int x_pos, int y_pos, int button, bool is_pressed) {
    if (pane.screen->mouse_mode() == VTERM_PROP_MOUSE_NONE || pressed(VK_SHIFT) || pane.finished) return false;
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
    if (renderer_.scrollbar_rect(pane->rect).contains(x_pos, y_pos)) {
        PaneRect thumb = renderer_.scrollbar_thumb(pane->rect, *pane->screen);
        drag_ = Drag::kScrollbar;
        drag_offset_ = y_pos >= thumb.top && y_pos < thumb.bottom ? y_pos - thumb.top : thumb.height() / 2;
        SetCapture(window_);
        drag_scrollbar(y_pos);
        return;
    }
    if (!renderer_.grid_rect(pane->rect).contains(x_pos, y_pos)) return;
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
    PaneRect track = renderer_.scrollbar_rect(pane->rect);
    int travel = track.height() - renderer_.scrollbar_thumb(pane->rect, *pane->screen).height();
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
        if (pane->screen->alternate_screen() && !pane->finished) {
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
    AppendMenuW(menu, MF_STRING | (zoomed_id_ ? MF_CHECKED : 0), kMenuZoom, (text_of(Text::kMenuZoom) + L"\tCtrl+Shift+X").c_str());
    AppendMenuW(menu, MF_STRING | (broadcast_ ? MF_CHECKED : 0), kMenuBroadcast,
                (text_of(Text::kMenuBroadcast) + (broadcast_ ? L"\tAlt+O" : L"\tAlt+A")).c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuClose, (text_of(Text::kMenuClose) + L"\tCtrl+Shift+W").c_str());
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
    POINT point = {x_pos, y_pos};
    ClientToScreen(window_, &point);
    UINT chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (!active()) return;
    if (chosen == kMenuLanguageAuto) choose_language("");
    if (chosen >= kMenuLanguageFirst && chosen - kMenuLanguageFirst < languages.size())
        choose_language(languages[chosen - kMenuLanguageFirst].code);
    switch (chosen) {
        case kMenuCopy: copy(); break;
        case kMenuPaste: paste(); break;
        case kMenuSplitTopBottom: split(SplitKind::kTopBottom); break;
        case kMenuSplitLeftRight: split(SplitKind::kLeftRight); break;
        case kMenuZoom: toggle_zoom(); break;
        case kMenuBroadcast: set_broadcast(!broadcast_); break;
        case kMenuClose: close_pane(active_id_); break;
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
    Pane* pane = find(pane_id);
    if (!pane) return;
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
    if (!pane) return;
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
            std::wstring title = pane->screen->title().empty() ? pane->fallback_title : to_wide(pane->screen->title());
            renderer_.draw_pane(buffer_context_, {pane->screen.get(), pane->rect, title,
                                                  focused_ && pane_id == active_id_, focused_ && broadcast_});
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
    std::wstring title = pane->screen->title().empty() ? pane->fallback_title : to_wide(pane->screen->title());
    title += std::wstring(L" - ") + kAppName;
    if (zoomed_id_) title += L" [" + text_of(Text::kTitleZoomed, {std::to_string(panes_.size())}) + L"]";
    if (broadcast_) title += L" [" + text_of(Text::kTitleBroadcast) + L"]";
    SetWindowTextW(window_, title.c_str());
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
        case WM_LBUTTONUP: mouse_up(x_pos, y_pos); return 0;
        case WM_MBUTTONDOWN: middle_click(x_pos, y_pos); return 0;
        case WM_MBUTTONDBLCLK: middle_click(x_pos, y_pos); return 0;
        case WM_MOUSEMOVE: mouse_move(x_pos, y_pos); return 0;
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(low) != window_) {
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
                PaneRect grid = renderer_.grid_rect(pane->rect);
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
                else if (pane && renderer_.grid_rect(pane->rect).contains(point.x, point.y)) shape = IDC_IBEAM;
                SetCursor(LoadCursorW(nullptr, shape));
                return TRUE;
            }
            break;
        case WM_DPICHANGED: {
            renderer_.set_scale(HIWORD(wide), font_points_);
            const RECT* suggested = reinterpret_cast<const RECT*>(low);
            SetWindowPos(window_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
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
            if (wide) save_session();
            return 0;
        case WM_DESTROY:
            release_session();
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
