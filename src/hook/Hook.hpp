#pragma once

#include <initializer_list>
#include <string>
#include <vector>

namespace hook {

bool init();
void shutdown();

bool create(const char* name, void* target, void* detour, void** original);

template <class T>
bool create(const char* name, void* target, T* detour, T** original) {
    return create(name, target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
}

// create and enable one hook; a hook that can't be enabled is removed again, so it never runs behind a grey module
bool install(const char* name, void* target, void* detour, void** original);

template <class T>
bool install(const char* name, void* target, T* detour, T** original) {
    return install(name, target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
}

struct Spec {
    const char* name;
    void* target;
    void* detour;
    void** original;
};

template <class T>
Spec spec(const char* name, void* target, T* detour, T** original) {
    return {name, target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original)};
}

// several hooks behind one thread freeze instead of one each; returns how many are in
int installAll(std::initializer_list<Spec> specs);
int installAll(const std::vector<Spec>& specs);

void remove(void* target);

bool enableAll();
void disableAll();

struct Record {
    std::string name;
    void* target = nullptr;
    bool in = false;
    // MinHook's status when the hook could not be made or enabled, "removed" when it was taken out again
    std::string error;
};
// every hook Facet tried to make, in order
std::vector<Record> records();

// Every detour holds one for its whole run, the call to the original included, so unload can wait until no
// thread is inside Facet before the dll goes away.
struct Active {
    Active();
    ~Active();
};
bool drain(unsigned timeoutMs);

void* vfunc(void* object, int index);
void* exported(const wchar_t* module, const char* name);

}
