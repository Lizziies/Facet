#pragma once

#include "Module.hpp"
#include "core/Image.hpp"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Replaces the game's crosshair with one the overlay draws. The game still decides when a crosshair shows (camera,
// HUD, game mode) and where; only its own draw call is skipped.
class Crosshair : public Module {
public:
    // the first five keep their numbers from older configs
    enum Shape { Cross, Dot, Circle, CrossDot, Tee, Heart, Square, Diamond, Triangle, Pixels, Picture, ShapeCount };
    static constexpr int cells = 15;

    struct Style {
        int shape = Cross;
        int length = 7;
        int thickness = 2;
        int gap = 3;
        int dot = 2;
        bool centerDot = false;
        bool outline = true;
        int outlineWidth = 1;
        int outlineColor = 9;
        int color = 0;
        int opacity = 100;
        bool rainbow = false;
        float rainbowSpeed = 1.f;
        bool clickColor = true;
        int second = 6;
        bool pulse = true;
        bool dynamic = false;
        int moveSpread = 3;
        int jumpSpread = 4;
        int sneakShrink = 2;
        int clickSpread = 2;
        bool target = false;
        int targetColor = 4;
        bool invert = false;
        int rotation = 0;
        bool spin = false;
        int spinSpeed = 90;
        int offsetX = 0;
        int offsetY = 0;
        int cell = 2;
        std::string grid;
        std::string image;
        float imageScale = 1.f;
        bool tint = false;
    };

    // one drawing of the crosshair: where, how big, and the colours of this frame
    struct Frame {
        ImVec2 centre;
        float k = 1.f;
        float spread = 0.f;
        float grow = 1.f;
        float angle = 0.f;
        float aim = 0.f;
        float alpha = 1.f;
        ImU32 color = 0, second = 0, dark = 0, black = 0;
        bool outline = true;
    };

    Crosshair();
    ~Crosshair() override;
    bool available() const override;
    bool draws() const override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;

    // game UI thread: the game was about to draw its crosshair, centred here (in pixels, 0 when unknown)
    void seen(ImVec2 centre);

private:
    struct Saved {
        std::filesystem::file_time_type at;
        std::shared_ptr<const img::Image> image;
    };

    void tick(uintptr_t player);
    bool onTarget() const;
    bool showing() const { return misses_ <= 2; }
    void animate(bool clicking);
    bool clicking() const;
    float spreadTarget(bool clicking) const;
    Frame frame(ImVec2 centre, float k, float target) const;
    void paint(ImDrawList* draw, const Frame& f);
    const img::Image* picture();
    void preview();
    void shapes();
    void sizes();
    void editor();
    void library();
    void scan(bool now);
    void colors();
    void clicks();
    void motion();
    void put(int x, int y, char value);
    void edited();
    void saveGrid();
    void save();

    Style style_;
    std::atomic<bool> fresh_{false};
    std::atomic<float> x_{0.f}, y_{0.f};
    std::atomic<bool> entity_{false};
    std::atomic<ULONGLONG> tickAt_{0};
    bool logged_ = false;
    bool loggedTarget_ = false;
    int misses_ = 3;
    float target_ = 0.f;
    float demoAim_ = 0.f;
    float pulse_ = 0.f;
    float spread_ = 0.f;
    float angle_ = 0.f;
    int animated_ = -1;
    bool previewClick_ = false;
    int brush_ = 1;
    std::string status_;
    std::shared_ptr<const img::Image> picture_;
    std::string pictureFor_;
    std::map<std::string, Saved> saved_;
    std::map<std::string, std::filesystem::file_time_type> broken_;
    ULONGLONG scannedAt_ = 0;
};
