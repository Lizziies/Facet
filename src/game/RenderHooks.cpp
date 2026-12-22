#include "RenderHooks.hpp"
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include "DroppedItems.hpp"
#include "Ecs.hpp"
#include "Equipment.hpp"
#include "Memory.hpp"
#include "Options.hpp"
#include "World.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "hook/Hook.hpp"
#include "hook/Input.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

namespace renderhooks {

namespace {

void rainbowRgb(float& r, float& g, float& b, float speed = 1.f) {
    double period = 4000.0 / double(std::clamp(speed, 0.1f, 5.f));
    float h = float(std::fmod(double(GetTickCount64()), period) / period) * 6.f;
    float x = 1.f - std::fabs(std::fmod(h, 2.f) - 1.f);
    r = g = b = 0.f;
    switch (int(h)) {
    case 0: r = 1.f; g = x; break;
    case 1: r = x; g = 1.f; break;
    case 2: g = 1.f; b = x; break;
    case 3: g = x; b = 1.f; break;
    case 4: r = x; b = 1.f; break;
    default: r = 1.f; b = x; break;
    }
}

// Local player identity updated at 20 Hz on the game thread (used by ViewModel, BlockHit, HurtColor, ItemPhysics)
std::atomic<uintptr_t> localPlayerPtr{0};
std::atomic<uint32_t> localPlayerId{0};
std::atomic<bool> localHurtNow{false};
std::atomic<bool> enemyHurtNow{false};

int offActorReg = -1, offActorId = -1, offStackItem = 8;
int cameraAt = 0xA8, cameraPosAt = 0x20, itemBlockSlot = -1;
int packedOffset = -1;
int strideHurtTime = 4;
int strideRenderPos = 12;

constexpr uint32_t hashMobHurtTime = ecs::typeHash("MobHurtTimeComponent");
constexpr uint32_t hashRenderPos = ecs::typeHash("RenderPositionComponent");
constexpr uint32_t hashOnGround = ecs::typeHash("OnGroundFlagComponent");
constexpr uint32_t hashItemActor = ecs::typeHash("ItemActorFlagComponent");

// --- GPU Uniforms: Glint Color & Hurt Color ---
// Proven FNV1a-64 hashes on Minecraft.Windows.exe 1.26.71.1:
//   "OverlayColor" -> 0x68CDB279F1BE6B02
//   "GlintColor"   -> 0x71AC3C48991AFD1E
constexpr uint64_t hashOverlayColor = 0x68CDB279F1BE6B02ULL;
constexpr uint64_t hashGlintColor = 0x71AC3C48991AFD1EULL;

struct Vec4Span {
    const float* ptr;
    size_t count;
};

using UniformSetFn = void (*)(uintptr_t ubo, uint16_t* outSlot, const uint64_t* nameHash, const Vec4Span* data);
using SubmitBatchedFn = void (*)(uintptr_t a1, uintptr_t a2, uintptr_t frameData, uintptr_t a4, uintptr_t a5,
                                 uintptr_t a6, uintptr_t a7, uintptr_t a8);

UniformSetFn oUniformSet = nullptr;
SubmitBatchedFn oSubmitBatched = nullptr;
bool uniformReady = false;
bool batchedReady = false;

int offBatchGroupCounts = -1, offBatchGroupNum = -1, offBatchOverlayColors = -1;
int offBatchEntries = -1, offBatchEntryStride = -1, offBatchEntryOverlayFlag = -1;

std::mutex hurtLock;
HurtColorCfg hurtCfg{};
std::atomic<bool> hurtOn{false};
std::atomic<int> hurtTarget{0}; // 0=all, 1=enemies, 2=self
std::atomic<bool> hurtReported{false};

std::mutex glintLock;
GlintCfg glintCfg{};
std::atomic<bool> glintOn{false};
std::atomic<bool> glintReported{false};

bool isVanillaHurtColor(const float c[4]) {
    return std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]) && std::isfinite(c[3]) &&
           c[0] > 0.90f && c[1] < 0.06f && c[2] < 0.06f && c[3] > 0.05f && c[3] < 0.99f;
}

bool shouldTintHurt(bool isBatched) {
    int mode = hurtTarget.load(std::memory_order_relaxed);
    if (mode == 0) return true; // All
    bool selfHurt = localHurtNow.load(std::memory_order_relaxed);
    bool otherHurt = enemyHurtNow.load(std::memory_order_relaxed);
    int persp = gameopts::effectivePerspective();
    if (mode == 1) {
        // Enemies only: in first person the local body isn't drawn in world passes; in third person skip if only self is hurt.
        if (persp == 0) return true;
        return otherHurt || !selfHurt;
    }
    // mode == 2: Only me
    if (!selfHurt) return false;
    if (isBatched && otherHurt && persp == 0) return false;
    return true;
}

void buildHurtColor(float (&out)[4]) {
    HurtColorCfg c;
    {
        std::scoped_lock g(hurtLock);
        c = hurtCfg;
    }
    out[0] = c.r;
    out[1] = c.g;
    out[2] = c.b;
    out[3] = c.a;
    if (c.rainbow) rainbowRgb(out[0], out[1], out[2]);
}

void uniformSetDetour(uintptr_t ubo, uint16_t* outSlot, const uint64_t* nameHash, const Vec4Span* data) {
    hook::Active hold;
    const bool gOn = glintOn.load(std::memory_order_relaxed);
    const bool hOn = hurtOn.load(std::memory_order_relaxed);
    if ((!gOn && !hOn) || !nameHash || !data) return oUniformSet(ubo, outSlot, nameHash, data);

    uint64_t h = 0;
    if (!mem::read(uintptr_t(nameHash), h)) return oUniformSet(ubo, outSlot, nameHash, data);

    if (gOn && h == hashGlintColor) {
        alignas(16) float col[4]{};
        bool replaced = false;
        guard::call("glint uniform", [&] {
            GlintCfg c;
            {
                std::scoped_lock g(glintLock);
                c = glintCfg;
            }
            if (!c.enabled) return;
            col[0] = c.r;
            col[1] = c.g;
            col[2] = c.b;
            col[3] = std::clamp(c.a, 0.f, 1.f);
            if (c.rainbow) rainbowRgb(col[0], col[1], col[2], c.rainbowSpeed);
            float mult = c.strength * col[3];
            if (c.pulse) {
                double t = double(GetTickCount64()) * 0.003 * double(std::clamp(c.pulseSpeed, 0.25f, 3.f));
                mult *= 0.45f + 0.55f * (0.5f + 0.5f * float(std::sin(t)));
            }
            col[0] *= mult;
            col[1] *= mult;
            col[2] *= mult;
            replaced = true;
        });
        if (replaced) {
            Vec4Span custom{col, 1};
            oUniformSet(ubo, outSlot, nameHash, &custom);
            if (!glintReported.load(std::memory_order_relaxed) && !glintReported.exchange(true))
                logger::info("glint color: applied custom glint uniform");
            return;
        }
    }

    if (hOn && h == hashOverlayColor) {
        alignas(16) float col[4]{};
        bool replaced = false;
        guard::call("hurt uniform", [&] {
            Vec4Span sp{};
            if (!mem::read(uintptr_t(data), sp) || !sp.ptr || sp.count != 1) return;
            float cur[4]{};
            if (!mem::read(uintptr_t(sp.ptr), cur) || !isVanillaHurtColor(cur)) return;
            if (!shouldTintHurt(false)) return;
            buildHurtColor(col);
            replaced = true;
        });
        if (replaced) {
            Vec4Span custom{col, 1};
            oUniformSet(ubo, outSlot, nameHash, &custom);
            if (!hurtReported.load(std::memory_order_relaxed) && !hurtReported.exchange(true))
                logger::info("hurt color: applied custom hurt overlay");
            return;
        }
    }

    oUniformSet(ubo, outSlot, nameHash, data);
}

