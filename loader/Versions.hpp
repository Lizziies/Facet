#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace versions {

enum class Step { idle, working, keeping, downloading, installing, copying, backing, starting };

struct Build {
    // the game's file version, e.g. 1.26.65.1
    std::string build;
    // what the player reads, e.g. 26.65
    std::string name;
    // a copy in Facet's versions folder that starts with one click
    bool ready = false;
    // the Minecraft that Windows has installed is this version
    bool store = false;
    // Facet has signatures for it; a copy of a version it dropped can still be removed
    bool supported = true;
    uint64_t bytes = 0;
};

struct Status {
    // newest first
    std::vector<Build> builds;
    // the build the current step works on
    std::string busy;
    Step step = Step::idle;
    uint64_t done = 0, total = 0;
    // English text, translated where it is drawn, for the build in failed
    std::string error;
    std::string failed;
    // English text about the last start, such as the world backup
    std::string note;
    // counts the games started from here, so the window can arm the injection
    int starts = 0;
};

// root is %LOCALAPPDATA%\Facet; the copies go to root\versions, world backups to root\backups
void start(const std::filesystem::path& root);
void stop();
Status status();
void refresh();

// gets the build into Facet's versions folder: from the installed Minecraft when that is the build, otherwise from
// Microsoft's download through Windows' own installer
void fetch(const std::string& build);
// starts the copy; before a version older than the last one that ran, the worlds are backed up first
void play(const std::string& build);
void remove(const std::string& build);
// stops a download; the part on disk is picked up next time
void cancel();
// the version of the running game (major.minor.build), whoever started it
void seen(const std::string& version);
std::filesystem::path folder();

}
