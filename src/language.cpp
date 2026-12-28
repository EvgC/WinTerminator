// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Evgeny Chasovnikov (EvgC)
#include "language.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace {
constexpr size_t kTextCount = static_cast<size_t>(Text::kCount);
constexpr char kNameKey[] = "language.name";

struct Entry {
    const char* key;
    const char* english;
    const char* russian;
};

// Same order as enum Text.
const Entry kEntries[] = {
    {"menu.copy", "Copy", "Копировать"},
    {"menu.paste", "Paste", "Вставить"},
    {"menu.split_top_bottom", "Split top/bottom", "Разделить сверху/снизу"},
    {"menu.split_left_right", "Split left/right", "Разделить слева/справа"},
    {"menu.zoom", "Maximize pane", "Развернуть панель"},
    {"menu.broadcast", "Type in all panes", "Ввод во все панели"},
    {"menu.language", "Language", "Язык (Language)"},
    {"menu.language_auto", "Same as Windows", "Как в Windows"},
    {"menu.session", "Restore session at start", "Восстанавливать сеанс"},
    {"menu.close", "Close pane", "Закрыть панель"},
    {"title.zoomed", "maximized, panes: %1", "развёрнуто, панелей: %1"},
    {"title.broadcast", "TYPING IN ALL PANES", "ВВОД ВО ВСЕ ПАНЕЛИ"},
    {"pane.scrolled", "%1 up", "выше на %1"},
    {"pane.exited", "The program exited with code %1. Enter - close the pane",
     "Программа завершилась с кодом %1. Enter - закрыть панель"},
    {"confirm.close", "Open panes: %1. Close all?", "Открыто панелей: %1. Закрыть все?"},
    {"error.no_conpty", "Windows 10 version 1809 or newer is required (ConPTY).",
     "Нужна Windows 10 версии 1809 или новее (ConPTY)."},
    {"error.pipe", "Cannot create a pipe", "Не удалось создать канал"},
    {"error.pseudoconsole", "Cannot create a pseudoconsole", "Не удалось создать псевдоконсоль"},
    {"error.start", "Cannot start \"%1\"", "Не удалось запустить \"%1\""},
    {"error.details", "%1: error %2. %3", "%1: ошибка %2. %3"},
    {"menu.serial", "COM port", "COM-порт"},
    {"menu.serial_last", "Open %1", "Открыть %1"},
    {"menu.serial_settings", "Settings...", "Настройки..."},
    {"menu.serial_wrap", "Wrap long lines", "Переносить длинные строки"},
    {"menu.serial_close", "Close %1", "Закрыть %1"},
    {"serial.reconnect", "Reconnect", "Переподключить"},
    {"serial.offline", "%1 - no connection", "%1 - нет связи"},
    {"serial.busy", "%1 - used by another program", "%1 - занят другой программой"},
    {"serial.failed", "%1 - error %2", "%1 - ошибка %2"},
    {"serial.connected", "%1 - connected", "%1 - связь есть"},
    {"serial.closed", "%1 - closed", "%1 - порт закрыт"},
    {"serial.silence", "%1 - no data: %2", "%1 - нет данных: %2"},
    {"serial.reconnecting", "%1 - reconnecting", "%1 - переподключение"},
    {"serial.not_sent", "%1 - not sent: the device does not accept data",
     "%1 - не отправлено: устройство не принимает данные"},
    {"serial.no_log", "Cannot write the log to %1", "Не удаётся писать лог в %1"},
    {"serial.no_ports", "No COM ports were found.", "COM-порты не найдены."},
    {"serial.title", "COM port", "COM-порт"},
    {"serial.port", "Port", "Порт"},
    {"serial.baud", "Speed", "Скорость"},
    {"serial.data_bits", "Data bits", "Биты данных"},
    {"serial.parity", "Parity", "Чётность"},
    {"serial.stop_bits", "Stop bits", "Стоповые биты"},
    {"serial.flow", "Flow control", "Управление потоком"},
    {"serial.line_end", "Line end when sending", "Конец строки"},
    {"serial.none", "None", "Нет"},
    {"serial.even", "Even", "Чётный"},
    {"serial.odd", "Odd", "Нечётный"},
    {"serial.lines", "Lines turned on", "Включать линии"},
    {"serial.show_time", "Time before every line", "Время перед каждой строкой"},
    {"serial.show_sent", "Show sent lines", "Показывать отправленные строки"},
    {"serial.clear_buffer", "Clear old data when opening", "Очищать старые данные при открытии"},
    {"serial.write_log", "Write a log", "Писать лог"},
    {"serial.log_silence", "Note in the log if no data comes for 30 s", "Отмечать в логе, если 30 с нет данных"},
    {"serial.log_folder", "Log folder", "Папка лога"},
    {"serial.browse", "Browse...", "Обзор..."},
    {"serial.open", "Open", "Открыть"},
    {"serial.cancel", "Cancel", "Отмена"},
    {"confirm.paste", "Lines pasted: %1. Send all of them?", "Вставлено строк: %1. Отправить все?"},
    {"confirm.broadcast", "Type in all panes at once (%1)?", "Печатать сразу во все панели (%1)?"},
    {"confirm.broadcast_ports", "This also goes to: %1.", "Ввод получит и %1."},
    {"menu.look", "Transparency", "Прозрачность"},
    {"menu.on_top", "Always on top", "Поверх всех окон"},
    {"menu.inactive", "When the window is inactive:", "Когда окно неактивно:"},
    {"menu.bright_on_loss", "Opaque when a COM port is lost", "Яркое при обрыве COM-порта"},
    {"menu.fade_after_return", "Transparent again after reconnection", "Снова прозрачное после переподключения"},
    {"menu.keys", "Keyboard shortcuts", "Горячие клавиши"},
    {"keys.close", "Close the COM port or the pane", "Закрыть COM-порт или панель"},
    {"keys.neighbour", "Go to the next pane", "Перейти в соседнюю панель"},
    {"keys.border", "Move the pane border", "Сдвинуть границу панели"},
    {"keys.broadcast", "Type in all panes: on / off", "Ввод во все панели: включить / выключить"},
    {"keys.last_port", "Open the last COM port", "Открыть последний COM-порт"},
    {"keys.scroll", "Scroll", "Прокрутка"},
    {"keys.scroll_ends", "Start / end of the scrollback", "В начало / в конец истории"},
    {"keys.font", "Font size", "Размер шрифта"},
    {"keys.menu", "Open the menu", "Открыть меню"},
    {"keys.paste_selected", "Paste the last selected text", "Вставить последнее выделенное"},
    {"keys.menu_click", "Ctrl+right click", "Ctrl+правая кнопка мыши"},
    {"keys.right_click", "Right click", "Правая кнопка мыши"},
    {"keys.middle_click", "Middle click", "Средняя кнопка мыши"},
    {"menu.mini", "Shrink window to pane", "Свернуть окно до панели"},
};
static_assert(sizeof(kEntries) / sizeof(kEntries[0]) == kTextCount, "kEntries must match enum Text");

