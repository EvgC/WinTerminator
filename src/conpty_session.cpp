// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
#include "conpty_session.h"

#include "language.h"
#include "process_directory.h"
#include "renderer.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace {
// ConPTY functions are loaded dynamically to show a clear message on old Windows.
using CreatePseudoConsoleFn = HRESULT(WINAPI*)(COORD, HANDLE, HANDLE, DWORD, void**);
using ResizePseudoConsoleFn = HRESULT(WINAPI*)(void*, COORD);
using ClosePseudoConsoleFn = void(WINAPI*)(void*);

constexpr DWORD_PTR kAttributePseudoConsole = 0x00020016;
constexpr size_t kOutputLimit = 1 << 20;  // when full, the reader waits for the window

struct ConPtyApi {
    CreatePseudoConsoleFn create = nullptr;
    ResizePseudoConsoleFn resize = nullptr;
    ClosePseudoConsoleFn close = nullptr;
};

const ConPtyApi& api() {
    static const ConPtyApi instance = [] {
        ConPtyApi loaded;
        HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        loaded.create = reinterpret_cast<CreatePseudoConsoleFn>(
            reinterpret_cast<void*>(GetProcAddress(kernel, "CreatePseudoConsole")));
        loaded.resize = reinterpret_cast<ResizePseudoConsoleFn>(
            reinterpret_cast<void*>(GetProcAddress(kernel, "ResizePseudoConsole")));
        loaded.close = reinterpret_cast<ClosePseudoConsoleFn>(
            reinterpret_cast<void*>(GetProcAddress(kernel, "ClosePseudoConsole")));
        return loaded;
    }();
    return instance;
}

std::atomic<int> pending_cleanups{0};

void close_handle(HANDLE& handle) {
    if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    handle = nullptr;
}

std::wstring error_text(const std::string& action, DWORD code) {
    wchar_t* buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::string details = buffer ? to_utf8(buffer) : std::string();
    LocalFree(buffer);
    return to_wide(translate(Text::kErrorDetails, {action, std::to_string(code), details}));
}
}  // namespace

struct ConPtySession::Shared {
    std::mutex mutex;
    std::condition_variable output_space, input_ready;
    std::string output, input;
    bool notified = false;  // the window has been notified and has not handled it yet
    bool closing = false;

    HWND window = nullptr;
    int pane_id = 0;
    void* console = nullptr;
    HANDLE input_write = nullptr, output_read = nullptr, process = nullptr, stop_event = nullptr;
    std::thread reader, writer, waiter;

    void read_loop() {
        std::vector<char> chunk(65536);
        DWORD received = 0;
        while (ReadFile(output_read, chunk.data(), static_cast<DWORD>(chunk.size()), &received, nullptr) && received) {
            std::unique_lock<std::mutex> lock(mutex);
            output_space.wait(lock, [&] { return closing || output.size() < kOutputLimit; });
            // While closing, keep reading and discard: otherwise ClosePseudoConsole hangs.
            if (closing) continue;
            output.append(chunk.data(), received);
            if (!notified) {
                notified = true;
                PostMessageW(window, kMessageOutput, static_cast<WPARAM>(pane_id), 0);
            }
        }
    }

    void write_loop() {
        std::string portion;
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                input_ready.wait(lock, [&] { return closing || !input.empty(); });
                if (closing) return;
                portion.swap(input);
                input.clear();
            }
            size_t position = 0;
            while (position < portion.size()) {
                DWORD written = 0;
                DWORD amount = static_cast<DWORD>(portion.size() - position);
                if (!WriteFile(input_write, portion.data() + position, amount, &written, nullptr)) return;
                position += written;
            }
        }
    }

    void wait_loop() {
        HANDLE handles[] = {process, stop_event};
        if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) != WAIT_OBJECT_0) return;
        DWORD exit_code = 0;
        GetExitCodeProcess(process, &exit_code);
        PostMessageW(window, kMessageExit, static_cast<WPARAM>(pane_id), static_cast<LPARAM>(exit_code));
    }

    void shut_down() {
        if (console) api().close(console);
        if (reader.joinable()) reader.join();
        if (writer.joinable()) writer.join();
        if (waiter.joinable()) waiter.join();
        close_handle(input_write);
        close_handle(output_read);
        close_handle(process);
        close_handle(stop_event);
    }
};