void submitBatchedDetour(uintptr_t a1, uintptr_t a2, uintptr_t frameData, uintptr_t a4, uintptr_t a5, uintptr_t a6,
                         uintptr_t a7, uintptr_t a8) {
    hook::Active hold;
    if (!frameData || !hurtOn.load(std::memory_order_relaxed) || !shouldTintHurt(true))
        return oSubmitBatched(a1, a2, frameData, a4, a5, a6, a7, a8);

    struct Saved {
        uintptr_t addr;
        float col[4];
    };
    Saved saved[64];
    int savedCount = 0;

    guard::call("hurt batched", [&] {
        uintptr_t groupCounts = mem::pointer(frameData + uintptr_t(offBatchGroupCounts));
        size_t numGroups = mem::get<size_t>(frameData + uintptr_t(offBatchGroupNum), 0);
        uintptr_t overlayPtr = mem::pointer(frameData + uintptr_t(offBatchOverlayColors));
        uintptr_t entriesPtr = mem::pointer(frameData + uintptr_t(offBatchEntries));
        if (!groupCounts || !overlayPtr || !entriesPtr || !numGroups || numGroups > 256) return;

        size_t totalEntries = 0;
        for (size_t g = 0; g < numGroups; g++) {
            totalEntries += mem::get<uint16_t>(groupCounts + g * 2, 0);
            if (totalEntries > 4096) {
                totalEntries = 4096;
                break;
            }
        }
        if (!totalEntries) return;

        size_t overlayCount = 0;
        for (size_t i = 0; i < totalEntries; i++) {
            uint8_t flag = mem::get<uint8_t>(entriesPtr + i * uintptr_t(offBatchEntryStride) + uintptr_t(offBatchEntryOverlayFlag), 0);
            if (flag == 1) {
                overlayCount++;
                if (overlayCount >= 512) break;
            }
        }
        if (!overlayCount) return;

        float custom[4]{};
        bool built = false;
        for (size_t j = 0; j < overlayCount && savedCount < int(std::size(saved)); j++) {
            uintptr_t addr = overlayPtr + j * 16;
            float cur[4]{};
            if (!mem::read(addr, cur) || !isVanillaHurtColor(cur)) continue;
            if (!built) {
                buildHurtColor(custom);
                built = true;
            }
            saved[savedCount].addr = addr;
            std::memcpy(saved[savedCount].col, cur, sizeof(cur));
            if (mem::writeLive(addr, custom)) savedCount++;
        }
    });

    oSubmitBatched(a1, a2, frameData, a4, a5, a6, a7, a8);

    if (savedCount > 0) {
        guard::call("hurt batched restore", [&] {
            for (int i = 0; i < savedCount; i++) mem::writeLive(saved[i].addr, saved[i].col);
        });
        if (!hurtReported.load(std::memory_order_relaxed) && !hurtReported.exchange(true))
            logger::info("hurt color: applied custom hurt overlay");
    }
}

// --- Shared WorldMatrix stack helper (verified 1.26.71.1) ---
int screenAt = -1, transformAt = -1, worldAt = -1, dirtyAt = -1, screenColorAt = -1;

struct WorldMatrix {
    uintptr_t owner{}, address{};
    float saved[16]{};

    uintptr_t top() const {
        struct Map {
            uintptr_t table, capacity, head, size;
        } map{};
        if (!mem::read(owner + uintptr_t(worldAt) + sizeof(uintptr_t), map) || !map.table || !map.size ||
            map.capacity > 4096 || map.size > map.capacity || (map.capacity & (map.capacity - 1)))
            return 0;
        auto slot = (map.head + map.size - 1) & (map.capacity - 1);
        return mem::pointer(map.table + slot * sizeof(uintptr_t));
    }

    bool captureScreen(uintptr_t screen) {
        if (!screen || transformAt < 0 || worldAt < 0 || dirtyAt < 0) return false;
        if (!(owner = mem::pointer(screen + uintptr_t(transformAt)))) return false;
        address = top();
        if (!address || !mem::read(address, saved)) return false;
        for (float x : saved)
            if (!std::isfinite(x)) return false;
        return std::fabs(saved[15] - 1.f) < 0.001f && std::fabs(saved[3]) < 0.001f && std::fabs(saved[7]) < 0.001f &&
               std::fabs(saved[11]) < 0.001f;
    }

    bool captureActor(uintptr_t actorCtx) {
        if (!actorCtx || screenAt < 0) return false;
        return captureScreen(mem::pointer(actorCtx + uintptr_t(screenAt)));
    }

    bool set(const float (&value)[16]) {
        return mem::writeLive(owner + uintptr_t(dirtyAt), uint8_t(1)) && mem::writeLive(address, value);
    }

    void restore() {
        if (top() == address) set(saved);
    }
};

void mulMat4(float (&out)[16], const float a[16], const float b[16]) {
    float r[16]{};
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++)
            r[c * 4 + row] = a[0 * 4 + row] * b[c * 4 + 0] + a[1 * 4 + row] * b[c * 4 + 1] +
                             a[2 * 4 + row] * b[c * 4 + 2] + a[3 * 4 + row] * b[c * 4 + 3];
    std::memcpy(out, r, sizeof(r));
}

