// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "serial_session.h"

#include <setupapi.h>
#include <shlobj.h>

#include <algorithm>
#include <mutex>
#include <thread>

#include "conpty_session.h"
#include "renderer.h"

namespace {
constexpr DWORD kRetryMs = 1000;
constexpr DWORD kCheckMs = 1000;  // how often a silent port is checked
constexpr ULONGLONG kOldDataMs = 500;  // what comes within this time after opening was sent before it
constexpr ULONGLONG kSilenceMs = 30000;  // no data for this long after opening: write the port state to the log
constexpr DWORD kWriteTimeoutMs = 3000;
constexpr ULONGLONG kQuietMs = 3000;  // at first the port may still be held by the driver or by our old session
constexpr size_t kEventLimit = 4 * 1024 * 1024;
constexpr size_t kReadPortion = 1024;  // small, so that a continuous stream is shown without delay
constexpr size_t kWritePortion = 256;

std::wstring device_name(const std::string& port) { return std::wstring(port.begin(), port.end()); }

// The name exists in Windows only while the device is present.
bool device_present(const std::string& port) {
    wchar_t target[1024];
    return QueryDosDeviceW(device_name(port).c_str(), target, 1024) != 0;
}

bool configure(HANDLE port, const SerialConfig& config) {
    DCB settings = {};
    settings.DCBlength = sizeof(settings);
    if (!GetCommState(port, &settings)) return false;
    bool hardware = config.flow == SerialFlow::kHardware, software = config.flow == SerialFlow::kSoftware;
    settings.BaudRate = static_cast<DWORD>(config.baud);
    settings.ByteSize = static_cast<BYTE>(config.data_bits);
    settings.Parity = config.parity == 'E' ? EVENPARITY : config.parity == 'O' ? ODDPARITY : NOPARITY;
    settings.StopBits = config.stop_bits == 2 ? TWOSTOPBITS : ONESTOPBIT;
    settings.fBinary = TRUE;
    settings.fParity = config.parity != 'N';
    settings.fOutxCtsFlow = hardware;
    settings.fRtsControl = hardware ? RTS_CONTROL_HANDSHAKE : config.rts ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
    settings.fOutxDsrFlow = FALSE;
    settings.fDsrSensitivity = FALSE;
    settings.fDtrControl = config.dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
    settings.fOutX = settings.fInX = software;
    settings.XonChar = 0x11;
    settings.XoffChar = 0x13;
    settings.fErrorChar = settings.fNull = FALSE;
    settings.fAbortOnError = FALSE;
    if (!SetCommState(port, &settings)) return false;
    // A read waits for the first byte and returns when the bytes stop coming.
    COMMTIMEOUTS timeouts = {};
    timeouts.ReadIntervalTimeout = 1;
    timeouts.WriteTotalTimeoutMultiplier = 12000 / static_cast<DWORD>(config.baud) + 1;
    timeouts.WriteTotalTimeoutConstant = kWriteTimeoutMs;
    return SetCommTimeouts(port, &timeouts);
}
}  // namespace

struct SerialSession::Shared {
    SerialConfig config;
    HWND window = nullptr;
    int pane_id = 0;
    HANDLE stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    std::mutex mutex;
    std::vector<SerialEvent> events;
    size_t event_bytes = 0;
    std::string input;
    bool connected = false, reconnect_requested = false;
    bool notified = false;  // the window has been notified and has not handled it yet

    // Used only by the thread.
    SerialState reported = SerialState::kConnecting;
    ULONGLONG quiet_since = 0;
    bool waiting_for_data = true;  // nothing has come yet and the log has no note about it
    bool opened_by_user = true;  // not by itself after a loss: then the first lines of the board are needed

    ~Shared() {
        CloseHandle(stop_event);
        CloseHandle(wake_event);
    }

    bool stopping() const { return WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0; }

