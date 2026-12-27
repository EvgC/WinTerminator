// WinTerminator: окно, панели, клавиши и мышь.
#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "conpty_session.h"
#include "layout.h"
#include "renderer.h"
#include "terminal_screen.h"

namespace {
constexpr wchar_t kAppName[] = L"WinTerminator";
constexpr size_t kScrollbackLines = 10000;
constexpr int kDefaultFontPoints = 11, kMinFontPoints = 6, kMaxFontPoints = 32;
constexpr int kWheelLines = 3;
constexpr UINT_PTR kSelectionTimer = 1;
constexpr ULONGLONG kQuickExitMs = 2000;  // быстрый выход с ошибкой: панель не закрываем
constexpr ULONGLONG kFrameMs = 16;

struct Pane {
    int id = 0;
    PaneRect rect;
    std::unique_ptr<TerminalScreen> screen;
    std::unique_ptr<ConPtySession> session;
    std::wstring fallback_title;
    ULONGLONG start_time = 0;
    bool finished = false;  // программа завершилась, панель ждёт Enter
    bool dirty = true;
};

enum MenuCommand : UINT {
    kMenuCopy = 1, kMenuPaste, kMenuSplitTopBottom, kMenuSplitLeftRight, kMenuZoom, kMenuBroadcast, kMenuClose,
};

class App {
public:
    bool create(const std::wstring& command, int show);
    int run();

private:
    enum class Drag { kNone, kDivider, kSelection, kScrollbar, kProgram };

    static LRESULT CALLBACK window_procedure(HWND window, UINT message, WPARAM wide, LPARAM low);
    LRESULT handle(UINT message, WPARAM wide, LPARAM low);

    // Панели.
    Pane* find(int pane_id);
    Pane* active() { return find(active_id_); }
    bool open_pane(int pane_id, const PaneRect& rect);
    void split(SplitKind kind);
    void close_pane(int pane_id);
    void set_active(int pane_id);
    void toggle_zoom();
    void set_broadcast(bool enabled);
    void relayout();
    void grid_size(const PaneRect& rect, int& rows, int& columns) const;
    void for_input_targets(const std::function<void(Pane&)>& action);

    // Ввод.
    bool key_down(const MSG& message);
    bool application_key(WPARAM key, bool control, bool shift, bool alt);
    void send_key(VTermKey key, VTermModifier modifiers);
    void type_character(wchar_t unit, bool alt);
    void before_input(Pane& pane);
    void copy();
    void paste();
    void change_font(int points);

    // Мышь.
    void mouse_down(int x_pos, int y_pos, bool double_click);
    void mouse_move(int x_pos, int y_pos);
    void mouse_up(int x_pos, int y_pos);
    void mouse_wheel(int x_pos, int y_pos, int delta);
    void extend_selection(int x_pos, int y_pos);
    void drag_scrollbar(int y_pos);
    void show_menu(int x_pos, int y_pos);
    TextPosition text_position(const Pane& pane, int x_pos, int y_pos) const;
    bool forward_mouse(Pane& pane, int x_pos, int y_pos, int button, bool pressed);

    // Вывод и отрисовка.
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