void translateMat(float (&m)[16], float tx, float ty, float tz) {
    if (std::fabs(tx) < 1e-5f && std::fabs(ty) < 1e-5f && std::fabs(tz) < 1e-5f) return;
    float t[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, tx, ty, tz, 1};
    mulMat4(m, m, t);
}

void rotateXMat(float (&m)[16], float deg) {
    if (std::fabs(deg) < 0.01f) return;
    constexpr float d2r = 0.0174532925f;
    float c = std::cos(deg * d2r), s = std::sin(deg * d2r);
    float r[16] = {1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, 0, 1};
    mulMat4(m, m, r);
}

void rotateYMat(float (&m)[16], float deg) {
    if (std::fabs(deg) < 0.01f) return;
    constexpr float d2r = 0.0174532925f;
    float c = std::cos(deg * d2r), s = std::sin(deg * d2r);
    float r[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
    mulMat4(m, m, r);
}

void rotateZMat(float (&m)[16], float deg) {
    if (std::fabs(deg) < 0.01f) return;
    constexpr float d2r = 0.0174532925f;
    float c = std::cos(deg * d2r), s = std::sin(deg * d2r);
    float r[16] = {c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    mulMat4(m, m, r);
}

void scaleMat(float (&m)[16], float sc) {
    if (std::fabs(sc - 1.f) < 0.001f) return;
    float s[16] = {sc, 0, 0, 0, 0, sc, 0, 0, 0, 0, sc, 0, 0, 0, 0, 1};
    mulMat4(m, m, s);
}

// --- Fire Height (verified 1.26.71.1: LevelRendererPlayer::renderBlockOverlays +0x5CBC180 -> drawBlockOverlayMesh +0x5CB9970) ---
// Inside renderBlockOverlays, three overlays call drawBlockOverlayMesh:
//   portal (a6=0, a7=0), minecraft:fire right after Actor::isOnFire() (a6=0, a7=1), inside-block/powder_snow (a6=1, a7=0).
// Gate on the exact verified fire call, independent of which path entered the parent.
uintptr_t fireReturn = 0;
int overlayContextAt = -1;
std::atomic<ULONGLONG> lastFireDraw{0};
using DrawBlockOverlayMeshFn = void (*)(uintptr_t screenCtxPlus10, uintptr_t mesh, uintptr_t materialPtr,
                                        uintptr_t texturePtr, uintptr_t a5, uint8_t a6, uint8_t a7);

DrawBlockOverlayMeshFn oDrawBlockOverlayMesh = nullptr;
bool fireReady = false;
std::mutex fireLock;
FireCfg fireCfg{};
std::atomic<bool> fireOn{false};
std::atomic<bool> fireReported{false};
void drawBlockOverlayMeshDetour(uintptr_t screenCtxPlus10, uintptr_t mesh, uintptr_t materialPtr, uintptr_t texturePtr,
                                uintptr_t a5, uint8_t a6, uint8_t a7) {
    hook::Active hold;
    if (!fireOn.load(std::memory_order_acquire) || a6 != 0 || a7 != 1)
        return oDrawBlockOverlayMesh(screenCtxPlus10, mesh, materialPtr, texturePtr, a5, a6, a7);
#ifdef _MSC_VER
    const auto caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
#else
    const auto caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
#endif
    if (caller != fireReturn || screenCtxPlus10 <= uintptr_t(overlayContextAt))
        return oDrawBlockOverlayMesh(screenCtxPlus10, mesh, materialPtr, texturePtr, a5, a6, a7);
    const uintptr_t sc = screenCtxPlus10 - uintptr_t(overlayContextAt);
    lastFireDraw.store(GetTickCount64(), std::memory_order_relaxed);

    FireCfg c;
    {
        std::scoped_lock g(fireLock);
        c = fireCfg;
    }
    if (!c.enabled) return oDrawBlockOverlayMesh(screenCtxPlus10, mesh, materialPtr, texturePtr, a5, a6, a7);

    if (c.hide) {
        // drawBlockOverlayMesh takes materialPtr by value (shared_ptr) and decrements its refcount on exit.
        // Zeroing the raw pointer slot triggers its native early-out path (+0x5CB99BE -> +0x5CB9F8F) with zero
        // GPU draw and exact shared_ptr cleanup.
        bool hidden = false;
        guard::call("fire hide", [&] {
            if (materialPtr && mem::pointer(materialPtr)) hidden = mem::writeLive(materialPtr, uintptr_t(0));
        });
        oDrawBlockOverlayMesh(screenCtxPlus10, mesh, materialPtr, texturePtr, a5, a6, a7);
        if (hidden && !fireReported.exchange(true)) logger::info("fire height: applied first-person fire overlay");
        return;
    }

    WorldMatrix world;
    bool modMat = false;
    uintptr_t colorPtr = 0;
    float prevCol[4]{1.f, 1.f, 1.f, 0.9f};
    bool modCol = false;

    guard::call("fire transform", [&] {
        if (world.captureScreen(sc)) {
            float mod[16];
            std::memcpy(mod, world.saved, sizeof(mod));
            translateMat(mod, 0.f, std::clamp(c.offsetY, -0.7f, 0.2f), 0.f);
            float sy = std::clamp(c.scale, 0.2f, 1.2f);
            for (int i = 0; i < 4; i++) mod[4 + i] *= sy;
            modMat = world.set(mod);
        }
        if (screenColorAt >= 0) {
            colorPtr = mem::pointer(sc + uintptr_t(screenColorAt));
            if (colorPtr && mem::read(colorPtr, prevCol)) {
                float col[4] = {
                    c.customColor ? std::clamp(c.r, 0.f, 1.f) : prevCol[0],
                    c.customColor ? std::clamp(c.g, 0.f, 1.f) : prevCol[1],
                    c.customColor ? std::clamp(c.b, 0.f, 1.f) : prevCol[2],
                    std::clamp(c.opacity, 0.15f, 1.f),
                };
                if (mem::writeLive(colorPtr, col)) {
                    mem::writeLive(colorPtr + 0x10, uint8_t(1));
                    modCol = true;
                }
            }
        }
    });

    oDrawBlockOverlayMesh(screenCtxPlus10, mesh, materialPtr, texturePtr, a5, a6, a7);

    if (!modMat) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) logger::warn("fire height: draw identified but transform unavailable");
    }
    if (modMat || modCol) {
        guard::call("fire restore", [&] {
            if (modMat) world.restore();
            if (modCol && colorPtr) {
                mem::writeLive(colorPtr, prevCol);
                mem::writeLive(colorPtr + 0x10, uint8_t(1));
            }
        });
        if (modMat && !fireReported.load(std::memory_order_relaxed) && !fireReported.exchange(true))
            logger::info("fire height: applied first-person fire overlay");
    }
}

