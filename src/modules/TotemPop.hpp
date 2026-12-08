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
        bool vanilla() const;
    };

    TotemPop();
    bool available() const override;
    void drawSettings() override;

    Style style();

private:
    void load();
    void store(const Style& st);
    void preview(const Style& st);

    std::mutex lock_;
    Style style_;
    double previewStart_ = -100.0;
};