    HDC buffer_context_ = nullptr;
    HBITMAP buffer_bitmap_ = nullptr;
    HGDIOBJ buffer_previous_ = nullptr;
    int buffer_width_ = 0, buffer_height_ = 0;
    bool frame_dirty_ = true;
    ULONGLONG last_paint_ = 0;
};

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

// ---------------------------------------------------------------- Панели

Pane* App::find(int pane_id) {
    auto found = panes_.find(pane_id);
    return found == panes_.end() ? nullptr : found->second.get();
}

void App::grid_size(const PaneRect& rect, int& rows, int& columns) const {
    PaneRect grid = renderer_.grid_rect(rect);
    rows = std::clamp(grid.height() / renderer_.cell_height(), 1, 1000);
    columns = std::clamp(grid.width() / renderer_.cell_width(), 2, 1000);
}

bool App::open_pane(int pane_id, const PaneRect& rect) {
    auto pane = std::make_unique<Pane>();
    pane->id = pane_id;
    pane->rect = rect;
    pane->fallback_title = command_;
    pane->start_time = GetTickCount64();
    int rows, columns;
    grid_size(rect, rows, columns);
    pane->screen = std::make_unique<TerminalScreen>(rows, columns, kScrollbackLines);
    pane->session = std::make_unique<ConPtySession>();
    ConPtySession* session = pane->session.get();
    pane->screen->on_send = [session](const char* bytes, size_t length) { session->write(bytes, length); };
    pane->screen->on_bell = [] { MessageBeep(MB_OK); };
    std::wstring error;
    if (!session->start(command_, rows, columns, window_, pane_id, error)) {
        MessageBoxW(window_, error.c_str(), kAppName, MB_ICONERROR);
        return false;
    }
    panes_[pane_id] = std::move(pane);
    return true;
}

void App::split(SplitKind kind) {
    if (zoomed_id_) toggle_zoom();
    int new_id = next_id_++;
    int source_id = active_id_;
    if (!layout_.split(source_id, kind, new_id)) {
        MessageBeep(MB_ICONWARNING);  // панель слишком мала
        return;
    }
    // Новой панели сразу даём окончательный размер.
    if (!open_pane(new_id, layout_.rect_of(new_id))) {
        layout_.close(new_id);
        relayout();
        return;
    }
    relayout();
    set_active(new_id);
}

void App::close_pane(int pane_id) {
    if (!find(pane_id)) return;
    if (drag_ != Drag::kNone) {  // узлы раскладки могут исчезнуть
        drag_ = Drag::kNone;
        drag_node_ = nullptr;
        ReleaseCapture();
    }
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
    if (client.right <= 0 || client.bottom <= 0) return;  // окно свёрнуто
    PaneRect area = {0, 0, static_cast<int>(client.right), static_cast<int>(client.bottom)};
    layout_.set_metrics(renderer_.scaled(13) + 10 * renderer_.cell_width(),
                        renderer_.title_height() + 2 * renderer_.cell_height(), renderer_.scaled(4));
    layout_.arrange(area);
    for (auto& [pane_id, pane] : panes_) {
        if (zoomed_id_ && pane_id != zoomed_id_) continue;  // скрытые панели размер не меняют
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

// ---------------------------------------------------------------- Ввод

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
            size_t limit = GlobalSize(memory) / sizeof(wchar_t);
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
            GlobalUnlock(memory);
        }
    }
    CloseClipboard();
    if (text.empty()) return;
    for_input_targets([&](Pane& pane) {
        if (pane.finished) return;
        before_input(pane);
        pane.screen->paste(text);
    });
}

void App::change_font(int points) {
    font_points_ = std::clamp(points, kMinFontPoints, kMaxFontPoints);
    renderer_.set_scale(window_dpi(), font_points_);
    relayout();
}

// Клавиши самого терминала. Работают по коду клавиши, раскладка не важна.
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

// true = сообщение обработано, TranslateMessage вызывать не нужно.
bool App::key_down(const MSG& message) {
    WPARAM key = message.wParam;
    bool control = pressed(VK_CONTROL), shift = pressed(VK_SHIFT), alt = pressed(VK_MENU);
    if (application_key(key, control, shift, alt)) return true;
    if (alt && !control && (key == VK_F4 || key == VK_SPACE)) return false;
    VTermKey special = translate_key(key);
    if (special != VTERM_KEY_NONE) {
        if (alt && (key == VK_TAB || key == VK_ESCAPE)) return false;  // системные сочетания
        send_key(special, current_modifiers());
        return true;
    }
    // Ctrl+буква отправляем сами: так Ctrl+C работает и в русской раскладке.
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

// ---------------------------------------------------------------- Мышь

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
        drag_ = Drag::kNone;
        ReleaseCapture();
    } else {
        SetTimer(window_, kSelectionTimer, 50, nullptr);  // прокрутка при выходе за край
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
    AppendMenuW(menu, MF_STRING | copy_state, kMenuCopy, L"Копировать\tCtrl+Shift+C");
    AppendMenuW(menu, MF_STRING, kMenuPaste, L"Вставить\tCtrl+Shift+V");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuSplitTopBottom, L"Разделить сверху/снизу\tCtrl+Shift+O");
    AppendMenuW(menu, MF_STRING, kMenuSplitLeftRight, L"Разделить слева/справа\tCtrl+Shift+E");
    AppendMenuW(menu, MF_STRING | (zoomed_id_ ? MF_CHECKED : 0), kMenuZoom, L"Развернуть панель\tCtrl+Shift+X");
    AppendMenuW(menu, MF_STRING | (broadcast_ ? MF_CHECKED : 0), kMenuBroadcast,
                broadcast_ ? L"Ввод во все панели\tAlt+O" : L"Ввод во все панели\tAlt+A");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuClose, L"Закрыть панель\tCtrl+Shift+W");
    POINT point = {x_pos, y_pos};
    ClientToScreen(window_, &point);
    UINT chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (!active()) return;
    switch (chosen) {
        case kMenuCopy: copy(); break;
        case kMenuPaste: paste(); break;
        case kMenuSplitTopBottom: split(SplitKind::kTopBottom); break;
        case kMenuSplitLeftRight: split(SplitKind::kLeftRight); break;
        case kMenuZoom: toggle_zoom(); break;
        case kMenuBroadcast: set_broadcast(!broadcast_); break;
        case kMenuClose: close_pane(active_id_); break;
        default: break;
    }
}

