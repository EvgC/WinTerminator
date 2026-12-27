// Программа внутри панели: псевдоконсоль ConPTY, процесс и потоки ввода-вывода.
#pragma once
#include <windows.h>

#include <memory>
#include <string>

constexpr UINT kMessageOutput = WM_APP + 1;  // wParam = номер панели, есть новый вывод
constexpr UINT kMessageExit = WM_APP + 2;    // wParam = номер панели, lParam = код завершения

class ConPtySession {
public:
    ConPtySession();
    ~ConPtySession();  // не блокирует: процесс закрывается в фоне

    static bool supported();
    bool start(const std::wstring& command, int rows, int columns, HWND window, int pane_id,
               std::wstring& error);
    void write(const char* bytes, size_t length);
    void resize(int rows, int columns);
    std::string take_output();

    // Вызвать перед выходом из программы: дождаться фонового закрытия панелей.
    static void wait_for_cleanup(DWORD timeout_ms);

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};