// --- View Model, 1.7 Block Hit & Item Physics (ItemInHandRenderer::renderItem +0x5CCA230 & ItemRenderer::renderItemGroup +0x5F137B0) ---
using RenderItemFn = void (*)(uintptr_t self, uintptr_t actorCtx, uintptr_t actor, uintptr_t itemStack, uint8_t a5,
                              uint8_t a6, uint8_t a7, uint8_t a8);
using RenderItemGroupFn = void (*)(uintptr_t self, uintptr_t actorCtx, uintptr_t itemActor, int count, float scale,
                                   float partialTick, uintptr_t a7);

RenderItemFn oRenderItem = nullptr;
RenderItemGroupFn oRenderItemGroup = nullptr;
bool handReady = false;
bool itemPhysicsReady = false;

std::mutex handLock;
ViewModelCfg vmCfg{};
BlockHitCfg bhCfg{};
std::atomic<bool> vmOn{false};
std::atomic<bool> bhOn{false};
std::atomic<bool> physOn{false};
std::atomic<float> physSpin{1.f};
dropped::Style physStyle{};

// Crosshair suppression while the block-hit pose is held. Lock free because the HUD reads it every frame.
std::atomic<bool> bhHideCrosshair{false};
std::atomic<ULONGLONG> bhHideAtMs{0};

std::atomic<bool> vmReported{false};
std::atomic<bool> bhReported{false};
std::atomic<bool> physReported{false};

// the dropped item renderItemGroup draws right now, copy by copy
struct Group {
    uintptr_t actor = 0;
    float unit = 0.f;     // the scale the game chose: 0.3 for an icon, 0.25 or 0.5 for a block
    int copy = 0;
    float first[3]{};     // where the first copy is, the others are scattered round it
    float position[3]{};  // the entity's own position in the world
    bool known = false;
};
thread_local Group tlsGroup;

// Looked up once per frame instead of per item: the component pools and the frame's length.
struct PhysFrame {
    uint32_t stamp = 0;
    long long clock = 0;
    float dt = 0.f;
    uintptr_t registry = 0;
    uintptr_t groundPool = 0, positionPool = 0;
    float camera[3]{};    // what the game takes off every position it draws
    bool hasCamera = false;
};
std::mutex physLock;
dropped::Poses physPoses;
PhysFrame physFrame;
ecs::Layout physLayout{-1, -1, -1, -1, -1, -1};
double physTickSeconds = 0.0;

// A block can be drawn as an icon, a torch for example. renderItem asks the item itself and puts that icon lower.
bool drawsLow(uintptr_t itemStack) {
    const uintptr_t item = itemBlockSlot >= 0 ? mem::pointer(mem::pointer(itemStack + uintptr_t(offStackItem))) : 0;
    const uintptr_t table = item ? mem::pointer(item) : 0;
    const uintptr_t get = table ? mem::pointer(table + uintptr_t(itemBlockSlot) * 8) : 0;
    return mem::inImage(get) && reinterpret_cast<uintptr_t (*)(uintptr_t)>(get)(item) != 0;
}

// Whether the item's position and the camera the game subtracted from it fit the matrix the game made of them.
bool fits(const float (&place)[3], const float (&drawn)[3]) {
    return std::fabs(place[0] - drawn[0]) < 0.1f && std::fabs(place[2] - drawn[2]) < 0.1f &&
           drawn[1] - place[1] > -0.1f && drawn[1] - place[1] < 1.f;
}

// The matrix this copy of a dropped item is drawn with. The game's own is Translate(position + bobbing) * RotateY(spin)
// * Scale * Translate(scatter); Item Physics keeps the place, the size and the scatter to the sides.
void layDropped(uintptr_t actorCtx, uintptr_t actor, uintptr_t itemStack, const float (&game)[16], float (&out)[16]) {
    const uint32_t id = mem::get<uint32_t>(actor + uintptr_t(offActorId), 0);
    const uintptr_t reg = mem::pointer(actor + uintptr_t(offActorReg));
    const uint32_t stamp = mem::frameStamp.load(std::memory_order_relaxed);
    Group& group = tlsGroup;
    const int copy = group.copy++;
    const float unit = std::sqrt(game[0] * game[0] + game[1] * game[1] + game[2] * game[2]);

    std::scoped_lock g(physLock);
    PhysFrame& f = physFrame;
    if (f.stamp != stamp) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        f.dt = f.clock ? float(double(now.QuadPart - f.clock) * physTickSeconds) : 0.f;
        f.clock = now.QuadPart;
        const uintptr_t view = mem::pointer(actorCtx + uintptr_t(cameraAt));
        f.hasCamera = view && mem::read(view + uintptr_t(cameraPosAt), f.camera);
    }
    if (f.stamp != stamp || f.registry != reg) {
        f.stamp = stamp;
        f.registry = reg;
        f.groundPool = ecs::pool(physLayout, reg, hashOnGround);
        f.positionPool = ecs::pool(physLayout, reg, hashRenderPos);
    }
    if (!copy) {
        std::memcpy(group.first, game + 12, sizeof(group.first));
        const uintptr_t at = ecs::component(physLayout, f.positionPool, id, strideRenderPos);
        group.known = at && mem::read(at, group.position) && std::isfinite(group.position[1]);
    }
    dropped::Pose& pose = physPoses.step(
        id, stamp, f.dt, physSpin.load(std::memory_order_relaxed),
        [&](dropped::Sight& s) {
            // nothing to read means no way to tell a landing: such an item lies flat instead of tumbling for ever
            s.onGround = f.groundPool ? ecs::contains(physLayout, f.groundPool, id) : !f.positionPool;
            s.hasHeight = !s.onGround && group.known;
            s.height = group.position[1];
        },
        physStyle);
    if (!pose.mesh) {
        const bool icon = std::fabs(group.unit - 0.3f) < 0.02f; // a block has 0.25 or 0.5
        pose.mesh = !icon ? &dropped::cube : drawsLow(itemStack) ? &dropped::blockIcon : &dropped::icon;
    }
    const dropped::Mesh& mesh = *pose.mesh;

    const float middle = &mesh == &dropped::icon ? 0.1f : 0.3f; // of the game's bobbing, which lifts blocks 0.2 more
    const float tilted = std::max({std::fabs(game[1]), std::fabs(game[4]), std::fabs(game[6]), std::fabs(game[9])});
    static std::atomic<bool> placed{false}, guessed{false}, inside{false};
    float off[3];
    if (tilted > 0.01f * unit) { // something turned the item already, so the pose goes inside of that
        float frame[16], local[16];
        for (int i = 0; i < 16; i++) frame[i] = i < 12 ? game[i] / unit : game[i];
        dropped::apart(pose, mesh, physStyle, unit, {0.f, 0.f}, copy, off);
        dropped::lay(pose, mesh, physStyle, unit, {0.f, -middle, 0.f}, off, local);
        physPoses.drew(id, stamp, unit, off);
        mulMat4(out, frame, local);
        logger::once(inside, "item physics: an item is drawn tilted by the game, its spin stays");
        return;
    }
    float place[3]{};
    for (int i = 0; i < 3; i++) place[i] = group.position[i] - f.camera[i];
    if (group.known && f.hasCamera && fits(place, group.first)) {
        logger::once(placed, "item physics: items lie at their own position, without the game's bobbing");
    } else {
        place[1] = group.first[1] - middle;
        logger::once(guessed, "item physics: an item's position does not fit where it is drawn, it keeps bobbing");
    }
    place[0] = group.first[0];
    place[2] = group.first[2];
    const float c = game[0] / unit, s = -game[2] / unit; // the game's spin, taken back out of the scatter
    const float dx = game[12] - group.first[0], dz = game[14] - group.first[2];
    dropped::apart(pose, mesh, physStyle, unit, {c * dx - s * dz, s * dx + c * dz}, copy, off);
    dropped::lay(pose, mesh, physStyle, unit, place, off, out);
    physPoses.drew(id, stamp, unit, off);
}

