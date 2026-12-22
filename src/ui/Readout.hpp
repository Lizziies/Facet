#pragma once

#include <imgui.h>
#include <json.hpp>

#include <atomic>
#include <initializer_list>
#include <string>
#include <vector>

// The look the number displays (FPS, CPS, Ping) share: a row like the Module List's, a dark bar with an accent edge on the
// side that faces the screen edge, or the text alone with the game's hard shadow.
namespace readout {

enum Style { Bar, Plain };
inline constexpr const char* styles[] = {"Bar", "Text only"};
inline constexpr const char* colors[] = {"White", "Accent", "Custom"};

// Like a cell in a spreadsheet: where the text sits in its box, where the display's name goes next to its number, and
// where a label beside a number sits on it. Saved as `align`, `labelAt` and `labelHeight`.
enum Align { Left, Centre, Right };
enum LabelAt { Before, After, Above, Below };
enum Height { Top, Middle, Bottom };
inline constexpr const char* aligns[] = {"Left", "Centre", "Right"};
inline constexpr const char* labelSpots[] = {"Before", "After", "Above", "Below"};
inline constexpr const char* heights[] = {"Top", "Middle", "Bottom"};

struct Layout {
    explicit Layout(int labelAt) : labelAt(labelAt), fallback(labelAt) {}
    std::atomic<int> align{Centre}, labelAt, height{Middle};
    const int fallback;

    void load(const nlohmann::json& settings);
    // the rows on the module's page; true when one changed, which is then in `settings`
    bool settings(nlohmann::json& settings, bool name, bool sideLabels);
};

struct Part {
    std::string text;
    // the widest text this part can show, so the box keeps its width while the number changes
    std::string widest;
    // a number in JetBrains Mono, or a quiet label
    bool number = true;
    ImU32 color = 0;
    // starts a new group, with more room before it
    bool split = false;
    // a divider such as the bar between two numbers, which stays in the middle of the row
    bool mark = false;
};

// Render-thread scratch space. Consume the row before starting the next one.
std::vector<Part>& beginParts(std::initializer_list<Part> initial = {});

struct Metrics {
    float rowH, value, label, padX, edge, gap;
};
// numMul and textMul scale the numbers and the labels separately; 1 is the regular size
Metrics metrics(float k, float numMul = 1.f, float textMul = 1.f);

// The box's size for the display's name (empty when it is hidden) and these parts; only their widest text counts.
// The name joins the first group, the parts before the first split.
ImVec2 rowSize(float k, const Layout& layout, const std::string& name, const std::vector<Part>& parts, float numMul = 1.f,
               float textMul = 1.f);
// the background of a box: the bar with its edge (flash brightens the edge), or nothing for plain text
void back(ImDrawList* d, ImVec2 a, ImVec2 b, float k, float alpha, Style style, bool right, float flash = 0.f,
          float numMul = 1.f, float textMul = 1.f);
// The name and the parts in a box `width` wide from `at`. Each group keeps the room its widest text takes and its text
// sits in it as the layout says, so the box never changes size while the numbers do.
void row(ImDrawList* d, ImVec2 at, float width, float k, float alpha, Style style, bool right, const Layout& layout,
         const std::string& name, const std::vector<Part>& parts, float numMul = 1.f, float textMul = 1.f);
// a display sits on the right half of the screen: its edge and text line up to the right
bool onRight(ImVec2 at, ImVec2 size);

// FPS, CPS and Ping sit in the top left corner in this order until they are moved, each under the ones above it that
// showed there last frame
enum Slot { FpsSlot, CpsSlot, PingSlot, SlotCount };
// top-left of the display in its slot
ImVec2 corner(Slot slot);
// the height the display took in its slot this frame, 0 when it did not show there; render thread
void took(Slot slot, float height);

}
