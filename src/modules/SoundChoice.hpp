#pragma once

#include <json.hpp>

#include <mutex>
#include <string>

// One sound a module plays: one of Facet's sounds or a .wav, .ogg or .mp3 from %LOCALAPPDATA%\Facet\sounds, with its
// own volume, pitch and variation, and the part of a module page that picks it. Its settings are `sound`, `volume`,
// `pitch` and `vary`, or with a prefix `<prefix>Sound`, `<prefix>Volume`, ... Reading the file, making the sound and
// listing the folder happen on the sound thread, never in a frame.
class SoundChoice {
public:
    SoundChoice(std::string prefix, std::string sound, int volume, int pitch, int vary = 0);

    void read(const nlohmann::json& settings);
    // the sound chips, the sounds folder, volume, pitch, variation and Play; writes what changed into settings and
    // returns true
    bool draw(nlohmann::json& settings);
    // any thread; `climb` multiplies the pitch, for a sound that goes up with a streak
    void play(float climb = 1.f);
    // reads the file or makes the sound ahead of its first play
    void prepare();

    // the first sound file a module's settings name ("sound" or "<prefix>Sound") that is not in this PC's sounds
    // folder; empty when there is none
    static std::string missing(const nlohmann::json& settings);

private:
    struct Choice {
        std::string sound;
        int volume, pitch, vary;
    };

    std::string key(const char* name) const;
    Choice get();

    std::string prefix_;
    // what a missing setting falls back to, so a profile without them brings the defaults back
    Choice fallback_;
    std::mutex lock_;
    Choice choice_;
    // render thread
    bool tuned_ = false;
};