bool isSwordStack(uintptr_t itemStack) {
    if (!itemStack || offStackItem < 0) return false;
    uintptr_t it = mem::pointer(mem::pointer(itemStack + uintptr_t(offStackItem)));
    if (!it) return false;
    // Fast 1-entry thread-local pointer cache so we don't allocate strings at 178 FPS.
    static thread_local uintptr_t cachedIt = 0;
    static thread_local bool cachedSword = false;
    if (it == cachedIt) return cachedSword;
    cachedIt = it;
    std::string id = equip::itemId(it);
    cachedSword = id.find("_sword") != std::string::npos;
    return cachedSword;
}

void renderItemGroupDetour(uintptr_t self, uintptr_t actorCtx, uintptr_t itemActor, int count, float scale,
                           float partialTick, uintptr_t a7) {
    hook::Active hold;
    if (!physOn.load(std::memory_order_relaxed))
        return oRenderItemGroup(self, actorCtx, itemActor, count, scale, partialTick, a7);

    const Group before = tlsGroup;
    tlsGroup = {itemActor, scale};
    oRenderItemGroup(self, actorCtx, itemActor, count, scale, partialTick, a7);
    tlsGroup = before;
}

void renderItemDetour(uintptr_t self, uintptr_t actorCtx, uintptr_t actor, uintptr_t itemStack, uint8_t a5, uint8_t a6,
                      uint8_t a7, uint8_t a8) {
    hook::Active hold;
    const bool useVm = vmOn.load(std::memory_order_relaxed);
    const bool useBh = bhOn.load(std::memory_order_relaxed);
    const bool usePhys = physOn.load(std::memory_order_relaxed);
    if (!useVm && !useBh && !usePhys) return oRenderItem(self, actorCtx, actor, itemStack, a5, a6, a7, a8);

    const uintptr_t me = localPlayerPtr.load(std::memory_order_relaxed);
    const bool isLocal = actor && me && actor == me;
    const bool isDropped = usePhys && actor && !isLocal && (tlsGroup.actor == actor);

    if (!isLocal && !isDropped) return oRenderItem(self, actorCtx, actor, itemStack, a5, a6, a7, a8);

    WorldMatrix world;
    bool modified = false;
    bool didVm = false, didBh = false, didPhys = false;

    guard::call("renderItem transform", [&] {
        if (!world.captureActor(actorCtx)) return;
        float mod[16];
        std::memcpy(mod, world.saved, sizeof(mod));

        if (isLocal) {
            ViewModelCfg vc;
            BlockHitCfg bc;
            {
                std::scoped_lock g(handLock);
                vc = vmCfg;
                bc = bhCfg;
            }
            const int persp = gameopts::effectivePerspective();
            if (useVm && vc.enabled && (persp <= 0 || vc.third)) {
                if (persp > 0) {
                    vc.x = vc.thirdX; vc.y = vc.thirdY; vc.z = vc.thirdZ;
                    vc.scale = vc.thirdScale;
                    vc.rotX = vc.thirdPitch; vc.rotY = vc.thirdYaw; vc.rotZ = vc.thirdRoll;
                }
                translateMat(mod, vc.x, vc.y, vc.z);
                rotateYMat(mod, vc.rotY);
                rotateXMat(mod, vc.rotX);
                rotateZMat(mod, vc.rotZ);
                scaleMat(mod, vc.scale);
                modified = true;
                didVm = true;
            }

            // Smooth 1.7 sword block-hit guard pose (works in both 1st person and 3rd person!)
            static thread_local float bhBlend = 0.f;
            static thread_local ULONGLONG bhLastMs = 0;
            const bool wantGuard = useBh && bc.enabled && (persp <= 0 || bc.third) && input::useButtonDown() && isSwordStack(itemStack);
            ULONGLONG now = GetTickCount64();
            float dt = bhLastMs ? std::clamp(float(now - bhLastMs) * 0.001f, 0.f, 0.05f) : 0.016f;
            bhLastMs = now;
            float target = wantGuard ? 1.f : 0.f;
            float step = bc.transitionMs > 0 ? std::min(1.f, 1000.f * dt / bc.transitionMs) : 1.f;
            bhBlend += std::clamp(target - bhBlend, -step, step);
            if (bhBlend < 0.01f && !wantGuard) bhBlend = 0.f;

            if (bc.hideCrosshair && (wantGuard || bhBlend > 0.05f)) {
                bhHideAtMs.store(now, std::memory_order_relaxed);
                bhHideCrosshair.store(true, std::memory_order_relaxed);
            }

            if (useBh && bc.enabled && (persp <= 0 || bc.third) && bhBlend > 0.01f && isSwordStack(itemStack)) {
                translateMat(mod, 0.f, bc.height * bhBlend, 0.f);
                float s = bhBlend * std::clamp(bc.swingBoost, 0.4f, 1.6f);
                if (persp <= 0) {
                    // Authentic 1.7 first-person guard pose: inward horizontal tilt across lower view.
                    translateMat(mod, -0.42f * s, 0.18f * s, -0.05f * s);
                    rotateYMat(mod, 30.f * s);
                    rotateXMat(mod, -78.f * s);
                    rotateYMat(mod, 58.f * s);
                } else {
                    // Classic 1.7 third-person sword guard pose.
                    translateMat(mod, -0.35f * s, 0.15f * s, 0.18f * s);
                    rotateYMat(mod, 95.f * s);
                    rotateXMat(mod, -95.f * s);
                    rotateYMat(mod, 120.f * s);
                }
                modified = true;
                didBh = true;
            }
        } else if (isDropped) {
            layDropped(actorCtx, actor, itemStack, world.saved, mod);
            modified = true;
            didPhys = true;
        }

        if (modified) modified = world.set(mod);
    });

    oRenderItem(self, actorCtx, actor, itemStack, a5, a6, a7, a8);

    if (modified) {
        guard::call("renderItem restore", [&] { world.restore(); });
        if (didVm && !vmReported.load(std::memory_order_relaxed) && !vmReported.exchange(true))
            logger::info("view model: transformed held item matrix");
        if (didBh && !bhReported.load(std::memory_order_relaxed) && !bhReported.exchange(true))
            logger::info("block hit: applied 1.7 sword guard pose");
        if (didPhys && !physReported.load(std::memory_order_relaxed) && !physReported.exchange(true))
            logger::info("item physics: applied dropped item transform");
    }
}

