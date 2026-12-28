#pragma once

#include "Module.hpp"
#include "game/TorchMove.hpp"

#include <atomic>

class OffhandTorch : public Module {
public:
    OffhandTorch();
    ~OffhandTorch() override;
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void onFrame(ImDrawList*) override;
    bool draws() const override;
    void work() override;
    void drawSettings() override;
    int holdKey() const override { return key_; }

private:
    void sync();
    void press();
    void applied() override { sync(); }

    std::atomic<int> key_{'G'}, first_{0}, room_{1};
    std::atomic<bool> search_{true}, cards_{true}, locked_{false};
    std::atomic<torches::Done> done_{torches::Done::nothing};
};
