#pragma once

#include <filesystem>

namespace paths {

void init(void* module);
const std::filesystem::path& root();
const std::filesystem::path& dllDir();

}