// --- Nametag (BaseActorRenderer::renderNameTag +0x309A1A0, NameTagRenderObject::build +0x3657090, extractNameTags +0x5D531E0) ---
using RenderNameTagFn = uintptr_t (*)(uintptr_t self, uintptr_t outVec, uintptr_t a3, uintptr_t a4, uintptr_t a5,
                                      uintptr_t a6, uintptr_t a7, uintptr_t a8, uintptr_t a9);
using BuildNameTagFn = uintptr_t (*)(uintptr_t outObj, uintptr_t tess, uintptr_t nameStr, uintptr_t lineWidths,
                                     uintptr_t pos, const float* textColor, uintptr_t textMat, uintptr_t bgMat,
                                     const float* bgColor, float scale, uintptr_t optColor, float a12);

RenderNameTagFn oRenderNameTag = nullptr;
BuildNameTagFn oBuildNameTag = nullptr;
bool nametagReady = false;
uintptr_t localSkipPatchAddr = 0;
uint8_t localSkipJump[2]{};
std::mutex ntPatchLock;
bool localSkipPatched = false;

std::mutex ntLock;
NametagCfg ntCfg{};
std::atomic<bool> ntOn{false};
std::atomic<bool> ntReported{false};
std::atomic<bool> ntOwnReported{false};

void setLocalNameTagPatch(bool showOwnNow) {
    if (!localSkipPatchAddr) return;
    std::scoped_lock g(ntPatchLock);
    if (localSkipPatched == showOwnNow) return;
    static constexpr uint8_t nopBytes[2] = {0x90, 0x90};
    const uint8_t* want = showOwnNow ? nopBytes : localSkipJump;
    DWORD oldProt = 0;
    if (VirtualProtect(reinterpret_cast<void*>(localSkipPatchAddr), 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
        std::memcpy(reinterpret_cast<void*>(localSkipPatchAddr), want, 2);
        DWORD dummy = 0;
        VirtualProtect(reinterpret_cast<void*>(localSkipPatchAddr), 2, oldProt, &dummy);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(localSkipPatchAddr), 2);
        localSkipPatched = showOwnNow;
        if (showOwnNow && !ntOwnReported.load(std::memory_order_relaxed) && !ntOwnReported.exchange(true))
            logger::info("nametag: enabled own nametag in third person");
    }
}

void updateOwnNametagState(int persp) {
    if (!localSkipPatchAddr) return;
    bool want = false;
    if (ntOn.load(std::memory_order_relaxed) && persp > 0) {
        std::scoped_lock g(ntLock);
        want = ntCfg.enabled && ntCfg.showOwn && !ntCfg.hide;
    }
    setLocalNameTagPatch(want);
}

uintptr_t renderNameTagDetour(uintptr_t self, uintptr_t outVec, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6,
                              uintptr_t a7, uintptr_t a8, uintptr_t a9) {
    hook::Active hold;
    if (ntOn.load(std::memory_order_relaxed)) {
        bool hide = false;
        {
            std::scoped_lock g(ntLock);
            hide = ntCfg.enabled && ntCfg.hide;
        }
        if (hide && outVec) {
            uint64_t emptyVec[3]{0, 0, 0};
            mem::writeLive(outVec, emptyVec);
            if (!ntReported.load(std::memory_order_relaxed) && !ntReported.exchange(true))
                logger::info("nametag: customized nametag rendering");
            return outVec;
        }
    }
    return oRenderNameTag(self, outVec, a3, a4, a5, a6, a7, a8, a9);
}

uintptr_t buildNameTagDetour(uintptr_t outObj, uintptr_t tess, uintptr_t nameStr, uintptr_t lineWidths, uintptr_t pos,
                             const float* textColor, uintptr_t textMat, uintptr_t bgMat, const float* bgColor,
                             float scale, uintptr_t optColor, float a12) {
    hook::Active hold;
    if (!ntOn.load(std::memory_order_relaxed))
        return oBuildNameTag(outObj, tess, nameStr, lineWidths, pos, textColor, textMat, bgMat, bgColor, scale, optColor, a12);

    NametagCfg c;
    {
        std::scoped_lock g(ntLock);
        c = ntCfg;
    }
    if (!c.enabled || c.hide)
        return oBuildNameTag(outObj, tess, nameStr, lineWidths, pos, textColor, textMat, bgMat, bgColor, scale, optColor, a12);

    alignas(16) float customText[4]{1.f, 1.f, 1.f, 1.f};
    alignas(16) float customBg[4]{0.f, 0.f, 0.f, 0.25f};
    const float* useText = textColor;
    const float* useBg = bgColor;
    float useScale = scale * std::clamp(c.scale, 0.5f, 1.8f);

    guard::call("nametag build", [&] {
        if (textColor && c.customText) {
            float origText[4]{1.f, 1.f, 1.f, 1.f};
            mem::read(uintptr_t(textColor), origText);
            customText[0] = c.textR;
            customText[1] = c.textG;
            customText[2] = c.textB;
            customText[3] = origText[3];
            useText = customText;
        }
        if (bgColor) {
            float origBg[4]{0.f, 0.f, 0.f, 0.25f};
            mem::read(uintptr_t(bgColor), origBg);
            customBg[0] = c.customBg ? c.bgR : origBg[0];
            customBg[1] = c.customBg ? c.bgG : origBg[1];
            customBg[2] = c.customBg ? c.bgB : origBg[2];
            customBg[3] = std::clamp(c.bgOpacity, 0.f, 1.f);
            useBg = customBg;
        }
    });

    if (!ntReported.load(std::memory_order_relaxed) && !ntReported.exchange(true))
        logger::info("nametag: customized nametag rendering");

    return oBuildNameTag(outObj, tess, nameStr, lineWidths, pos, useText, textMat, bgMat, useBg, useScale, optColor, a12);
}

