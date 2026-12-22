#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

// Whether Minecraft shows a screen (pause, chat, inventory), told by the cursor and Esc alone, for displays that hide
// there. Input's poll looks every 10 ms, any thread may ask; tools/screentest runs it without Windows.
namespace input {

class Screens {
public:
    // playing: the game holds the mouse; esc: Esc went down since the last look; menu: Facet's menu takes the keys
    void look(uint64_t now, bool playing, bool esc, bool menu) {
        const bool was = held;
        // Only an Esc that began while playing opens a screen. The game closes one within a look, so an Esc seen
        // together with the mouse back in the game is the one that closed it.
        if (esc && was && !menu) escAt = now;
        else if (playing && !was) escAt = 0;
        if (playing || menu) seenAt = now;
        held = playing;
    }

    void away() { held = false; }

    bool open(uint64_t now, unsigned holdMs) const {
        // Esc while playing opens the pause screen, whose cursor only shows some frames later
        const uint64_t esc = escAt.load(std::memory_order_relaxed);
        if (holdMs == 0 && esc && now - esc < 400) return true;
        if (held.load(std::memory_order_relaxed)) return false;
        const uint64_t seen = seenAt.load(std::memory_order_relaxed);
        // a cursor that shows for a frame or two after Facet's menu or a screen closed is no screen yet
        return seen == 0 || now - seen >= std::max(holdMs, 40u);
    }

    bool playing() const { return held.load(std::memory_order_relaxed); }
    uint64_t lastPlayed() const { return seenAt.load(std::memory_order_relaxed); }

private:
    std::atomic<bool> held{false};
    std::atomic<uint64_t> seenAt{0};
    std::atomic<uint64_t> escAt{0};
};

}
