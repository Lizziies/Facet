#pragma once

#include <filesystem>

namespace payload {

// The release is one exe: Facet.dll travels inside it as resource 10 and is written to
// %LOCALAPPDATA%\Facet\bin\<version>-<hash>\Facet.dll. Each build gets its own folder because the game keeps the
// copy it loaded locked until it closes. Empty when the exe carries no dll or the folder can't be written.
std::filesystem::path unpack();
// removes the folders older builds left behind; one the game still has loaded stays until the next start
void prune(const std::filesystem::path& keep);

}