// Lightweight 20 Hz game-thread tick: caches localPlayer pointer + checks MobHurtTimeComponent only when HurtColor needs target filtering.
void renderTick(uintptr_t player) {
    localPlayerPtr.store(player, std::memory_order_relaxed);
    if (!player) {
        localHurtNow.store(false, std::memory_order_relaxed);
        enemyHurtNow.store(false, std::memory_order_relaxed);
        return;
    }

    uint32_t selfId = offActorId >= 0 ? mem::get<uint32_t>(player + uintptr_t(offActorId), 0) : 0;
    localPlayerId.store(selfId, std::memory_order_relaxed);

    if (localSkipPatchAddr) updateOwnNametagState(gameopts::effectivePerspective());

    if (!hurtOn.load(std::memory_order_relaxed) || hurtTarget.load(std::memory_order_relaxed) == 0) return;

    uintptr_t reg = offActorReg >= 0 ? mem::pointer(player + uintptr_t(offActorReg)) : 0;
    auto layout = ecs::layout();
    if (!reg || !layout.ok()) return;
    uintptr_t hurtPool = ecs::pool(layout, reg, hashMobHurtTime);
    if (!hurtPool) return;

    bool selfHurt = false;
    if (uintptr_t hc = ecs::component(layout, hurtPool, selfId, strideHurtTime))
        selfHurt = mem::get<int32_t>(hc, 0) > 0;

    bool otherHurt = false;
    auto ids = ecs::packed(hurtPool, packedOffset);
    size_t count = std::min<size_t>(ids.count, 128);
    for (size_t i = 0; i < count; i++) {
        uint32_t id = mem::get<uint32_t>(ids.begin + i * 4, ~0u);
        if (id == ~0u || id == selfId) continue;
        if (uintptr_t hc = ecs::component(layout, hurtPool, id, strideHurtTime)) {
            if (mem::get<int32_t>(hc, 0) > 0) {
                otherHurt = true;
                break;
            }
        }
    }
    localHurtNow.store(selfHurt, std::memory_order_relaxed);
    enemyHurtNow.store(otherHurt, std::memory_order_relaxed);
}

} // namespace

void init() {
    screenAt = sigs::offset("actorCtx.screen", -1);
    transformAt = sigs::offset("screenCtx.transforms", -1);
    worldAt = sigs::offset("transforms.world", -1);
    dirtyAt = sigs::offset("transforms.worldDirty", -1);
    screenColorAt = sigs::offset("screenCtx.color", -1);
    if (!sigs::exact()) return;

    packedOffset = sigs::offset("pool.packed");
    offActorReg = sigs::offset("actor.registry");
    offActorId = sigs::offset("actor.id");
    offStackItem = sigs::offset("stack.item", 8);
    cameraAt = sigs::offset("actorCtx.camera", 0xA8);
    cameraPosAt = sigs::offset("camera.position", 0x20);
    itemBlockSlot = sigs::offset("item.getBlock");
    strideHurtTime = sigs::offset("MobHurtTimeComponent", 4);
    strideRenderPos = sigs::offset("RenderPositionComponent", 12);
    physLayout = ecs::layout();
    LARGE_INTEGER ticks;
    QueryPerformanceFrequency(&ticks);
    physTickSeconds = 1.0 / double(ticks.QuadPart);

    offBatchGroupCounts = sigs::offset("batched.groupCounts", -1);
    offBatchGroupNum = sigs::offset("batched.groupNum", -1);
    offBatchOverlayColors = sigs::offset("batched.overlayColors", -1);
    offBatchEntries = sigs::offset("batched.entries", -1);
    offBatchEntryStride = sigs::offset("batched.entryStride", -1);
    offBatchEntryOverlayFlag = sigs::offset("batched.entryOverlayFlag", -1);

    if (uintptr_t fn = sigs::address("UniformBuffer::set")) {
        uniformReady = hook::create("UniformBuffer::set", reinterpret_cast<void*>(fn), uniformSetDetour, &oUniformSet);
    }
    if (offBatchGroupCounts >= 0 && offBatchGroupNum >= 0 && offBatchOverlayColors >= 0 && offBatchEntries >= 0 &&
        offBatchEntryStride > 0 && offBatchEntryOverlayFlag >= 0) {
        if (uintptr_t fn = sigs::address("ActorShader::submitBatched")) {
            batchedReady = hook::create("ActorShader::submitBatched", reinterpret_cast<void*>(fn), submitBatchedDetour, &oSubmitBatched);
        }
    }

    if (uintptr_t fnItem = sigs::address("ItemInHandRenderer::renderItem")) {
        handReady = hook::create("ItemInHandRenderer::renderItem", reinterpret_cast<void*>(fnItem), renderItemDetour, &oRenderItem) &&
                    screenAt >= 0 && transformAt >= 0 && worldAt >= 0 && dirtyAt >= 0;
    }
    if (handReady) {
        if (uintptr_t fnGroup = sigs::address("ItemRenderer::renderItemGroup")) {
            itemPhysicsReady = hook::create("ItemRenderer::renderItemGroup", reinterpret_cast<void*>(fnGroup),
                                            renderItemGroupDetour, &oRenderItemGroup) &&
                               offActorReg >= 0 && offActorId >= 0;
        }
    }

    if (uintptr_t fnNt = sigs::address("BaseActorRenderer::renderNameTag")) {
        if (uintptr_t fnBuild = sigs::address("NameTagRenderObject::build")) {
            bool a = hook::create("BaseActorRenderer::renderNameTag", reinterpret_cast<void*>(fnNt), renderNameTagDetour, &oRenderNameTag);
            bool b = a && hook::create("NameTagRenderObject::build", reinterpret_cast<void*>(fnBuild), buildNameTagDetour, &oBuildNameTag);
            nametagReady = a && b;
        }
    }

    // Verify exact instruction bytes before enabling reversible third-person own-nametag display.
    if (uintptr_t fnExtract = sigs::address("LevelRendererPlayer::extractNameTags")) {
        int skipOff = sigs::offset("nameTag.localSkip", -1);
        if (skipOff > 0) {
            // cmp rbx, [rbp+0xB8]; je <next entry>: the jump goes back to the loop head (0xDA on 1.26.70+, 0xDB on 1.26.65)
            uint8_t check[9]{};
            static constexpr uint8_t expected[8] = {0x48, 0x3B, 0x9D, 0xB8, 0x00, 0x00, 0x00, 0x74};
            if (mem::read(fnExtract + uintptr_t(skipOff), check) && std::memcmp(check, expected, sizeof(expected)) == 0 &&
                check[8] >= 0xC0) {
                localSkipJump[0] = check[7];
                localSkipJump[1] = check[8];
                localSkipPatchAddr = fnExtract + uintptr_t(skipOff) + 7;
            }
        }
    }

    if (transformAt >= 0 && worldAt >= 0 && dirtyAt >= 0 && screenColorAt >= 0) {
        if (uintptr_t fnOv = sigs::address("LevelRendererPlayer::renderBlockOverlays")) {
            if (uintptr_t fnMesh = sigs::address("LevelRendererPlayer::drawBlockOverlayMesh")) {
                const int callAt = sigs::offset("blockOverlays.fireCall", -1);
                overlayContextAt = sigs::offset("screenCtx.overlayContext", -1);
                int32_t rel = 0;
                if (callAt > 0 && overlayContextAt > 0 &&
                    mem::get<uint8_t>(fnOv + callAt, 0) == 0xe8 &&
                    mem::read(fnOv + callAt + 1, rel) && fnOv + callAt + 5 + rel == fnMesh) {
                    fireReturn = fnOv + callAt + 5;
                    fireReady = hook::create("LevelRendererPlayer::drawBlockOverlayMesh", reinterpret_cast<void*>(fnMesh),
                                             drawBlockOverlayMeshDetour, &oDrawBlockOverlayMesh);
                }
            }
        }
    }

    if (world::hooked()) world::onTick(renderTick, "RenderHooks tick");
    logger::info("renderhooks: ready (hurt {}, glint {}, fire {}, hand {}, itemPhysics {}, nametag {}, ownTag {})",
                 hurtColorAvailable(), glintAvailable(), fireReady, handReady, itemPhysicsReady, nametagReady,
                 localSkipPatchAddr != 0);
}

