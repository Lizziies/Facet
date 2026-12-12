#pragma once

namespace alloc {

// gives the game's allocator a longer purge delay, so freed memory is reused instead of decommitted and faulted
// back in; restore puts the game's own value back
void tune();
void restore();

}
