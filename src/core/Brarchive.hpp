#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

// The game's GDK builds pack each folder of a resource pack into `__brarchive/<folder>.brarchive`: a 16-byte header
// (magic 0x267052A0B125277D, entry count, version 1), 256 bytes per entry (name length, name, offset and size of the
// file after the table), then the files themselves, uncompressed. Entries are named without their folder.
namespace brarchive {

// the file's bytes, or nothing; an archive's table is read once and kept until forget()
std::vector<uint8_t> file(const std::filesystem::path& archive, std::string_view name, uint32_t maxSize = 1 << 20);
void forget();

}
