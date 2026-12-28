#pragma once

#include "CrosshairShape.hpp"
#include "Module.hpp"
#include "core/Image.hpp"
#include "ui/Theme.hpp"

#include <windows.h>

#include <array>
#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// Replaces the game's crosshair with one the overlay draws. The game still decides when a crosshair shows (camera,
// HUD, game mode) and where; only its own draw call is skipped.
class Crosshair : public Module {
public:
    static constexpr int cells = 15;

    // a colour of the player's own, for the swatch after the palette
    using Hue = theme::Own;

    struct Style {
        int shape = xhair::Cross;
        int length = 7;
        int lengthY = 7;
        bool splitLength = false;
        int thickness = 2;
        int gap = 3;
        int round = 0;
        // a bit per shape that is drawn filled
        int filled = 1 << xhair::Heart | 1 << xhair::Star | 1 << xhair::Sparkle | 1 << xhair::Flower | 1 << xhair::Moon |
                     1 << xhair::Bow;
        int arms = 15;
        int starPoints = 5;
        int petals = 5;
        int dotCount = 4;
        int arcCount = 2;
        int sharp = 50;
        int dot = 2;
        bool centerDot = false;
        bool squareDot = false;
        bool dotOwn = false;
        int dotColor = 1;
        int dotOpacity = 100;
        bool outer = false;
        int outerLength = 4;
        int outerThickness = 2;
        int outerGap = 3;
        int outerOpacity = 60;
        bool outline = true;
        int outlineWidth = 1;
        int outlineColor = 9;
        int outlineOpacity = 90;
        bool glow = false;
        int glowSize = 4;
        int glowStrength = 50;
        bool glowOwn = false;
        int glowColor = 1;
        bool smooth = true;
        int scale = 100;
        int pulseSize = 25;
        int color = 0;
        int opacity = 100;
        bool rainbow = false;
        float rainbowSpeed = 1.f;
        bool clickColor = true;
        int second = 6;
        bool pulse = false;
        bool dynamic = false;
        int moveSpread = 3;
        int jumpSpread = 4;
        int sneakShrink = 2;
        int clickSpread = 2;
        bool target = false;
        int targetColor = 4;
        bool crystalOwn = false;
        int crystalColor = 6;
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
        std::array<Hue, 7> custom{};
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
        ImU32 color = 0, second = 0, dark = 0, black = 0, dot = 0, outer = 0, glow = 0;
        bool outline = true;
    };

    // a crosshair's rects, made again only when its geometry or the middle's place in its pixel changes; a spinning
    // one keeps one set per angle it reached, so after one turn it draws from the cache
    struct Cached {
        xhair::Geometry geometry;
        float fx = -1.f, fy = -1.f;
        std::map<int, std::vector<xhair::Run>> turns;
        const std::vector<xhair::Run>& get(const xhair::Geometry& g, float x, float y);
    };

    Crosshair();
    ~Crosshair() override;
    bool available() const override;
    bool draws() const override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;
    void preview() override;
    float picture() const override { return 112.f; }
    void sample(ImDrawList* draw, ImVec2 middle, float k);
    void readSettings() override;
    void work() override;
    // the PNG a crosshair setup draws, when that file is not in this PC's crosshairs folder; empty otherwise
    static std::string missingPicture(const nlohmann::json& settings);

    // game UI thread: the game was about to draw its crosshair, centred here (in pixels, 0 when unknown)
    void seen(ImVec2 centre);

private:
    struct Saved {
        std::filesystem::file_time_type at;
        std::shared_ptr<const img::Image> image;
    };

    void tick(uintptr_t player);
    bool onTarget() const;
    unsigned aimed() const;
    bool showing() const { return misses_ <= 2; }
    void animate(bool clicking);
    bool clicking() const;
    float spreadTarget(bool clicking) const;
    Frame frame(ImVec2 centre, float k, float target) const;
    xhair::Geometry geometry(const Frame& f, bool flat) const;
    unsigned rgb(int role) const;
    void paint(ImDrawList* draw, const Frame& f, Cached& cache);
    std::shared_ptr<const img::Image> picture();
    void styles();
    void shapes();
    void sizes();
    void centre();
    void outerLines();
    void edges();
    bool colorRow(const char* id, int role, bool lit = true);
    void editor();
    void library();
    void scanFolder();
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
    std::atomic<bool> entity_{false}, crystal_{false}, telling_{false};
    bool demoCrystal_ = false, aimCrystal_ = false, loggedCrystal_ = false;
    // style_.target for the game thread
    std::atomic<bool> aiming_{false};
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
    Cached game_, preview_;
    std::array<Cached, xhair::ShapeCount> icons_;

    // The crosshairs folder is listed and its PNGs decoded on Facet's worker (work()), while the PNG page asks for
    // it, and the picture in use is read there when it changes; the menu and the overlay take what it published.
    using SavedList = std::map<std::string, Saved>;
    struct Library {
        std::shared_ptr<const SavedList> saved;
        std::string pictureName;
        std::shared_ptr<const img::Image> picture;
        std::optional<img::Image> toSave;
        std::string status;
    };
    std::mutex libLock_;
    Library lib_;
    std::atomic<ULONGLONG> listAsked_{0};
    std::atomic<bool> listNow_{false};
    // worker only
    std::string loadedName_;
    std::map<std::string, std::filesystem::file_time_type> broken_;
    ULONGLONG scannedAt_ = 0;
};