    void add_event(SerialEvent event) {
        GetLocalTime(&event.time);
        std::lock_guard<std::mutex> lock(mutex);
        if (event.kind == SerialEvent::Kind::kState) connected = event.state == SerialState::kConnected;
        event_bytes += event.bytes.size();
        events.push_back(std::move(event));
        if (!notified) {
            notified = true;
            PostMessageW(window, kMessageOutput, static_cast<WPARAM>(pane_id), 0);
        }
    }

    void report(SerialState state, DWORD error = 0) {
        if (state == reported) return;
        reported = state;
        add_event({SerialEvent::Kind::kState, state, error, {}, {}});
    }

    bool take_reconnect_request() {
        std::lock_guard<std::mutex> lock(mutex);
        bool requested = reconnect_requested;
        reconnect_requested = false;
        return requested;
    }

    // Do not read faster than the window can show. Returns false when stopping.
    bool wait_for_space() {
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (event_bytes < kEventLimit) return true;
            }
            if (WaitForSingleObject(stop_event, 10) == WAIT_OBJECT_0) return false;
        }
    }

    void run() {
        quiet_since = GetTickCount64();
        while (!stopping()) {
            HANDLE port = CreateFileW((L"\\\\.\\" + device_name(config.port)).c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            DWORD error = port == INVALID_HANDLE_VALUE ? GetLastError() : 0;
            if (!error && !configure(port, config)) {
                error = GetLastError();
                if (!error) error = ERROR_GEN_FAILURE;
                CloseHandle(port);
            }
            if (!error) {
                if (take_reconnect_request()) opened_by_user = true;
                bool drop_old_data = config.clear_buffer && opened_by_user;
                if (drop_old_data) PurgeComm(port, PURGE_RXCLEAR | PURGE_RXABORT);
                opened_by_user = false;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    input.clear();
                }
                report(SerialState::kConnected);
                serve(port, drop_old_data);
                CloseHandle(port);
                if (stopping()) return;
                quiet_since = GetTickCount64();
                if (take_reconnect_request()) {
                    opened_by_user = true;
                    report(SerialState::kReconnecting);
                    continue;
                }
                report(SerialState::kAbsent);
            } else if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
                report(SerialState::kAbsent);
            } else if (GetTickCount64() - quiet_since >= kQuietMs) {
                bool busy = error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION;
                report(busy ? SerialState::kBusy : SerialState::kFailed, error);
            }
            HANDLE handles[] = {stop_event, wake_event};
            WaitForMultipleObjects(2, handles, FALSE, kRetryMs);
        }
    }

    // Returns when the port is lost, on a reconnection request or when stopping.
    void serve(HANDLE port, bool drop_old_data) {
        bool was_present = device_present(config.port);
        std::string received(kReadPortion, '\0'), sending;
        OVERLAPPED reading = {}, writing = {};
        reading.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        writing.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool read_pending = false, write_pending = false;
        ULONGLONG opened = GetTickCount64();
        DWORD all_errors = 0;
        for (;;) {
            if (!read_pending) {
                if (!wait_for_space()) break;
                ResetEvent(reading.hEvent);
                if (!ReadFile(port, received.data(), static_cast<DWORD>(received.size()), nullptr, &reading) &&
                    GetLastError() != ERROR_IO_PENDING) break;
                read_pending = true;
            }
            if (!write_pending) {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (reconnect_requested) break;
                    sending = input.substr(0, kWritePortion);
                    input.erase(0, sending.size());
                }
                if (!sending.empty()) {
                    ResetEvent(writing.hEvent);
                    if (!WriteFile(port, sending.data(), static_cast<DWORD>(sending.size()), nullptr, &writing) &&
                        GetLastError() != ERROR_IO_PENDING) break;
                    write_pending = true;
                }
            }
            HANDLE handles[] = {stop_event, wake_event, reading.hEvent, writing.hEvent};
            DWORD signaled = WaitForMultipleObjects(write_pending ? 4 : 3, handles, FALSE, kCheckMs);
            if (signaled == WAIT_OBJECT_0 || signaled == WAIT_FAILED) break;
            if (signaled == WAIT_OBJECT_0 + 1) {
                std::lock_guard<std::mutex> lock(mutex);
                if (reconnect_requested) break;
                continue;
            }
            DWORD amount = 0;
            if (write_pending && WaitForSingleObject(writing.hEvent, 0) == WAIT_OBJECT_0) {
                write_pending = false;
                if (!GetOverlappedResult(port, &writing, &amount, FALSE)) break;
                if (amount < sending.size()) {  // flow control does not let the data out
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        input.clear();
                    }
                    add_event({SerialEvent::Kind::kNotSent, reported, 0, {}, {}});
                }
            }
            if (WaitForSingleObject(reading.hEvent, 0) == WAIT_OBJECT_0) {
                read_pending = false;
                if (!GetOverlappedResult(port, &reading, &amount, FALSE)) break;
                if (amount && drop_old_data && GetTickCount64() - opened < kOldDataMs) continue;
                if (amount) {
                    waiting_for_data = false;
                    add_event({SerialEvent::Kind::kBytes, reported, 0, received.substr(0, amount), {}});
                    continue;
                }
                // If a driver returns "no data" at once and forever, do not load the processor.
                if (WaitForSingleObject(stop_event, 10) == WAIT_OBJECT_0) break;
            }
            // Silence. Some drivers do not report an unplugged device by read errors.
            DWORD errors = 0;
            COMSTAT status;
            if (!ClearCommError(port, &errors, &status)) break;
            all_errors |= errors;
            if (config.log_silence && waiting_for_data && GetTickCount64() - opened >= kSilenceMs) {
                waiting_for_data = false;
                DWORD lines = 0;
                GetCommModemStatus(port, &lines);
                add_event({SerialEvent::Kind::kSilence, reported, 0,
                           std::to_string(kSilenceMs / 1000) + " s, bytes in the driver: " + std::to_string(status.cbInQue) +
                               ", errors: " + std::to_string(all_errors) + ", modem lines: " + std::to_string(lines), {}});
            }
            if (was_present && !device_present(config.port)) break;
        }
        // The buffers must stay alive until the driver has finished with them.
        CancelIo(port);
        DWORD amount = 0;
        if (read_pending) GetOverlappedResult(port, &reading, &amount, TRUE);
        if (write_pending) GetOverlappedResult(port, &writing, &amount, TRUE);
        CloseHandle(reading.hEvent);
        CloseHandle(writing.hEvent);
    }
};

