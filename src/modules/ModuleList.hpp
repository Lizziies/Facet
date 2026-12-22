#pragma once

#include "Module.hpp"
#include "ui/Hud.hpp"

#include <atomic>
#include <string>
#include <vector>

class ModuleList : public Module {
public:
    ModuleList();
    bool draws() const override { return place_.visible(); }
    void onFrame(ImDrawList* draw) override;
    void drawSettings() override;
    void readSettings() override;

private:
    struct Row {
        const Module* module;
        float width;
    };

    bool listed(const Module* m) const;
    std::vector<Row> rows(float k) const;
    static int rowsShown(const std::vector<Row>& list);
    ImVec2 measure(float k, const std::vector<Row>& list) const;
    ImVec2 spot(ImVec2 size) const;
    void paint(ImDrawList* d, ImVec2 at, float k, float alpha, bool live, const std::vector<Row>& list);

    std::atomic<bool> mark_{true};
    std::atomic<bool> helpers_{false};
    std::atomic<int> order_{0};
    // how far each module's row has slid in, by its place in the module list
    std::vector<float> shown_;
    hud::Place place_{70, 160, hud::HasText};
};
