#include "ClientInstance.hpp"
#include "Options.hpp"

#include <atomic>

namespace gameclient {

namespace {
std::atomic<uintptr_t> current{0};
}

void see(uintptr_t client) {
    if (!client) return;
    if (current.load(std::memory_order_relaxed) != client) {
        current.store(client, std::memory_order_release);
        gameopts::seeClient(client);
    }
}

uintptr_t get() { return current.load(std::memory_order_acquire); }

void clear() { current.store(0, std::memory_order_release); }

}