SerialSession::SerialSession(const SerialConfig& config, HWND window, int pane_id)
    : shared_(std::make_shared<Shared>()) {
    shared_->config = config;
    shared_->window = window;
    shared_->pane_id = pane_id;
    std::thread([shared = shared_] { shared->run(); }).detach();
}

SerialSession::~SerialSession() { SetEvent(shared_->stop_event); }

void SerialSession::write(const std::string& bytes) {
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        if (!shared_->connected) return;
        shared_->input += bytes;
    }
    SetEvent(shared_->wake_event);
}

void SerialSession::reconnect() {
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->reconnect_requested = true;
    }
    SetEvent(shared_->wake_event);
}

std::vector<SerialEvent> SerialSession::take_events() {
    std::vector<SerialEvent> events;
    std::lock_guard<std::mutex> lock(shared_->mutex);
    events.swap(shared_->events);
    shared_->event_bytes = 0;
    shared_->notified = false;
    return events;
}

// ---------------------------------------------------------------- List of ports

namespace {
// GUID_DEVCLASS_PORTS; defined here so that no extra library is needed.
const GUID kPortsClass = {0x4d36e978, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};

int port_number(const std::string& name) { return std::stoi(name.substr(3)); }

void add_port(std::vector<SerialPort>& ports, const std::wstring& name, const std::wstring& description) {
    SerialPort port = {to_utf8(name), description};
    if (!is_port_name(port.name)) return;
    // "USB-SERIAL CH340 (COM4)" -> "USB-SERIAL CH340"
    size_t suffix = port.description.rfind(L" (COM");
    if (suffix != std::wstring::npos) port.description.erase(suffix);
    for (const SerialPort& known : ports)
        if (known.name == port.name) return;
    ports.push_back(std::move(port));
}
}  // namespace

