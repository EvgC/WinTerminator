// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "serial_dialog.h"

#include <shobjidl.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "language.h"
#include "renderer.h"
#include "serial_session.h"
#include "settings.h"

namespace {
constexpr int kBauds[] = {1200, 2400, 4800, 9600, 19200, 38400, 57600, 74880, 115200, 230400, 460800, 921600, 1000000, 2000000};
constexpr char kParities[] = {'N', 'E', 'O'};

enum ControlId { kPort = 100, kBaud, kDataBits, kParity, kStopBits, kFlow, kLineEnd, kShowTime, kShowSent, kWriteLog, kLogFolder, kBrowse, kClearBuffer, kLogSilence, kDtr, kRts };
constexpr int kMaxFolderLength = 200;  // leaves room for the file name

struct Dialog {
    HWND window = nullptr;
    HWND owner = nullptr;
    HFONT font = nullptr;
    int dpi = 96;
    std::vector<SerialPort> ports;
    SerialConfig config;

    std::wstring text(Text id) const { return to_wide(translate(id)); }
    int scaled(int value) const { return MulDiv(value, dpi, 96); }

    HWND add(const wchar_t* type, const std::wstring& caption, DWORD style, int id, int left, int top, int width, int height) {
        HWND control = CreateWindowExW(0, type, caption.c_str(), WS_CHILD | WS_VISIBLE | style, scaled(left), scaled(top),
                                       scaled(width), scaled(height), window,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        return control;
    }

    void add_list(int id, Text label, int row, DWORD style, const std::vector<std::wstring>& items) {
        int top = 12 + row * 30;
        add(L"STATIC", text(label), SS_LEFT, -1, 12, top + 4, 150, 20);
        HWND list = add(L"COMBOBOX", L"", style | WS_TABSTOP | WS_VSCROLL, id, 166, top, 260, 300);
        for (const std::wstring& item : items)
            SendMessageW(list, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
    }

    void select(int id, int index) { SendDlgItemMessageW(window, id, CB_SETCURSEL, static_cast<WPARAM>(index), 0); }
    int selected(int id) const { return std::max(0, static_cast<int>(SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0))); }

    void create_controls() {
        LOGFONTW description = {};
        description.lfHeight = -MulDiv(9, dpi, 72);
        description.lfCharSet = DEFAULT_CHARSET;
        description.lfQuality = CLEARTYPE_QUALITY;
        lstrcpynW(description.lfFaceName, L"Segoe UI", LF_FACESIZE);
        font = CreateFontIndirectW(&description);

        std::vector<std::wstring> names, bauds;
        for (const SerialPort& port : ports)
            names.push_back(to_wide(port.name) + (port.description.empty() ? L"" : L" - " + port.description));
        for (int baud : kBauds) bauds.push_back(std::to_wstring(baud));
        add_list(kPort, Text::kSerialPort, 0, CBS_DROPDOWNLIST, names);
        add_list(kBaud, Text::kSerialBaud, 1, CBS_DROPDOWN, bauds);
        add_list(kDataBits, Text::kSerialDataBits, 2, CBS_DROPDOWNLIST, {L"8", L"7"});
        add_list(kParity, Text::kSerialParity, 3, CBS_DROPDOWNLIST,
                 {text(Text::kSerialNone), text(Text::kSerialEven), text(Text::kSerialOdd)});
        add_list(kStopBits, Text::kSerialStopBits, 4, CBS_DROPDOWNLIST, {L"1", L"2"});
        add_list(kFlow, Text::kSerialFlow, 5, CBS_DROPDOWNLIST, {text(Text::kSerialNone), L"RTS/CTS", L"XON/XOFF"});
        add_list(kLineEnd, Text::kSerialLineEnd, 6, CBS_DROPDOWNLIST,
                 {L"CR LF (\\r\\n)", L"CR (\\r)", L"LF (\\n)", text(Text::kSerialNone)});
        add(L"STATIC", text(Text::kSerialLines), SS_LEFT, -1, 12, 224, 150, 20);
        add(L"BUTTON", L"DTR", BS_AUTOCHECKBOX | WS_TABSTOP, kDtr, 166, 222, 70, 22);
        add(L"BUTTON", L"RTS", BS_AUTOCHECKBOX | WS_TABSTOP, kRts, 246, 222, 70, 22);
        add(L"BUTTON", text(Text::kSerialShowTime), BS_AUTOCHECKBOX | WS_TABSTOP, kShowTime, 12, 250, 414, 22);
        add(L"BUTTON", text(Text::kSerialShowSent), BS_AUTOCHECKBOX | WS_TABSTOP, kShowSent, 12, 274, 414, 22);
        add(L"BUTTON", text(Text::kSerialClearBuffer), BS_AUTOCHECKBOX | WS_TABSTOP, kClearBuffer, 12, 298, 414, 22);
        add(L"BUTTON", text(Text::kSerialWriteLog), BS_AUTOCHECKBOX | WS_TABSTOP, kWriteLog, 12, 322, 414, 22);
        add(L"BUTTON", text(Text::kSerialLogSilence), BS_AUTOCHECKBOX | WS_TABSTOP, kLogSilence, 30, 346, 396, 22);
        add(L"STATIC", text(Text::kSerialLogFolder), SS_LEFT, -1, 12, 378, 150, 20);
        HWND folder = add(L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, kLogFolder, 166, 375, 174, 23);
        SendMessageW(folder, EM_LIMITTEXT, kMaxFolderLength, 0);
        add(L"BUTTON", text(Text::kSerialBrowse), BS_PUSHBUTTON | WS_TABSTOP, kBrowse, 346, 374, 80, 25);
        add(L"BUTTON", text(Text::kSerialOpen), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 216, 416, 100, 28);
        add(L"BUTTON", text(Text::kSerialCancel), BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 326, 416, 100, 28);
    }

    void show_config() {
        for (size_t i = 0; i < ports.size(); i++)
            if (ports[i].name == config.port) select(kPort, static_cast<int>(i));
        SetDlgItemInt(window, kBaud, static_cast<UINT>(config.baud), FALSE);
        select(kDataBits, config.data_bits == 7 ? 1 : 0);
        select(kParity, static_cast<int>(std::find(std::begin(kParities), std::end(kParities), config.parity) - kParities));
        select(kStopBits, config.stop_bits == 2 ? 1 : 0);
        select(kFlow, static_cast<int>(config.flow));
        select(kLineEnd, static_cast<int>(config.line_end));
        CheckDlgButton(window, kShowTime, config.show_time ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, kShowSent, config.show_sent ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, kClearBuffer, config.clear_buffer ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, kDtr, config.dtr ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, kRts, config.rts ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, kLogSilence, config.log_silence ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, kWriteLog, config.write_log ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(window, kLogFolder, log_folder_of(config).c_str());
    }

    std::wstring folder_text() const {
        wchar_t value[kMaxFolderLength + 1] = {};
        GetDlgItemTextW(window, kLogFolder, value, kMaxFolderLength + 1);
        std::wstring folder = value;
        size_t from = folder.find_first_not_of(L" \""), to = folder.find_last_not_of(L" \"");
        folder = from == std::wstring::npos ? L"" : folder.substr(from, to - from + 1);
        while (folder.size() > 3 && folder.back() == L'\\') folder.pop_back();
        return folder;
    }

    // The standard Windows folder picker.
    void browse() {
        bool initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        IFileOpenDialog* picker = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IFileOpenDialog),
                                       reinterpret_cast<void**>(&picker)))) {
            DWORD options = 0;
            picker->GetOptions(&options);
            picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(folder_text().c_str(), nullptr, __uuidof(IShellItem),
                                                      reinterpret_cast<void**>(&item)))) {
                picker->SetFolder(item);
                item->Release();
            }
            item = nullptr;
            if (SUCCEEDED(picker->Show(window)) && SUCCEEDED(picker->GetResult(&item))) {
                wchar_t* path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    SetDlgItemTextW(window, kLogFolder, path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
            picker->Release();
        }
        if (initialized) CoUninitialize();
    }

    bool read_config() {
        BOOL valid = FALSE;
        UINT baud = GetDlgItemInt(window, kBaud, &valid, FALSE);
        if (!valid || baud < 50 || baud > 20000000) {
            MessageBeep(MB_ICONWARNING);
            SetFocus(GetDlgItem(window, kBaud));
            return false;
        }
        // An empty field or the default folder is saved as "default".
        std::wstring folder = folder_text();
        if (folder == default_log_folder()) folder.clear();
        if (!folder.empty() && !is_full_path(to_utf8(folder))) {
            MessageBeep(MB_ICONWARNING);
            SetFocus(GetDlgItem(window, kLogFolder));
            return false;
        }
        config.log_folder = to_utf8(folder);
        config.baud = static_cast<int>(baud);
        config.data_bits = selected(kDataBits) ? 7 : 8;
        config.parity = kParities[std::min(selected(kParity), 2)];
        config.stop_bits = selected(kStopBits) ? 2 : 1;
        config.flow = static_cast<SerialFlow>(selected(kFlow));
        config.line_end = static_cast<SerialLineEnd>(selected(kLineEnd));
        config.show_time = IsDlgButtonChecked(window, kShowTime) == BST_CHECKED;
        config.show_sent = IsDlgButtonChecked(window, kShowSent) == BST_CHECKED;
        config.clear_buffer = IsDlgButtonChecked(window, kClearBuffer) == BST_CHECKED;
        config.dtr = IsDlgButtonChecked(window, kDtr) == BST_CHECKED;
        config.rts = IsDlgButtonChecked(window, kRts) == BST_CHECKED;
        config.log_silence = IsDlgButtonChecked(window, kLogSilence) == BST_CHECKED;
        config.write_log = IsDlgButtonChecked(window, kWriteLog) == BST_CHECKED;
        return true;
    }

    void place() {
        RECT frame = {0, 0, scaled(438), scaled(456)}, parent;
        AdjustWindowRectEx(&frame, static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE)), FALSE,
                           static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)));
        GetWindowRect(owner, &parent);
        int width = frame.right - frame.left, height = frame.bottom - frame.top;
        SetWindowPos(window, nullptr, (parent.left + parent.right - width) / 2, (parent.top + parent.bottom - height) / 2,
                     width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    static INT_PTR CALLBACK procedure(HWND window, UINT message, WPARAM wide, LPARAM low) {
        if (message == WM_INITDIALOG) {
            auto* created = reinterpret_cast<Dialog*>(low);
            SetWindowLongPtrW(window, GWLP_USERDATA, low);
            created->window = window;
            SetWindowTextW(window, created->text(Text::kSerialTitle).c_str());
            created->create_controls();
            created->show_config();
            created->place();
            SetFocus(GetDlgItem(window, IDOK));
            return FALSE;  // the focus is already set
        }
        auto* dialog = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!dialog || message != WM_COMMAND) return FALSE;
        if (LOWORD(wide) == kPort && HIWORD(wide) == CBN_SELCHANGE) {
            // Every port has its own settings.
            dialog->config = load_serial_config(dialog->ports[static_cast<size_t>(dialog->selected(kPort))].name);
            dialog->show_config();
        }
        if (LOWORD(wide) == kBrowse) dialog->browse();
        if (LOWORD(wide) == IDOK && dialog->read_config()) EndDialog(window, IDOK);
        if (LOWORD(wide) == IDCANCEL) EndDialog(window, IDCANCEL);
        return TRUE;
    }
};
}  // namespace