// ---------------------------------------------------------------- Вывод и отрисовка

void App::receive_output(int pane_id) {
    Pane* pane = find(pane_id);
    if (!pane) return;
    std::string output = pane->session->take_output();
    if (output.empty()) return;
    std::string previous_title = pane->screen->title();
    pane->screen->feed(output.data(), output.size());
    repaint(*pane);
    if (pane_id == active_id_ && pane->screen->title() != previous_title) update_window_title();
    // Сплошной поток вывода не должен оставлять окно без перерисовки.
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
    std::string note = "\r\n\x1b[0;93m[Программа завершилась с кодом " + std::to_string(static_cast<int>(exit_code)) +
                       ". Enter - закрыть панель]\x1b[0m\r\n";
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
    if (zoomed_id_) title += L" [развёрнуто, панелей: " + std::to_wstring(panes_.size()) + L"]";
    if (broadcast_) title += L" [ВВОД ВО ВСЕ ПАНЕЛИ]";
    SetWindowTextW(window_, title.c_str());
}

UINT App::window_dpi() const {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static const auto get_dpi = reinterpret_cast<GetDpiForWindowFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    UINT dpi = get_dpi ? get_dpi(window_) : 0;
    return dpi ? dpi : 96;
}

// ---------------------------------------------------------------- Окно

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
            if (wide == L' ') break;  // Alt+пробел: системное меню
            type_character(static_cast<wchar_t>(wide), true);
            return 0;
        case WM_SYSCOMMAND:
            // Одиночный Alt или F10 не должен уводить фокус в меню окна.
            if ((wide & 0xFFF0) == SC_KEYMENU && low != ' ') return 0;
            break;
        case WM_LBUTTONDOWN: mouse_down(x_pos, y_pos, false); return 0;
        case WM_LBUTTONDBLCLK: mouse_down(x_pos, y_pos, true); return 0;
        case WM_LBUTTONUP: mouse_up(x_pos, y_pos); return 0;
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
        case WM_RBUTTONUP: {
            Pane* pane = find(zoomed_id_ ? zoomed_id_ : layout_.pane_at(x_pos, y_pos));
            if (!pane) return 0;
            set_active(pane->id);
            if (forward_mouse(*pane, x_pos, y_pos, 3, true)) forward_mouse(*pane, x_pos, y_pos, 3, false);
            else show_menu(x_pos, y_pos);
            return 0;
        }
        case WM_TIMER:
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
                std::wstring question = L"Открыто панелей: " + std::to_wstring(panes_.size()) + L". Закрыть все?";
                if (MessageBoxW(window_, question.c_str(), kAppName, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 0;
            }
            DestroyWindow(window_);
            return 0;
        case WM_DESTROY:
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
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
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
    int first_id = next_id_++;
    layout_.set_root(first_id);
    relayout();
    if (!open_pane(first_id, layout_.rect_of(first_id))) {
        DestroyWindow(window_);
        return false;
    }
    set_active(first_id);
    ShowWindow(window_, show);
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

// Всё после имени exe - команда для панелей как есть, с кавычками.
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
    if (!ConPtySession::supported()) {
        MessageBoxW(nullptr, L"Нужна Windows 10 версии 1809 или новее (ConPTY).", kAppName, MB_ICONERROR);
        return 1;
    }
    // Если нас запустили с перенаправлением, программы в панелях унаследовали бы
    // чужие стандартные дескрипторы и вывод ушёл бы мимо панели.
    for (DWORD stream : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) SetStdHandle(stream, nullptr);
    int exit_code = 1;
    {
        App app;
        if (app.create(command_from_arguments(), show)) exit_code = app.run();
    }
    ConPtySession::wait_for_cleanup(3000);
    // Не ждём зависшие программы: их псевдоконсоль закроет система.
    ExitProcess(static_cast<UINT>(exit_code));
}
