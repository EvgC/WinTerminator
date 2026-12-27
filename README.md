# WinTerminator 1.0.0

Терминал для Windows с делением окна на панели. C++17, ConPTY, libvterm, GDI. Нужна Windows 10 1809 или новее, 64 бита.

## Запуск

С cmd:

    WinTerminator

С PowerShell:

    WinTerminator powershell

Всё после имени программы - команда, которая запускается в каждой панели. Кодовая страница UTF-8:

    WinTerminator cmd /k chcp 65001

## Клавиши

| Клавиши | Действие |
| --- | --- |
| Ctrl+Shift+O | разделить сверху/снизу |
| Ctrl+Shift+E | разделить слева/справа |
| Ctrl+Shift+W | закрыть панель |
| Ctrl+Shift+X | развернуть панель / вернуть |
| Alt+стрелки | перейти в соседнюю панель |
| Ctrl+Shift+стрелки | сдвинуть границу панели (или мышью) |
| Alt+A / Alt+O | ввод во все панели: включить / выключить |
| Ctrl+Shift+C / Ctrl+Shift+V | копировать / вставить |
| Shift+PageUp / PageDown, колесо | прокрутка |
| Ctrl+Shift+Home / End | в начало / в конец истории |
| Ctrl+плюс / минус / 0 | размер шрифта |

Мышь: протянуть - выделить, двойной щелчок - слово, правая кнопка - меню. Если программа сама использует мышь, выделение с Shift.

## Сборка

    pip install ziglang

Windows:

    build.bat

Linux, macOS, Git Bash:

    ./build.sh

Тесты ядра (без Windows):

    ./run_tests.sh