ConPtySession::ConPtySession() : shared_(std::make_shared<Shared>()) {}

ConPtySession::~ConPtySession() {
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->closing = true;
    }
    if (shared_->stop_event) SetEvent(shared_->stop_event);
    shared_->output_space.notify_all();
    shared_->input_ready.notify_all();
    pending_cleanups++;
    std::thread([shared = shared_] {
        shared->shut_down();
        pending_cleanups--;
    }).detach();
}

void ConPtySession::wait_for_cleanup(DWORD timeout_ms) {
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    while (pending_cleanups > 0 && GetTickCount64() < deadline) Sleep(10);
}

bool ConPtySession::supported() { return api().create && api().resize && api().close; }

bool ConPtySession::start(const std::wstring& command, const std::wstring& directory, int rows, int columns, HWND window, int pane_id,
                          std::wstring& error) {
    Shared& shared = *shared_;
    shared.window = window;
    shared.pane_id = pane_id;
    HANDLE input_read = nullptr, output_write = nullptr;
    if (!CreatePipe(&input_read, &shared.input_write, nullptr, 0) ||
        !CreatePipe(&shared.output_read, &output_write, nullptr, 0)) {
        error = error_text(translate(Text::kErrorPipe), GetLastError());
        close_handle(input_read);
        close_handle(output_write);
        return false;
    }
    COORD size = {static_cast<SHORT>(columns), static_cast<SHORT>(rows)};
    HRESULT result = api().create(size, input_read, output_write, 0, &shared.console);
    close_handle(input_read);
    close_handle(output_write);
    if (FAILED(result)) {
        shared.console = nullptr;
        error = error_text(translate(Text::kErrorPseudoConsole), static_cast<DWORD>(result));
        return false;
    }

    SIZE_T attribute_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<char> attribute_storage(attribute_size);
    STARTUPINFOEXW startup = {};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_storage.data());
    PROCESS_INFORMATION process = {};
    std::vector<wchar_t> command_line(command.begin(), command.end());
    command_line.push_back(L'\0');
    bool attributes_ready = InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &attribute_size);
    bool started = attributes_ready &&
        UpdateProcThreadAttribute(startup.lpAttributeList, 0, kAttributePseudoConsole, shared.console,
                                  sizeof(shared.console), nullptr, nullptr) &&
        CreateProcessW(nullptr, command_line.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT,
                       nullptr, directory.empty() ? nullptr : directory.c_str(), &startup.StartupInfo, &process);
    DWORD start_error = GetLastError();
    if (attributes_ready) DeleteProcThreadAttributeList(startup.lpAttributeList);

    shared.reader = std::thread([shared_ptr = shared_] { shared_ptr->read_loop(); });
    if (!started) {
        error = error_text(translate(Text::kErrorStart, {to_utf8(command)}), start_error);
        return false;
    }
    CloseHandle(process.hThread);
    shared.process = process.hProcess;
    shared.stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    shared.writer = std::thread([shared_ptr = shared_] { shared_ptr->write_loop(); });
    shared.waiter = std::thread([shared_ptr = shared_] { shared_ptr->wait_loop(); });
    return true;
}

void ConPtySession::write(const char* bytes, size_t length) {
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->input.append(bytes, length);
    }
    shared_->input_ready.notify_one();
}

void ConPtySession::resize(int rows, int columns) {
    if (!shared_->console) return;
    COORD size = {static_cast<SHORT>(columns), static_cast<SHORT>(rows)};
    api().resize(shared_->console, size);
}

std::wstring ConPtySession::current_directory() const { return process_directory(shared_->process); }

std::string ConPtySession::take_output() {
    std::string taken;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        taken.swap(shared_->output);
        shared_->notified = false;
    }
    shared_->output_space.notify_one();
    return taken;
}