void shutdown() {
    hurtOn.store(false, std::memory_order_release);
    glintOn.store(false, std::memory_order_release);
    fireOn.store(false, std::memory_order_release);
    vmOn.store(false, std::memory_order_release);
    bhOn.store(false, std::memory_order_release);
    physOn.store(false, std::memory_order_release);
    bhHideCrosshair.store(false, std::memory_order_relaxed);
    ntOn.store(false, std::memory_order_release);
    setLocalNameTagPatch(false);
}

bool hurtColorAvailable() { return uniformReady && batchedReady; }
void setHurtColor(const HurtColorCfg& cfg) {
    {
        std::scoped_lock g(hurtLock);
        hurtCfg = cfg;
    }
    hurtTarget.store(std::clamp(cfg.target, 0, 2), std::memory_order_relaxed);
    hurtOn.store(cfg.enabled, std::memory_order_release);
}

bool glintAvailable() { return uniformReady; }
void setGlintColor(const GlintCfg& cfg) {
    std::scoped_lock g(glintLock);
    glintCfg = cfg;
    glintOn.store(cfg.enabled, std::memory_order_release);
}

bool fireAvailable() { return fireReady; }
bool fireDrawRecent() {
    const auto last = lastFireDraw.load(std::memory_order_relaxed);
    return last && GetTickCount64() - last < 1500;
}
void setFireHeight(const FireCfg& cfg) {
    std::scoped_lock g(fireLock);
    fireCfg = cfg;
    fireOn.store(cfg.enabled, std::memory_order_release);
}

bool viewModelAvailable() { return handReady; }
void setViewModel(const ViewModelCfg& cfg) {
    std::scoped_lock g(handLock);
    vmCfg = cfg;
    vmOn.store(cfg.enabled, std::memory_order_release);
}
void setBlockHit(const BlockHitCfg& cfg) {
    std::scoped_lock g(handLock);
    bhCfg = cfg;
    bhOn.store(cfg.enabled, std::memory_order_release);
    if (!cfg.enabled || !cfg.hideCrosshair) bhHideCrosshair.store(false, std::memory_order_relaxed);
}

bool blockHitHidesCrosshair() {
    if (!bhHideCrosshair.load(std::memory_order_relaxed)) return false;
    return GetTickCount64() - bhHideAtMs.load(std::memory_order_relaxed) < 120;
}

bool nametagAvailable() { return nametagReady; }
void setNametag(const NametagCfg& cfg) {
    {
        std::scoped_lock g(ntLock);
        ntCfg = cfg;
    }
    ntOn.store(cfg.enabled, std::memory_order_release);
    updateOwnNametagState(gameopts::effectivePerspective());
}

void syncNametagPerspective(int perspective) { updateOwnNametagState(perspective); }

bool itemPhysicsAvailable() { return itemPhysicsReady; }
void setItemPhysics(bool enabled, float spinSpeed, float tiltDeg, float lift, float scale, bool randomYaw) {
    physSpin.store(std::clamp(spinSpeed, 0.f, 2.f), std::memory_order_relaxed);
    {
        std::scoped_lock g(physLock);
        physStyle.tiltDeg = std::clamp(tiltDeg, 0.f, 90.f);
        physStyle.lift = std::clamp(lift, -0.25f, 0.25f);
        physStyle.scale = std::clamp(scale, 0.5f, 1.6f);
        physStyle.randomYaw = randomYaw;
    }
    physOn.store(enabled, std::memory_order_release);
}

bool itemPlaced(uint32_t entityId, dropped::Placed& out) {
    if (!physOn.load(std::memory_order_relaxed)) return false;
    std::scoped_lock g(physLock);
    return physPoses.placed(entityId, mem::frameStamp.load(std::memory_order_relaxed), physStyle, out);
}

} // namespace renderhooks
