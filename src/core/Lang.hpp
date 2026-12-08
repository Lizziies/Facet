#pragma once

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
struct Table {
    explicit Table(std::span<const Entry> entries);
};

// lang.txt in Facet's folder holds "de" or "en" and is shared with the loader; without it the Windows language decides
bool german();
void setGerman(bool on);
// picks up a choice the loader wrote while the game runs
void tick();

const char* tr(const char* en);

// a German text with broken placeholders falls back to the English one instead of throwing mid-frame
template <class... Args>
std::string fmt(const char* en, const Args&... args) {
    try {
        return std::vformat(tr(en), std::make_format_args(args...));
    } catch (const std::format_error&) {
        return std::vformat(en, std::make_format_args(args...));
    }
}

}
