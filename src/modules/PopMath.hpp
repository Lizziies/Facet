#pragma once

namespace pop {

// elapsed ticks of the vanilla 40-tick animation (with the partial tick) mapped onto the shortened one;
// a result of 40 or more means the animation is already over
float remap(float elapsed, float duration);
// the game's orthographic rect (left, right, bottom, top) changed so the pop is scale times as big and moved by
// (x, y) in screen halves, around the point where its origin lands
void reshape(const float in[4], float out[4], float scale, float x, float y);
// the vanilla size curve, 0 to 1 at its peak, for t from 0 to 1
float curve(float t);

}
