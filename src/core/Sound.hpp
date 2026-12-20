#pragma once

#include "Synth.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Short sounds Facet plays itself, next to the game's own, on a thread of Facet's: the game and render threads only
// queue a request, so making a sound, reading a file or opening the device never happens inside a frame. XAudio2
// plays several at once; without it a waveOut device plays one at a time. The game's audio is not touched.
namespace sound {

// Facet's own sounds, made in code the first time they play, so no sound file ships with Facet
using Builtin = synth::Sound;
inline std::span<const Builtin> builtins() { return synth::builtins(); }

// A sound is a built-in id or the name of a .wav, .ogg or .mp3 file in the sounds folder.
bool isFile(std::string_view sound);

// any thread, returns at once: volume 0 to 1, pitch as a playback rate (0.25 to 4)
void play(std::string_view sound, float volume, float pitch = 1.f);
// makes or reads the sound ahead of its first play
void prepare(std::string_view sound);
// teardown: stops every sound and the thread; false when the thread did not stop in time
bool stop();

std::filesystem::path folder();
void openFolder();
// the sound thread lists the folder again; files() has the result a moment later
void rescan();
std::vector<std::string> files();
// why a file could not be played, English; empty when it played or was not tried yet
std::string problem(std::string_view name);

}
