#pragma once

#include "Module.hpp"

#include <mutex>

// The totem pop when a totem saves you: smaller, shorter, moved aside or hidden, so it no longer covers the fight.
class TotemPop : public Module {
public:
    struct Style {
        bool hide = false;
        float scale = 1.f;
        float duration = 1.f;
        float x = 0.f, y = 0.f;
        bool same(const Style& o) const;
        bool vanilla() const;
    };

    TotemPop();
    ~TotemPop() override;
    bool available() const override;
    void drawSettings() override;
    void preview() override { play(style()); }
    void readSettings() override;

    Style style();

private:
    void store(const Style& st);
    void play(const Style& st);

    std::mutex lock_;
    Style style_;
    double previewStart_ = -100.0;
};

// The start of every totem pop the game shows, which is the local player's own, told from the pop's render hook.
namespace totempop {

bool hooked();
// up to four listeners, each called once per pop on the render thread; they must return at once
void onPop(void (*listener)());

}
