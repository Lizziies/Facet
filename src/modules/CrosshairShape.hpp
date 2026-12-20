#pragma once

#include <cstdint>
#include <vector>

// The crosshair's shapes as distance fields in screen pixels, turned into rects of equal coverage. Plain maths
// without the game or a GPU, so tools/crosshairtest draws and checks every shape on its own.
namespace xhair {

// the first eleven keep their numbers from older configs
enum Shape {
    Cross, Dot, Circle, CrossDot, Tee, Heart, Square, Diamond, Triangle, Pixels, Picture,
    Ex, Star, Sparkle, Flower, Chevron, Brackets, Corners, Scope, Hexagon, Crystal, Moon, Arcs, Bow, Dots,
    ShapeCount
};

// drawn in this order, bottom to top
enum Layer { GlowLayer, EdgeLayer, FillLayer, OuterLayer, DotLayer, LayerCount };

// one crosshair, every length in screen pixels
struct Geometry {
    int shape = Cross;
    float thick = 2.f;
    // arms: length sideways and up and down, and the gap between the middle square and the arms
    float length = 7.f, lengthY = 7.f, gap = 3.f;
    // every other shape: half its width
    float size = 7.f;
    // the centre dot's diameter, 0 for none
    float dot = 0.f;
    bool squareDot = false;
    // 0 to 1: rounded ends and corners
    float round = 0.f;
    bool filled = false;
    bool smooth = true;
    // arms shown: 1 up, 2 right, 4 down, 8 left
    int arms = 15;
    // points of a star, petals, dots or arcs
    int count = 5;
    float sharp = 0.5f;
    float outerThick = 0.f, outerLength = 0.f, outerGap = 0.f;
    float edge = 0.f;
    float glow = 0.f, glowStrength = 0.f;
    float angle = 0.f;
    bool operator==(const Geometry&) const = default;
};

// a rect of pixels [x0, x1) x [y0, y1) around the pixel that holds the middle
struct Run {
    int16_t x0, x1, y0, y1;
    uint8_t layer, alpha;
};

// shapes that have a filled and a hollow version
bool closed(int shape);
// shapes built from arms around a middle square
bool armed(int shape);
// lengths on whole pixels where that keeps edges sharp, a centre dot as odd or even as the shape
Geometry snap(Geometry g);
// whether the snapped shape's middle sits on a pixel's centre (odd widths) or between pixels (even widths)
bool oddMiddle(const Geometry& g);
// the middle for a screen centre: between pixels or on the nearest pixel centre, at most half a pixel away
float pivot(float centre, bool odd);
// the rects of every layer in drawing order; the middle sits at (fx, fy) inside pixel (0, 0)
std::vector<Run> raster(const Geometry& g, float fx, float fy);

}