bool edit_serial_config(HWND owner, SerialConfig& config) {
    Dialog dialog;
    dialog.owner = owner;
    HDC context = GetDC(owner);
    dialog.dpi = GetDeviceCaps(context, LOGPIXELSY);
    ReleaseDC(owner, context);
    dialog.ports = available_serial_ports();
    dialog.config = config;
    bool listed = std::any_of(dialog.ports.begin(), dialog.ports.end(),
                              [&](const SerialPort& port) { return port.name == config.port; });
    if (!listed && !config.port.empty()) dialog.ports.push_back({config.port, L""});  // now unplugged
    if (dialog.ports.empty()) {
        MessageBoxW(owner, dialog.text(Text::kSerialNoPorts).c_str(), L"WinTerminator", MB_ICONINFORMATION);
        return false;
    }
    if (config.port.empty()) dialog.config = load_serial_config(dialog.ports.front().name);

    // An empty template: controls are created in WM_INITDIALOG. It is followed by an empty menu, class and title.
    struct {
        DLGTEMPLATE header;
        WORD menu, window_class, title;
    } layout = {};
    layout.header.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    INT_PTR result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.header, owner, Dialog::procedure,
                                             reinterpret_cast<LPARAM>(&dialog));
    if (dialog.font) DeleteObject(dialog.font);
    if (result != IDOK) return false;
    config = dialog.config;
    return true;
}
