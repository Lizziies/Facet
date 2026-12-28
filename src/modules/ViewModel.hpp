#pragma once

#include "Module.hpp"
#include "game/RenderHooks.hpp"

class ViewModel : public Module {
public:
    ViewModel();
    bool available() const override;
    void onEnable() override;
    void onDisable() override;
    void readSettings() override;
    void drawSettings() override;
    void preview() override;

private:
    enum Part { Item, Bare, Offhand, Third };

    void sync();
    void save();
    bool settingsOf(Part part);
    bool bareSettings();
    bool offhandSettings();
    bool thirdSettings();
    hands::Hold& holdOf(Part part);

    renderhooks::ViewModelCfg cfg_;
    int itemFov_ = 70;
    int page_ = Item;
};
