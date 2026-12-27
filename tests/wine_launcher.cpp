// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
// Only for testing under Wine: there a program in ConPTY does not get standard
// console handles. Open them explicitly and run the given command.
#include <windows.h>

static BOOL WINAPI ignore_break(DWORD) { return TRUE; }

int main() {
    SetConsoleCtrlHandler(ignore_break, TRUE);
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, 3, &inherit, OPEN_EXISTING, 0, nullptr);
    startup.hStdOutput = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, 3, &inherit, OPEN_EXISTING, 0, nullptr);
    startup.hStdError = startup.hStdOutput;
    wchar_t* command = GetCommandLineW();
    while (*command && *command != L' ') command++;
    while (*command == L' ') command++;
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(nullptr, command, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) return 100;
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeProcess(process.hProcess, &exit_code);
    return static_cast<int>(exit_code);
}
