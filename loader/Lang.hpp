#pragma once

#include <string>

namespace lang {

// %LOCALAPPDATA%\Facet\lang.txt ("en" or "de") is shared with the dll; without it Facet starts in English
void load();
bool german();
void setGerman(bool on);

// the English text is the key; a missing German entry falls back to English
const char* tr(const char* english);
std::wstring wide(const char* english);

}
