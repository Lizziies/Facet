#pragma once

#include "Locale.hpp"

#include <format>
#include <span>
#include <string>

namespace i18n {

struct Entry {
    const char* en;
    const char* de;
};

// Every area keeps the German texts it draws in a table of its own, next to the code that uses them:
//   static const i18n::Entry german[] = {{"Size", "Größe"}};
//   static const i18n::Table table(german);
// Translators add the other languages in lang/translations.json; a missing entry falls back to English.
struct Table {
    explicit Table(std::span<const Entry> entries);
};

// lang.txt in Facet's folder holds "auto" or a two-letter language code and is shared with the loader.
// A missing file means "auto": the Minecraft language, then the Windows language, then English.
bool german();
void setGerman(bool on); // compatibility switch for the screenshot tour

locale::Code current();  // resolved language in use (never Auto)
locale::Code chosen();   // setting: Auto or a concrete language
bool autoMode();
locale::Code detected(); // language Auto currently picks
void setLanguage(locale::Code picked);
// picks up a choice the loader wrote and a changed Minecraft language while the game runs
void tick();

const char* tr(const char* en);

// a translation with broken placeholders falls back to the English one instead of throwing mid-frame
template <class... Args>
std::string fmt(const char* en, const Args&... args) {
    try {
        return std::vformat(tr(en), std::make_format_args(args...));
    } catch (const std::format_error&) {
        return std::vformat(en, std::make_format_args(args...));
    }
}

}
