#pragma once

#include <filesystem>
#include <string>
#include <string_view>

// Shared language detection and setting for the client (Facet.dll) and the loader.
// lang.txt in Facet's folder holds "auto" or a two-letter code ("en", "de", ...); a missing file means "auto".
namespace locale {

enum class Code : int { Auto = 0, En, De, Es, Fr, It, Pt, Nl, Pl, Tr, Ru, Uk, Count };

inline constexpr int count = int(Code::Count) - 1; // real languages En..Uk, Auto is not a language

struct Info {
    Code code;
    const char* id;          // "en", "de", ...
    const char* nativeName;  // "English", "Deutsch", ...
    const char* englishName; // "English", "German", ...
};

const Info& info(Code c);
const Info& infoAt(int index); // 0 .. count-1 -> En .. Uk

// "auto" (or empty / unknown) -> Auto, "de" / "de_DE" / "DE" -> De ...
Code parseSetting(std::string_view text);
Code fromTag(std::string_view tag);      // regional tag -> supported language, unsupported -> En
std::string normalizeTag(std::string_view tag); // "pt_BR" -> "pt", unsupported/empty -> "en"
const char* settingText(Code c);         // "auto", "en", "de", ...
const char* id(Code c);                  // "auto"? no: two-letter language id, Auto -> "en"

// value of game_language: in a Minecraft options.txt, "" when the key is missing or empty
std::string languageFromOptions(std::string_view optionsText);

Code detectWindows();
Code detect();              // newest options.txt (Bedrock/UWP) -> Windows UI language -> En
Code resolve(Code chosen);  // Auto -> detect(), otherwise the chosen language (invalid -> En)

// lang.txt helpers
Code readSetting(const std::filesystem::path& path);
bool writeSetting(const std::filesystem::path& path, Code c);

} // namespace locale
