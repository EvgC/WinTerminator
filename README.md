# WinTerminator 1.8.1

*"I'll be back Win"*

[Русский](README.ru.md)

A terminal for Windows that splits one window into panes, inspired by Linux Terminator. Written in C++17 with ConPTY, libvterm and GDI: one small exe, no Electron.

Requires 64-bit Windows 10 version 1809 or newer. Tested on Windows 10 22H2.

![WinTerminator: two cmd panes and a COM port](docs/screenshot.png)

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

The window title shows the version and the platform, for example `WinTerminator 1.8.1 x64`.

## Keys

| Keys | Action |
| --- | --- |
| Ctrl+Shift+O | split top/bottom |
| Ctrl+Shift+E | split left/right |
| Ctrl+Shift+W | close the COM port, or the pane if there is no port |
| Ctrl+Shift+X | maximize the pane / restore |
| Ctrl+Shift+M | shrink the window to the active pane / restore |
| Alt+arrows | go to the next pane in that direction |
| Ctrl+Shift+arrows | move the pane border (or drag it with the mouse) |
| Alt+A / Alt+O | type in all panes: on (asks first) / off |
| Ctrl+Shift+S | open the last COM port in the pane |
| Ctrl+Shift+R | reconnect the COM port |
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

The same list is in the menu: "Keyboard shortcuts".

Pasted text with several lines runs at once, line by line.

## COM port

The active pane can become a serial terminal: Ctrl+right click, "COM port", then choose a port. Ctrl+Shift+S opens the last port with its settings. If that port is already open in another pane, it offers a free one. Each port takes one pane, and several ports can be open at once. cmd keeps running behind the port. Ctrl+Shift+W closes the port and brings back the pane where it was opened; press it again to close the pane itself. After a restart of the terminal, a new cmd opens there in the same directory.

- Type in the field at the bottom of the pane. The line goes to the port only when you press Enter. Up and Down show previous lines, separate for every port. Esc clears the field. If you paste several lines, the terminal asks before sending them.
- When the board is unplugged, the text stays. The terminal waits for the same port and connects again by itself: "I'll be back Win" is the reconnect feature. To reconnect by hand, use the button in the pane title or Ctrl+Shift+R.
- Every port has its own settings: "COM port", "Settings...". The defaults are 115200, 8N1, no flow control, CR LF at the end of a line.
- The log goes to `Documents\WinTerminator`, or to the folder chosen in the settings of the port: a new file each time a port is opened, with the date and time of every line. Old files are not deleted.
- Opening a port turns on DTR and RTS. Some boards, like ESP32 and Arduino, may restart because of this: the lines can be turned off in the settings of the port. A driver may still change them for a moment while it opens the port.
- A long line takes one row, its end is hidden behind the right edge and appears when the pane is wider. To see it all, turn on "COM port", "Wrap long lines".
- Sent lines are stored unencrypted in `%APPDATA%\WinTerminator\sent_COM4.txt`, except those that start with a space. If showing sent lines is on, all of them also go to the log.

## Always on top

A small window that stays out of your way, and one eye on it is enough. Everything is in the menu (Ctrl+right click), "Transparency":

- "Always on top" keeps the window above the others. Off by default.
- While you work in another program, the window is transparent: 85 % by default, or 100, 70, 50, 30 and 10 %. It is opaque again as soon as you click it. The text becomes transparent together with the window.
- When a connected COM port is lost, the window becomes opaque, so you notice it. After reconnection it is transparent again. If you turn that off, it stays opaque until you click it. Both can be turned off.

Ctrl+Shift+M is the opposite of a maximized pane: the whole window shrinks to the active pane and stays on top. The other panes keep running, they are just hidden. Move the small window to a corner once, and next time it opens there with the size you gave it. Every pane has its own place and size. Only you move and resize it: window managers like Dell Display Manager cannot. Ctrl+Shift+M again brings back the big window with all panes.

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

English and Russian are built in. The `lang` folder next to `WinTerminator.exe` adds the menu in Hebrew, German, French, Spanish, Portuguese, Italian, Romanian, Bulgarian, Polish, Ukrainian, Simplified Chinese, Korean and Japanese; everything else stays in English. Native speakers have not checked these translations, so corrections are welcome. Choose the language in the menu (Ctrl+right click). By default it is the same as in Windows, or English if there is no such translation.

To add a language without rebuilding:

1. Open the `lang` folder next to `WinTerminator.exe`, or create it.
2. Copy `lang/template.txt` there and name it after the language code, for example `de.lang`.
3. Translate the text to the right of `=` and save the file as UTF-8. Keep `%1`, `%2` and `%3`: they are replaced with values.
4. Restart the program and choose the language in the menu.

Lines without a translation are shown in English. A `ru.lang` or `en.lang` file replaces the built-in language.

## Known limitations

- A board may collect its output while the port is closed. When the port opens, all of it arrives at once, and the terminal shows it instead of discarding it. The time of these lines is when they were received, not when they happened. If you do not need the old data, turn on "Clear old data when opening" in the settings of the port: everything received in the first half a second is dropped. After a restart of the computer there may be no collected output: an adapter may start to collect only after the port has been opened once. If the buffer of the board overflows, some lines are lost or joined before they reach the terminal.
- Only lines sent with Enter go to a COM port. Ctrl+C and other control characters are not sent.
- Several pasted lines go to the port without pauses. A slow board may miss some of them.
- Right-to-left text (Hebrew, Arabic) inside panes is shown in reverse order.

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
