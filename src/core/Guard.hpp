#pragma once

#include <exception>
#include <type_traits>

namespace guard {

bool run(const char* where, void (*fn)(void*), void* ctx);
void report(const char* where, const char* what);

void installNet();
void removeNet();
bool trapping();

// QueryPerformanceCounter ticks spent inside guarded hook bodies on every thread, nested calls counted once
unsigned long long spentTicks();

// For Facet's own threads (the sound thread): faults are caught the same way, but the time is not Facet's share of
// a frame.
struct Untimed {
    Untimed();
    ~Untimed();
    Untimed(const Untimed&) = delete;
    Untimed& operator=(const Untimed&) = delete;
};

// Every hook body goes through here: a fault inside Facet is logged and the game carries on.
template <class F>
bool call(const char* where, F&& f) {
    struct Box {
        std::remove_reference_t<F>* f;
        const char* where;
    } box{&f, where};
    return run(where, [](void* p) {
        auto* b = static_cast<Box*>(p);
        try {
            (*b->f)();
        } catch (const std::exception& e) {
            report(b->where, e.what());
        } catch (...) {
            report(b->where, "unknown exception");
        }
    }, &box);
}

}
