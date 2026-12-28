#pragma once

#include "GhostGuide.hpp"
#include "Module.hpp"
#include "hook/Ghost.hpp"

#include <atomic>
#include <optional>

class AntiGhosting : public Module {
public:
    AntiGhosting();
    ~AntiGhosting() override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void work() override;
    void onFrame(ImDrawList* draw) override;
    bool guiding() const override;

private:
    enum Profile { Standard, Measured, Gentle, Strong, DarkPlaces, Own, profileCount };
    struct Values {
        float response = 4.f;
        int dark = 20, sharp = 10, room = 0;
        bool operator==(const Values&) const = default;
    };
    struct Push {
        int strength = 30, dark = 0;
    };
    struct Kind;
    struct Preset;
    struct Hunt {
        int click = -1;
        float around = 0.f, reach = 0.f, response = 0.f;
        int dark = 0;
        bool on() const { return click >= 0; }
    };

    static const Kind kinds[];
    static const Preset presets[];

    void sync();
    void save();
    void choose(int profile);
    Push push() const;
    void fineTune();
    void put(const Values& v);
    Values now() const;
    float room() const;
    ghost::Panel panel(const Values& v, float age) const;
    void strip();
    bool lane(int index, float tall, const char* name, bool with, const Values& values);
    void finder();
    void explain();
    void start(bool fromMenu);
    void keep(const ghost::Fit& fit);
    bool waiting();
    bool fitted();
    void hunt();
    void take(const Values& v);
    Values offer(int lane) const;

    std::atomic<int> profile_{Standard}, strength_{30}, pushDark_{0};
    std::atomic<float> response_{4.f};
    std::atomic<int> dark_{20}, sharp_{10}, room_{0};
    std::atomic<bool> match_{true};
    std::atomic<int> hz_{60};
    std::atomic<unsigned long long> shown_{0};
    unsigned long long due_ = 0;
    double drawn_ = 0.0;
    float age_ = 0.f;
    int ground_ = 0;
    Hunt hunt_;
    std::optional<Values> found_;
    GhostGuide guide_;
    bool explaining_ = false, reveal_ = false;
};
