# WinTerminator 1.5.8

[Русский](README.ru.md)

A terminal for Windows that splits one window into panes, inspired by Linux Terminator. Written in C++17 with ConPTY, libvterm and GDI: one small exe, no Electron.

Requires 64-bit Windows 10 version 1809 or newer. Tested on Windows 10 22H2.

![WinTerminator with three panes](docs/screenshot.png)

## Download

Get the zip from [Releases](https://github.com/EvgC/WinTerminator/releases), unpack it and run `WinTerminator.exe`. There is nothing to install. The exe is not signed, so SmartScreen may show a warning.

## Usage

With cmd:

    WinTerminator

With PowerShell:

    WinTerminator powershell

Everything after the program name is the command that runs in every pane. For example, cmd with the UTF-8 code page:

    WinTerminator cmd /k chcp 65001

A new pane opens in the current directory of the pane you split. In PowerShell it is the directory where PowerShell was started, because `cd` there does not change the directory of the process.

cmd reports its directory in the pane title. To make this work, the terminal extends the `PROMPT` variable.

The window title shows the version and the platform, for example `WinTerminator 1.5.8 x64`.

## Keys

| Keys | Action |
| --- | --- |
| Ctrl+Shift+O | split top/bottom |
| Ctrl+Shift+E | split left/right |
| Ctrl+Shift+W | close the pane |
| Ctrl+Shift+X | maximize the pane / restore |
| Alt+arrows | go to the next pane in that direction |
| Ctrl+Shift+arrows | move the pane border (or drag it with the mouse) |
| Alt+A / Alt+O | type in all panes: on / off |
| Ctrl+Shift+C / Ctrl+Shift+V | copy / paste |
| Shift+PageUp / PageDown, wheel | scroll |
| Ctrl+Shift+Home / End | go to the start / end of the scrollback |
| Ctrl+plus / minus / 0 | font size |

The mouse works like in PuTTY:

- drag with the left button to select and copy, double-click to select a word;
- right click pastes;
- middle click pastes the last text selected in the terminal;
- Ctrl+right click, or right click on a pane title, opens the menu.

If a program uses the mouse itself, hold Shift to select text.

Pasted text with several lines runs at once, line by line.

## Session

The panes, their directories, text with scrollback, and the window size and position are saved on exit and every 30 seconds. The next start opens everything again. The programs start anew, and the old text is above, in the scrollback.

- One session is kept: the last one. It is restored if the command is the same. Starting with another command begins a new session and replaces the old one.
- A second window opened at the same time starts empty and does not change the session.
- To turn this off, clear "Restore session at start" in the menu. This also deletes the saved file.

**The text and the commands are stored unencrypted** in `%APPDATA%\WinTerminator\session.txt`.

## Command history in cmd

The Up key also works after a restart. All panes share one list, and a new pane knows the commands of all the others. The commands are only remembered, never run by themselves.

- A command that starts with a space is not saved, like in bash. The Up key still shows it until the pane is closed.
- A line like `# text`, with a space after `#`, is saved but does nothing.
- cmd gets the last 1000 different commands, and 10,000 are kept on disk. To change the first number (50 to 10,000), add `commands=2000` to the `[interface]` section of `%APPDATA%\WinTerminator\settings.ini`. The larger it is, the longer a new pane takes to open.

This works when `WinTerminator` is started without a command and the prompt looks like `c:\folder>`.

## Languages

English and Russian are built in. Choose the language in the menu (Ctrl+right click). By default it is the same as in Windows, or English if there is no such translation.

To add a language without rebuilding:

1. Create a `lang` folder next to `WinTerminator.exe`.
2. Copy `lang/template.txt` there and name it after the language code, for example `de.lang`.
3. Translate the text to the right of `=` and save the file as UTF-8. Keep `%1`, `%2` and `%3`: they are replaced with values.
4. Restart the program and choose the language in the menu.

Lines without a translation are shown in English. A `ru.lang` or `en.lang` file replaces the built-in language.

## Building

Windows, Visual Studio 2019 or newer with "Desktop development with C++":

    build_vs.bat

Windows, without Visual Studio (needs Python):

    pip install ziglang
    build.bat

Linux, macOS or Git Bash (needs Python):

    pip install ziglang
    ./build.sh

Tests of the core, on Linux with gcc:

    ./run_tests.sh

Only 64-bit builds are supported.

## License

Copyright (C) 2026 Evgeny Chasovnikov (EvgC). GNU GPL version 3 or later, see `LICENSE`. The program comes with no warranty.

The licenses of libvterm and of the libraries linked into the exe are in `THIRD_PARTY_LICENSES.txt`. If you distribute the exe, include both files and a link to the source code of that version.

This project is not affiliated with Linux Terminator and does not use its code.
