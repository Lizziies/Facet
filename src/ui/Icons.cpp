#include "Icons.hpp"
#include "Theme.hpp"

#include <array>
#include <string_view>

namespace icons {

namespace {

struct Art {
    std::string_view id;
    std::array<std::string_view, 16> rows;
};

unsigned colorOf(char c) {
    switch (c) {
    case 'B': return 0x55505A;
    case 'E': return 0x23864A;
    case 'H': return 0xFFF3B8;
    case 'K': return 0x2A2140;
    case 'P': return 0xFBD9E6;
    case 'R': return 0xEE7F8C;
    case 'V': return 0xB07CFF;
    case 'W': return 0xF1E2FF;
    case 'b': return 0x3A363D;
    case 'd': return 0xA8741F;
    case 'e': return 0x4FD17D;
    case 'g': return 0xDCAA3E;
    case 'h': return 0xF4D46A;
    case 'k': return 0x1B1424;
    case 'm': return 0x3D3357;
    case 'o': return 0x2A1D10;
    case 'p': return 0xF28DB2;
    case 'q': return 0xE06D9A;
    case 'r': return 0xC9557F;
    case 's': return 0x8F3A5C;
    case 'v': return 0x7A4BD6;
    case 'w': return 0xEDEAEE;
    case 'x': return 0x6E6871;
    case 'y': return 0xE3B873;
    }
    return 0;
}

// 16x16 pixel art, one character per pixel, drawn by hand for Facet
constexpr Art arts[] = {
    {"crystal",
        {".......PP.......",
         "......PPpp......",
         ".....PPpppq.....",
         "....PPppppqq....",
         "...PPpppppqqr...",
         "...Ppppppqqqr...",
         "....ppppqqqr....",
         ".....pqqqqr.....",
         "......qqrr......",
         ".......rs.......",
         "....bbbbbbbb....",
         "...bBBBBBBBBb...",
         "...bbbbbbbbbb...",
         "....xxxxxxxx....",
         "................",
         "................"}},
    {"cps",
        {"................",
         "................",
         "............ppp.",
         "............Ppq.",
         "............ppq.",
         "........ppp.ppq.",
         "........Ppq.ppq.",
         "........ppq.ppq.",
         "....ppp.ppq.ppq.",
         "....Ppq.ppq.ppq.",
         "....ppq.ppq.ppq.",
         "ppp.ppq.ppq.ppq.",
         "Ppq.ppq.ppq.ppq.",
         "pqq.pqq.pqq.pqq.",
         "................",
         "................"}},
    {"anchor",
        {".mmmmmmmmmmmmmm.",
         "mKyyKKyyKKbbKKKm",
         "mKKKKKKKKKKKKKKm",
         "mkKkkKkkvkkKkkkm",
         "mkkvkkkkkkkkKkvm",
         "mkkkkvvvvvvkkkkm",
         "mKkkvVVVVVVvkKkm",
         "mkkkvVWWWWVvkkkm",
         "mkvkvVWWWWVvkkkm",
         "mkkkvVVVVVVvkvkm",
         "mKkkkvvvvvvkkkkm",
         "mkkvkkkkkkKkkkkm",
         "mkKkkkvkkkkkkvKm",
         "mKkkKkkkkKkkkkkm",
         ".mmmmmmmmmmmmmm.",
         "................"}},
    {"tracker",
        {".....oooooo.....",
         "....ohHHHHho....",
         "....ohhhhhgo....",
         "....oheghego....",
         "....ohhhhhgo....",
         "....ogddddgo....",
         ".oo..ogggdo..oo.",
         "ohhooohhggooohgo",
         "ohhhhhheEhhhhhgo",
         "oggggggEEgg.RRR.",
         ".oo..ohggdoR...R",
         ".....ohggdoR.w.R",
         "....ohgoogdR...R",
         "....oddoodd.RRR.",
         ".....oo..oo.....",
         "................"}},
    {"warning",
        {".....oooooo.....",
         "....ohHHHHho....",
         "....ohhhhhgo....",
         "....oheghego....",
         "....ohhhhhgo....",
         "....ogddddgo....",
         ".oo..ogggdo..oo.",
         "ohhooohhggooohgo",
         "ohhhhhheE...R...",
         "oggggggEE..RwR..",
         ".oo..ohgg..RwR..",
         ".....ohgg.RRwRR.",
         "....ohgoo.RRRRR.",
         "....oddooRRRwRRR",
         ".....oo..RRRRRRR",
         "................"}},
    {"highlight",
        {"pp............pp",
         "p..............p",
         ".....oooooo.....",
         "....ohHHHHho....",
         "....oheghego....",
         "....ohhhhhgo....",
         ".oo..ogggdo..oo.",
         "ohhooohhggooohgo",
         "ohhhhhheEhhhhhgo",
         "oggggggEEgggggdo",
         ".oo..ohggdo..oo.",
         ".....ohggdo.....",
         "....ohgoogdo....",
         "....oddo.odd....",
         "p..............p",
         "pp............pp"}},
    {"pop",
        {".......h........",
         "..h....h....h...",
         "...h.......h....",
         ".....oooooo.....",
         "h...ohHHHHho...h",
         ".h..oheghego..h.",
         "....ohhhhhgo....",
         ".oo..ogggdo..oo.",
         "ohhooohhggooohgo",
         "ohhhhhheEhhhhhgo",
         "oggggggEEgggggdo",
         ".oo..ohggdo..oo.",
         ".....ohggdo.....",
         "..h.ohgoogdo.h..",
         ".h..oddo.odd..h.",
         "................"}},
    {"crosshair",
        {"................",
         ".......pp.......",
         ".......pp.......",
         ".......pp.......",
         ".......pp.......",
         "................",
         "................",
         ".pppp..ww..pppp.",
         ".pppp..ww..pppp.",
         "................",
         "................",
         ".......pp.......",
         ".......pp.......",
         ".......pp.......",
         ".......pp.......",
         "................"}},
    {"switch",
        {"................",
         ".......PP.......",
         "......PppP......",
         ".....PpqqpP.....",
         "......pqqr......",
         ".......rr.......",
         "................",
         "bbbbbbbbbbbbbbbb",
         "bkkkkbppppbkkkkb",
         "bkPpkbpwwpbkhgkb",
         "bkqrkbpwwpbkgdkb",
         "bkkkkbppppbkkkkb",
         "bbbbbbbbbbbbbbbb",
         "................",
         "................",
         "................"}},
};

}

void draw(ImDrawList* d, std::string_view id, ImVec2 at, float size, float alpha) {
    for (auto& art : arts) {
        if (art.id != id) continue;
        float px = size / 16.f;
        for (int y = 0; y < 16; y++) {
            const auto& row = art.rows[size_t(y)];
            for (int x = 0; x < 16;) {
                char c = row[size_t(x)];
                int end = x + 1;
                while (end < 16 && row[size_t(end)] == c) end++;
                if (c != '.') {
                    ImVec2 a{at.x + float(x) * px, at.y + float(y) * px};
                    ImVec2 b{at.x + float(end) * px, a.y + px};
                    d->AddRectFilled(a, b, theme::rgba(colorOf(c), alpha));
                }
                x = end;
            }
        }
        return;
    }
}

}
