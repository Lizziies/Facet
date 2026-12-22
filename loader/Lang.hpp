#pragma once

#include "core/Locale.hpp"

#include <string>

namespace lang {

// %LOCALAPPDATA%\Facet\lang.txt ("auto" or a two-letter code) is shared with the dll; without it the
// loader follows the Minecraft language, then the Windows language, then English
void load();
bool german();
void setGerman(bool on); // compatibility switch
locale::Code chosen();   // Auto or a concrete language
locale::Code current();  // resolved language in use
void setLanguage(locale::Code picked);

// the English text is the key; a missing translation falls back to English
const char* tr(const char* english);
std::wstring wide(const char* english);

}
