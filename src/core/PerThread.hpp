#pragma once

// A thread_local with a destructor makes MinGW's runtime hold a reference on the dll until that thread ends, so one
// drawn HUD display kept Facet in the game after an unload. These stay behind instead, a few bytes per thread.
template <class T, class Tag>
T& perThread() {
    static thread_local T* own = nullptr;
    if (!own) own = new T;
    return *own;
}
