#pragma once

#include <filesystem>

namespace paths {

void init(void* module);
const std::filesystem::path& root();
const std::filesystem::path& dllDir();
// opens a folder of Facet's in Explorer, made first if needed, on a thread of its own: starting Explorer takes long
// enough to show as a dropped frame
void show(const std::filesystem::path& folder);

}
