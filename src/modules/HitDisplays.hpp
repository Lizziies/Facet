#pragma once

#include "Module.hpp"
#include "game/Hits.hpp"
#include "ui/Hud.hpp"
#include "ui/Readout.hpp"
#include "ui/Theme.hpp"

#include <atomic>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

// What Reach, Combo and Hit Ping share: a number display that lights up with every hit and can leave between fights.
class HitDisplay : public Module {
public:
    bool available() const override;
    bool draws() const override;
    void onEnable() override;
    void onDisable() override;
    void onFrame(ImDrawList* draw) override;
    void drawText() override;
    void drawSettings() override;
    void drawRare() override;
    void readSettings() override;

protected:
    HitDisplay(std::string name, std::string about, const char* label, readout::Slot slot);

    // the parts with their widest text, and the text for these numbers when there are some
    virtual void parts(std::vector<readout::Part>& out, const hits::Numbers* n) const = 0;
    // the numbers the menu shows as a sample
    virtual hits::Numbers sample() const = 0;
    // when the number changed last, to light the edge up and to leave between fights
    virtual unsigned long long changedAt(const hits::Numbers& n) const = 0;
    virtual bool wanted(const hits::Numbers&) const { return true; }
    virtual bool canHide() const { return fightOnly_.load(std::memory_order_relaxed); }
    bool fightOnly() const { return fightOnly_.load(std::memory_order_relaxed); }
    virtual void readOwn() {}
    virtual void ownSettings() = 0;
    virtual void valueSettings() {}
    virtual void unitSettings() {}
    virtual void rareSettings() {}
    virtual const char* byValue() const = 0;

    ImU32 shade(ImU32 value) const;
    void unitRow(std::initializer_list<std::pair<const char*, bool>> words);

    hud::Place place_{60, 200, hud::HasBoth, look::Boxes | look::Rows};

private:
    ImVec2 measure(const readout::Sheet& s) const;
    void paint(ImDrawList* d, const readout::Sheet& s, ImVec2 at, ImVec2 size, float alpha, const hits::Numbers& n) const;

    const char* label_;
    const readout::Slot slot_;
    std::atomic<int> color_{0};
    std::atomic<bool> named_{true}, flash_{true}, fightOnly_{false}, mobs_{true};
    std::atomic<int> flashMs_{350}, stay_{6};
    theme::Own own_;
    readout::Layout layout_;

    unsigned long long seen_ = 0;
    uint32_t seenSeq_ = ~0u;
    float lit_ = 0.f, shown_ = 0.f;
};

class ReachDisplay : public HitDisplay {
public:
    ReachDisplay();

private:
    void parts(std::vector<readout::Part>& out, const hits::Numbers* n) const override;
    hits::Numbers sample() const override;
    unsigned long long changedAt(const hits::Numbers& n) const override { return n.swungAt; }
    void readOwn() override;
    void rareSettings() override;
    void ownSettings() override;
    void valueSettings() override;
    const char* byValue() const override { return "By distance"; }

    std::atomic<int> digits_{1};
    std::atomic<float> good_{2.6f};
    std::atomic<bool> average_{false}, best_{false};
};

class ComboDisplay : public HitDisplay {
public:
    ComboDisplay();
    void onEnable() override;

private:
    void parts(std::vector<readout::Part>& out, const hits::Numbers* n) const override;
    hits::Numbers sample() const override;
    unsigned long long changedAt(const hits::Numbers& n) const override { return n.landedAt; }
    bool wanted(const hits::Numbers& n) const override { return n.combo >= from_; }
    bool canHide() const override { return fightOnly() || from_.load(std::memory_order_relaxed) > 0; }
    void readOwn() override;
    void rareSettings() override;
    void ownSettings() override;
    const char* byValue() const override { return "By length"; }
    void applied() override { sync(); }
    void sync();

    std::atomic<bool> endWhenHurt_{true}, best_{false};
    std::atomic<int> pause_{3}, from_{0};
};

class HitPingDisplay : public HitDisplay {
public:
    HitPingDisplay();

private:
    void parts(std::vector<readout::Part>& out, const hits::Numbers* n) const override;
    hits::Numbers sample() const override;
    unsigned long long changedAt(const hits::Numbers& n) const override { return n.timedAt; }
    void readOwn() override;
    void ownSettings() override;
    void valueSettings() override;
    void unitSettings() override;
    const char* byValue() const override { return "By ping"; }

    std::atomic<bool> average_{true};
    std::atomic<int> good_{100};
};