struct Language {
    LanguageInfo info;
    std::array<std::string, kTextCount> texts;  // empty = use English
};

std::vector<Language>& languages() {
    static std::vector<Language> list = [] {
        std::vector<Language> built_in(2);
        built_in[0].info = {"en", "English"};
        built_in[1].info = {"ru", "Русский"};
        for (size_t i = 0; i < kTextCount; i++) {
            built_in[0].texts[i] = kEntries[i].english;
            built_in[1].texts[i] = kEntries[i].russian;
        }
        return built_in;
    }();
    return list;
}

size_t selected_index = 0;

std::string trimmed(const std::string& text) {
    size_t from = text.find_first_not_of(" \t\r");
    if (from == std::string::npos) return {};
    return text.substr(from, text.find_last_not_of(" \t\r") - from + 1);
}

bool is_valid_code(const std::string& code) {
    return !code.empty() && code.size() <= 16 && std::all_of(code.begin(), code.end(), [](unsigned char symbol) {
        return (symbol >= 'a' && symbol <= 'z') || (symbol >= '0' && symbol <= '9') || symbol == '-' || symbol == '_';
    });
}
}  // namespace

bool add_language(const std::string& code, const std::string& file_text) {
    if (!is_valid_code(code)) return false;
    Language language;
    language.info = {code, code};
    bool has_texts = false;
    size_t position = file_text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;  // skip BOM
    while (position < file_text.size()) {
        size_t end = std::min(file_text.find('\n', position), file_text.size());
        std::string line = trimmed(file_text.substr(position, end - position));
        position = end + 1;
        size_t separator = line.find('=');
        if (line.empty() || line[0] == '#' || separator == std::string::npos) continue;
        std::string key = trimmed(line.substr(0, separator));
        std::string text = trimmed(line.substr(separator + 1));
        // Texts go to menus and to the terminal screen: no control characters.
        text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char symbol) {
            return symbol < 0x20 || symbol == 0x7F;
        }), text.end());
        if (text.empty()) continue;
        if (key == kNameKey) language.info.name = text;
        for (size_t i = 0; i < kTextCount; i++) {
            if (key != kEntries[i].key) continue;
            language.texts[i] = text;
            has_texts = true;
        }
    }
    if (!has_texts) return false;
    for (Language& existing : languages()) {
        if (existing.info.code != code) continue;
        existing = language;
        return true;
    }
    languages().push_back(language);
    return true;
}

std::vector<LanguageInfo> available_languages() {
    std::vector<LanguageInfo> list;
    for (const Language& language : languages()) list.push_back(language.info);
    return list;
}

bool select_language(const std::string& code) {
    selected_index = 0;
    for (size_t i = 0; i < languages().size(); i++) {
        if (languages()[i].info.code != code) continue;
        selected_index = i;
        return true;
    }
    return false;
}

std::string translate(Text text, std::initializer_list<std::string> values) {
    size_t index = static_cast<size_t>(text);
    std::string source = languages()[selected_index].texts[index];
    if (source.empty()) source = kEntries[index].english;
    std::string output;
    for (size_t i = 0; i < source.size(); i++) {
        bool is_value = source[i] == '%' && i + 1 < source.size() && source[i + 1] >= '1' && source[i + 1] <= '9';
        if (!is_value) {
            output += source[i];
            continue;
        }
        size_t number = static_cast<size_t>(source[++i] - '1');
        if (number < values.size()) output += values.begin()[number];
    }
    return output;
}

std::string english_template() {
    std::string output = std::string(kNameKey) + " = English\n";
    for (const Entry& entry : kEntries) output += std::string(entry.key) + " = " + entry.english + "\n";
    return output;
}
