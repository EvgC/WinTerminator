// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 WinTerminator authors
// Interface languages: built-in texts, translation files, lookup. No Windows API.
#pragma once
#include <initializer_list>
#include <string>
#include <vector>

enum class Text {
    kMenuCopy, kMenuPaste, kMenuSplitTopBottom, kMenuSplitLeftRight, kMenuZoom, kMenuBroadcast,
    kMenuLanguage, kMenuLanguageAuto, kMenuSession, kMenuClose,
    kTitleZoomed,        // %1 = number of panes
    kTitleBroadcast,
    kPaneScrolled,       // %1 = lines above the bottom
    kPaneExited,         // %1 = exit code
    kConfirmClose,       // %1 = number of panes
    kErrorNoConPty,
    kErrorPipe,
    kErrorPseudoConsole,
    kErrorStart,         // %1 = command
    kErrorDetails,       // %1 = what failed, %2 = error code, %3 = system message
    kCount
};

struct LanguageInfo {
    std::string code;  // "en", "ru", "pt-br"
    std::string name;  // name in the language itself
};

// Adds a language from the text of a .lang file (UTF-8, "key = text" lines, # comments).
// Missing keys fall back to English. A file with a built-in code replaces that language.
// Returns false if the code is invalid or the file has no known keys.
bool add_language(const std::string& code, const std::string& file_text);

std::vector<LanguageInfo> available_languages();

// Returns false and selects English if there is no such language.
bool select_language(const std::string& code);

// Text in the selected language, UTF-8. %1, %2... are replaced with the values.
std::string translate(Text text, std::initializer_list<std::string> values = {});

// All keys with English texts: the contents of lang/template.txt without its header.
std::string english_template();
