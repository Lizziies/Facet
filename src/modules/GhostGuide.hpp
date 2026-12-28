#pragma once

#include "hook/Seek.hpp"

#include <imgui.h>

#include <atomic>
#include <optional>
#include <string>

class GhostGuide {
public:
    enum class Step { off, walk, bright, dark, end };
    enum class End { none, found, same, stopped };
    struct Setup {
        float sharp = 0.1f, room = 0.f;
        bool match = true;
        int hz = 60;
    };
    struct Answer {
        End how = End::none;
        ghost::Fit fit;
    };

    void arm() { armed_ = true; }
    bool takeArmed() { return armed_.exchange(false); }
    bool armed() const { return armed_; }
    void begin(const Setup& setup, bool fromMenu);
    void halt();
    bool on() const { return step_ != Step::off; }
    bool running() const { return step_ != Step::off && step_ != Step::end; }
    bool held() const { return running() && paused_; }
    float done() const;
    Answer frame(ImDrawList* d, int hz);
    void work();

private:
    enum class Job { none, bright, dark, next };

    Answer finish(End how, std::string title, std::string line);
    Answer answer(int key);
    void watch(float dt);
    void turn(Step to);
    void ask(Job job);
    void show();
    void rest();
    void drawWalk(ImDrawList* d) const;
    void drawQuestion(ImDrawList* d) const;
    void drawEnd(ImDrawList* d);

    std::atomic<bool> armed_{false};
    std::atomic<Step> step_{Step::off};
    std::atomic<Job> job_{Job::none};
    Setup setup_;
    bool paused_ = false, fromMenu_ = false, showing_ = false, swapped_ = false, differs_ = false;
    float walked_ = 0.f, still_ = 0.f, away_ = 0.f, since_ = 0.f, shown_ = 0.f, time_ = 0.f, light_ = -1.f, power_ = 1.f, pace_ = 1.f / 60.f;
    int frames_ = 0, asked_ = 0, total_ = 0, chosen_ = 0, lights_ = 0;
    std::optional<ghost::Seek> seek_;
    ghost::Seek::Pair pair_;
    ghost::Fit fit_;
    std::string title_, line_, note_;
};