std::vector<SerialPort> available_serial_ports() {
    std::vector<SerialPort> ports;
    HDEVINFO devices = SetupDiGetClassDevsW(&kPortsClass, nullptr, nullptr, DIGCF_PRESENT);
    if (devices != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA device = {};
        device.cbSize = sizeof(device);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(devices, i, &device); i++) {
            wchar_t name[32] = {}, description[256] = {};
            HKEY key = SetupDiOpenDevRegKey(devices, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
            if (key == INVALID_HANDLE_VALUE) continue;
            DWORD size = sizeof(name) - sizeof(wchar_t);
            LONG result = RegQueryValueExW(key, L"PortName", nullptr, nullptr, reinterpret_cast<BYTE*>(name), &size);
            RegCloseKey(key);
            if (result != ERROR_SUCCESS) continue;
            SetupDiGetDeviceRegistryPropertyW(devices, &device, SPDRP_FRIENDLYNAME, nullptr,
                                              reinterpret_cast<BYTE*>(description),
                                              sizeof(description) - sizeof(wchar_t), nullptr);
            add_port(ports, name, description);
        }
        SetupDiDestroyDeviceInfoList(devices);
    }
    // Virtual ports of some programs are only listed here.
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        for (DWORD i = 0;; i++) {
            wchar_t value[256], name[32] = {};
            DWORD value_length = 256, size = sizeof(name) - sizeof(wchar_t);
            LONG result = RegEnumValueW(key, i, value, &value_length, nullptr, nullptr, reinterpret_cast<BYTE*>(name), &size);
            if (result == ERROR_MORE_DATA) continue;
            if (result != ERROR_SUCCESS) break;
            add_port(ports, name, L"");
        }
        RegCloseKey(key);
    }
    std::sort(ports.begin(), ports.end(), [](const SerialPort& first, const SerialPort& second) {
        return port_number(first.name) < port_number(second.name);
    });
    return ports;
}

// ---------------------------------------------------------------- Log

std::wstring default_log_folder() {
    wchar_t documents[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, documents))) return {};
    return std::wstring(documents) + L"\\WinTerminator";
}

std::wstring log_folder_of(const SerialConfig& config) {
    return config.log_folder.empty() ? default_log_folder() : to_wide(config.log_folder);
}

bool SerialLog::append(const SerialConfig& config, const std::string& text) {
    if (text.empty() || failed_) return true;
    if (file_ == INVALID_HANDLE_VALUE) {
        SYSTEMTIME now;
        GetLocalTime(&now);
        wchar_t name[64];
        wsprintfW(name, L"%s_%04d-%02d-%02d_%02d-%02d-%02d", device_name(config.port).c_str(), now.wYear, now.wMonth, now.wDay,
                  now.wHour, now.wMinute, now.wSecond);
        std::wstring folder = log_folder_of(config);
        if (!folder.empty()) {
            CreateDirectoryW(folder.c_str(), nullptr);
            // Two openings in one second get different files.
            for (int number = 1; number < 100 && file_ == INVALID_HANDLE_VALUE; number++) {
                std::wstring path = folder + L"\\" + name + (number > 1 ? L"_" + std::to_wstring(number) : L"") + L".log";
                file_ = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                    CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file_ == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) break;
            }
        }
    }
    DWORD written = 0;
    if (file_ != INVALID_HANDLE_VALUE &&
        WriteFile(file_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size())
        return true;
    failed_ = true;
    return false;
}

void SerialLog::close() {
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
    failed_ = false;
}
