#include "Scanner.hpp"
#include "game/Memory.hpp"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace scanner {

static size_t firstKnown(const Pattern& p) {
    size_t i = 0;
    while (i < p.mask.size() && !p.mask[i]) i++;
    return i;
}

std::optional<Pattern> parse(const std::string& text) {
    Pattern p;
    size_t i = 0;
    while (i < text.size()) {
        if (std::isspace((unsigned char)text[i])) {
            i++;
            continue;
        }
        if (text[i] == '?') {
            p.bytes.push_back(0);
            p.mask.push_back(false);
            while (i < text.size() && text[i] == '?') i++;
            continue;
        }
        if (i + 1 >= text.size() || !std::isxdigit((unsigned char)text[i]) || !std::isxdigit((unsigned char)text[i + 1]))
            return std::nullopt;
        p.bytes.push_back((uint8_t)std::stoul(text.substr(i, 2), nullptr, 16));
        p.mask.push_back(true);
        i += 2;
    }
    if (firstKnown(p) == p.bytes.size()) return std::nullopt;
    return p;
}

std::vector<Region> codeRegions(uintptr_t base) {
    std::vector<Region> out;
    if (!base) return out;
    IMAGE_DOS_HEADER dos{};
    if (!mem::read(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 || dos.e_lfanew >= 0x10000) return out;
    IMAGE_NT_HEADERS nt{};
    if (!mem::read(base + uintptr_t(dos.e_lfanew), nt) || nt.Signature != IMAGE_NT_SIGNATURE) return out;
    uintptr_t imageEnd = base + nt.OptionalHeader.SizeOfImage;
    auto* ntPtr = reinterpret_cast<IMAGE_NT_HEADERS*>(base + uintptr_t(dos.e_lfanew));
    auto* sec = IMAGE_FIRST_SECTION(ntPtr);
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; i++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uintptr_t start = base + sec->VirtualAddress;
        size_t size = sec->Misc.VirtualSize ? size_t(sec->Misc.VirtualSize) : size_t(sec->SizeOfRawData);
        if (start >= imageEnd || size == 0) continue;
        uintptr_t end = std::min(imageEnd, start + size);
        for (uintptr_t cur = start; cur < end;) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<void*>(cur), &mbi, sizeof(mbi)) || mbi.RegionSize == 0) break;
            uintptr_t segEnd = std::min(end, reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
            if (segEnd <= cur) break;
            if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                out.push_back({cur, size_t(segEnd - cur)});
            cur = segEnd;
        }
    }
    return out;
}

// Pick an uncommon fixed byte as memchr anchor to avoid false hits on frequent x64 bytes (0x00, 0x48, 0x89, 0x8B, 0xFF).
static size_t bestAnchor(const Pattern& p) {
    auto common = [](uint8_t b) {
        return b == 0x00 || b == 0x48 || b == 0x89 || b == 0x8B || b == 0xFF || b == 0x24 || b == 0xCC || b == 0x0F || b == 0x4C;
    };
    size_t best = p.bytes.size();
    for (size_t i = 0; i < p.bytes.size(); i++) {
        if (!p.mask[i]) continue;
        if (best == p.bytes.size()) best = i;
        if (!common(p.bytes[i])) return i;
    }
    return best;
}

std::vector<uintptr_t> find(const Pattern& p, const std::vector<Region>& regions, size_t limit) {
    std::vector<uintptr_t> hits;
    size_t n = p.bytes.size();
    if (n == 0 || limit == 0) return hits;
    size_t lead = firstKnown(p);
    if (lead >= n) return hits;
    size_t anchor = bestAnchor(p);
    uint8_t anchorByte = p.bytes[anchor];

    for (auto& r : regions) {
        auto* data = reinterpret_cast<const uint8_t*>(r.start);
        if (r.size < n) continue;
        const uint8_t* end = data + r.size - n + 1;
        const uint8_t* cur = data;
        while (cur < end) {
            auto* at = static_cast<const uint8_t*>(std::memchr(cur + anchor, anchorByte, size_t(end - cur)));
            if (!at) break;
            cur = at - anchor;
            bool ok = true;
            for (size_t k = lead; k < n; k++) {
                if (p.mask[k] && cur[k] != p.bytes[k]) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                hits.push_back(reinterpret_cast<uintptr_t>(cur));
                if (hits.size() >= limit) return hits;
            }
            cur++;
        }
    }
    return hits;
}

uintptr_t resolveRip(uintptr_t at, int offset, int length) {
    int32_t rel = 0;
    if (!mem::read(at + offset, rel)) return 0;
    return at + length + rel;
}

}
