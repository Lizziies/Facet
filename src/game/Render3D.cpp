#include "Render3D.hpp"
#include "RenderHooks.hpp"
#include "Ecs.hpp"
#include "Memory.hpp"
#include "World.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "core/PerThread.hpp"
#include "hook/Hook.hpp"
#include "sig/Sigs.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace render3d {

namespace {

// Verified on 1.26.71.1 from LevelRendererPlayer::renderOutlineSelection (+0x5D56030):
//   BaseActorRenderContext+0x28 -> ScreenContext*
//   ScreenContext+0x30          -> ShaderColor* (float r, g, b, a; uint8_t dirty)
//   ScreenContext+0xB0          -> Tessellator*
//   Tessellator+0x1CC           -> Vec3 mPostTransformOffset (-mOrigin)
//   LevelRendererPlayer+0x660   -> Vec3 mOrigin (camera world position)
//   LevelRendererPlayer+0x10F0  -> MaterialPtr mSelectionBoxMaterial (depth-tested)
using RenderHitSelectFn = void (*)(uintptr_t lrp, uintptr_t actorCtx, uintptr_t blockSource, const world::BlockPos* pos, bool flag);
using RenderOutlineFn = void (*)(uintptr_t lrp, uintptr_t actorCtx, uintptr_t block, uintptr_t blockSource, const world::BlockPos* pos);
using RenderWorldFn = void (*)(uintptr_t levelRenderer, uintptr_t screenCtx, uintptr_t level, uintptr_t a4);
using TessVertexFn = void (*)(uintptr_t tess, float x, float y, float z);
using TessClearFn = void (*)(uintptr_t tessPlus8);
using RenderMeshFn = void (*)(uintptr_t screenCtx, uintptr_t tess, uintptr_t material, uintptr_t meshParams);

RenderHitSelectFn oHitSelect = nullptr;
RenderOutlineFn oOutline = nullptr;
RenderWorldFn oRenderWorld = nullptr;
TessVertexFn tessVertex = nullptr;
TessClearFn tessClear = nullptr;
RenderMeshFn renderMesh = nullptr;

bool outlineReady = false;
bool hitboxReady = false;

int offCtxScreen = -1, offScreenColor = -1, offScreenTess = -1;
int offTessOffset = -1, offLrpOrigin = -1, offLrpMaterial = -1, offLrPlayer = -1;
int packedOffset = -1, clientOffset = -1, rendererSlot = -1;
int offActorReg = -1, offActorId = -1;
int offTypeCrystal = -1, offTypePlayer = -1, offFlagInvis = -1;
int strideAabb = 32, strideType = 4, strideRot = 16, strideHead = 8, strideRenderPos = 12, strideState = 36, strideFlags = 24, strideHurt = 4;
std::atomic<uint64_t> worldRenderGen{0};
std::atomic<uint64_t> hitboxDrawnGen{0};

constexpr uint32_t hashAabb = ecs::typeHash("AABBShapeComponent");
constexpr uint32_t hashType = ecs::typeHash("ActorTypeComponent");
// pitch, yaw, then both of the tick before
constexpr uint32_t hashRot = ecs::typeHash("ActorRotationComponent");
// the yaw of the head, then the one of the tick before; what has no head has none (items, crystals, arrows)
constexpr uint32_t hashHead = ecs::typeHash("ActorHeadRotationComponent");
constexpr uint32_t hashItemFlag = ecs::typeHash("ItemActorFlagComponent");
constexpr uint32_t hashRenderPos = ecs::typeHash("RenderPositionComponent");
constexpr uint32_t hashState = ecs::typeHash("StateVectorComponent");
constexpr uint32_t hashDataFlags = ecs::typeHash("ActorDataFlagComponent");
constexpr uint32_t hashHurtTime = ecs::typeHash("MobHurtTimeComponent");

struct EntityBox {
    uint32_t id = 0;
    float minX, minY, minZ;
    float maxX, maxY, maxZ;
    float halfW, height, halfD;
    float offMinY = 0.f;
    float pitch = 0.f, yaw = 0.f;
    bool hasRenderPos = false;
    bool looks = false;
    bool isPlayer = false;
    bool isItem = false;
    bool hurt = false;
};

std::mutex cfgLock;
OutlineCfg outlineCfg{};
HitboxCfg hitboxCfg{};
std::atomic<bool> outlineOn{false};
std::atomic<bool> hitboxOn{false};

std::mutex boxLock;
std::vector<EntityBox> boxes;
uintptr_t boxesRpPool = 0;
uintptr_t boxesRotPool = 0, boxesHeadPool = 0;
std::chrono::steady_clock::time_point boxesAt{};

void rainbowRgb(float& r, float& g, float& b, float speed = 1.f) {
    double period = 4000.0 / double(std::clamp(speed, 0.1f, 5.f));
    float h = float(std::fmod(double(GetTickCount64()), period) / period) * 6.f;
    float x = 1.f - std::fabs(std::fmod(h, 2.f) - 1.f);
    int s = int(h);
    r = g = b = 0.f;
    switch (s) {
    case 0: r = 1.f; g = x; break;
    case 1: r = x; g = 1.f; break;
    case 2: g = 1.f; b = x; break;
    case 3: g = x; b = 1.f; break;
    case 4: r = x; b = 1.f; break;
    default: r = 1.f; b = x; break;
    }
}

bool beginLines(uintptr_t tess, const float origin[3]) {
    // Matches the exact Tessellator::begin(PrimitiveMode::LineList) sequence at +0x5D56387..+0x5D56438
    float neg[3] = {-origin[0], -origin[1], -origin[2]};
    if (mem::get<uint8_t>(tess + 0x2A0, 1) || mem::get<uint8_t>(tess + 0x255, 1)) return false;
    if (!mem::writeLive(tess + uintptr_t(offTessOffset), neg)) return false;
    mem::writeLive<uint32_t>(tess + 0x298, 0);
    mem::writeLive<uint8_t>(tess + 0x255, 0);
    mem::writeLive<uint8_t>(tess + 0x2A0, 0);
    mem::writeLive<uint8_t>(tess + 0x1CA, 0);
    tessClear(tess + 8);
    mem::writeLive<uint8_t>(tess, 0);
    mem::writeLive<uint8_t>(tess + 0x1B4, 0);
    mem::writeLive<uint8_t>(tess + 0x188, 0);
    mem::writeLive<uint8_t>(tess + 0x1BA, 0);
    mem::writeLive<uint8_t>(tess + 0x168, 0);
    mem::writeLive<uint8_t>(tess + 0x194, 0);
    mem::writeLive<uint8_t>(tess + 0x1A0, 0);
    mem::writeLive<uint8_t>(tess + 0x1AC, 0);
    mem::writeLive<uint8_t>(tess + 0x1BE, 0);
    mem::writeLive<uint8_t>(tess + 0x1C9, 0);
    mem::writeLive<uint8_t>(tess + 8, 4); // PrimitiveMode::LineList
    mem::writeLive<uint8_t>(tess + 0x254, 0);
    mem::writeLive<uint16_t>(tess + 0x2A0, 1);
    mem::writeLive<uint32_t>(tess + 0x20C, 0);
    uintptr_t cap = mem::pointer(tess + 0x1E8);
    if (cap && cap != mem::pointer(tess + 0x1F0)) mem::writeLive(tess + 0x1F0, cap);
    mem::writeLive<uint8_t>(tess + 0x158, 1);
    mem::writeLive<uint64_t>(tess + 0x170, 0);
    return true;
}

void line(uintptr_t tess, float x0, float y0, float z0, float x1, float y1, float z1) {
    tessVertex(tess, x0, y0, z0);
    tessVertex(tess, x1, y1, z1);
}

void wireBox(uintptr_t tess, float x0, float y0, float z0, float x1, float y1, float z1) {
    // bottom
    line(tess, x0, y0, z0, x1, y0, z0);
    line(tess, x1, y0, z0, x1, y0, z1);
    line(tess, x1, y0, z1, x0, y0, z1);
    line(tess, x0, y0, z1, x0, y0, z0);
    // top
    line(tess, x0, y1, z0, x1, y1, z0);
    line(tess, x1, y1, z0, x1, y1, z1);
    line(tess, x1, y1, z1, x0, y1, z1);
    line(tess, x0, y1, z1, x0, y1, z0);
    // verticals
    line(tess, x0, y0, z0, x0, y1, z0);
    line(tess, x1, y0, z0, x1, y1, z0);
    line(tess, x1, y0, z1, x1, y1, z1);
    line(tess, x0, y0, z1, x0, y1, z1);
}

void flushLines(uintptr_t screenCtx, uintptr_t tess, uintptr_t material, float r, float g, float b, float a) {
    float zero[3]{0.f, 0.f, 0.f};
    mem::writeLive(tess + uintptr_t(offTessOffset), zero);
    uintptr_t shaderColor = mem::pointer(screenCtx + uintptr_t(offScreenColor));
    if (!shaderColor) return;
    float prev[4]{};
    if (!mem::read(shaderColor, prev)) return;
    float col[4] = {r, g, b, a};
    mem::writeLive(shaderColor, col);
    mem::writeLive<uint8_t>(shaderColor + 0x10, 1);
    // Matches +0x5D56DE7: small stack struct with zero byte at +0x18 (material override = none)
    alignas(16) uint8_t params[0x40]{};
    renderMesh(screenCtx, tess, material, reinterpret_cast<uintptr_t>(params));
    mem::writeLive(shaderColor, prev);
    mem::writeLive<uint8_t>(shaderColor + 0x10, 1);
}

// Where an entity's head points, between the last two ticks.
bool lookOf(const ecs::Layout& layout, uintptr_t rotPool, uintptr_t headPool, uint32_t id, float alpha, float& pitch, float& yaw) {
    const uintptr_t at = ecs::component(layout, rotPool, id, strideRot);
    float rot[4]{}, head[2]{};
    if (!at || !mem::read(at, rot)) return false;
    const uintptr_t headAt = ecs::component(layout, headPool, id, strideHead);
    if (!headAt || !mem::read(headAt, head)) head[0] = rot[1], head[1] = rot[3];
    auto between = [&](float now, float before) { return before + std::remainder(now - before, 360.f) * alpha; };
    pitch = between(rot[0], rot[2]);
    yaw = between(head[0], head[1]);
    return std::isfinite(pitch) && std::isfinite(yaw);
}

// How far the bottom of the box is below the entity's position: 1.62 for a player, half its size for an item, nothing
// for most mobs. The position and the box are of the same tick here; the drawn position lies between two.
float footOf(const ecs::Layout& layout, uintptr_t statePool, const EntityBox& e) {
    float pos[3]{};
    const uintptr_t at = ecs::component(layout, statePool, e.id, strideState);
    if (at && mem::read(at, pos)) {
        const float below = e.minY - pos[1];
        if (std::fabs((e.minX + e.maxX) * 0.5f - pos[0]) < 0.1f && std::fabs((e.minZ + e.maxZ) * 0.5f - pos[2]) < 0.1f &&
            below > -3.f && below < 0.1f)
            return below;
    }
    return e.isPlayer ? -std::min(1.62f, e.height * 0.9f) : e.isItem ? -e.height * 0.5f : 0.f;
}

// standing 1.62 of 1.8 blocks, sneaking 1.27 of 1.5, crawling, swimming and gliding 0.4 of 0.6
float eyesOf(const EntityBox& e) {
    if (!e.isPlayer) return e.height * 0.85f;
    return e.height * (e.height > 1.65f ? 0.9f : e.height > 1.f ? 0.847f : 0.667f);
}

void collectEntities(uintptr_t player) {
    if (!hitboxOn.load(std::memory_order_relaxed) || !player || offActorReg < 0 || offActorId < 0) return;
    HitboxCfg cfg;
    {
        std::scoped_lock g(cfgLock);
        cfg = hitboxCfg;
    }
    if (!cfg.enabled) return;
    uintptr_t reg = mem::pointer(player + uintptr_t(offActorReg));
    uint32_t selfId = mem::get<uint32_t>(player + uintptr_t(offActorId), 0);
    auto layout = ecs::layout();
    if (!reg || !layout.ok()) return;
    uintptr_t aabbPool = ecs::pool(layout, reg, hashAabb);
    if (!aabbPool) return;
    uintptr_t typePool = ecs::pool(layout, reg, hashType);
    uintptr_t rotPool = cfg.lookVector ? ecs::pool(layout, reg, hashRot) : 0;
    uintptr_t itemPool = ecs::pool(layout, reg, hashItemFlag);
    uintptr_t headPool = rotPool ? ecs::pool(layout, reg, hashHead) : 0;
    uintptr_t rpPool = ecs::pool(layout, reg, hashRenderPos);
    uintptr_t statePool = ecs::pool(layout, reg, hashState);
    uintptr_t flagPool = (cfg.hideInvisible && offFlagInvis >= 0) ? ecs::pool(layout, reg, hashDataFlags) : 0;
    uintptr_t hurtPool = cfg.hurtFlash ? ecs::pool(layout, reg, hashHurtTime) : 0;

    // Local player AABB for distance culling
    float px = 0.f, py = 0.f, pz = 0.f;
    bool havePlayerPos = false;
    if (uintptr_t selfBox = ecs::component(layout, aabbPool, selfId, strideAabb)) {
        float bb[6]{};
        if (mem::read(selfBox, bb)) {
            px = (bb[0] + bb[3]) * 0.5f;
            py = (bb[1] + bb[4]) * 0.5f;
            pz = (bb[2] + bb[5]) * 0.5f;
            havePlayerPos = true;
        }
    }

    auto ids = ecs::packed(aabbPool, packedOffset);
    if (!ids.count) return;
    size_t count = std::min<size_t>(ids.count, 256);
    float maxDistSq = cfg.maxDistance * cfg.maxDistance;

    std::vector<EntityBox> next;
    next.reserve(32);
    for (size_t i = 0; i < count; i++) {
        uint32_t id = mem::get<uint32_t>(ids.begin + i * 4, 0);
        if (!cfg.self && id == selfId) continue;
        int type = -1;
        if (typePool) {
            if (uintptr_t tp = ecs::component(layout, typePool, id, strideType)) type = mem::get<int>(tp, -1);
        }
        bool isPlayer = type == offTypePlayer;
        bool isCrystal = type == offTypeCrystal;
        if (!isPlayer && !isCrystal && !cfg.mobs && !cfg.items) continue;
        bool isItem = itemPool && ecs::contains(layout, itemPool, id);
        bool isMob = !isPlayer && !isCrystal && !isItem;
        if (isPlayer && !cfg.players) continue;
        if (isCrystal && !cfg.crystals) continue;
        if (isItem && !cfg.items) continue;
        if (isMob && !cfg.mobs) continue;

        if (flagPool && id != selfId && offFlagInvis / 8 < strideFlags) {
            if (uintptr_t fp = ecs::component(layout, flagPool, id, strideFlags)) {
                uint8_t fb = 0;
                if (mem::read(fp + uintptr_t(offFlagInvis / 8), fb) && ((fb >> (offFlagInvis % 8)) & 1)) continue;
            }
        }

        uintptr_t bbPtr = ecs::component(layout, aabbPool, id, strideAabb);
        if (!bbPtr) continue;
        float bb[6]{};
        if (!mem::read(bbPtr, bb)) continue;
        float dx = bb[3] - bb[0], dy = bb[4] - bb[1], dz = bb[5] - bb[2];
        if (!(dx > 0.01f && dx < 16.f && dy > 0.01f && dy < 16.f && dz > 0.01f && dz < 16.f)) continue;
        float boxCx = (bb[0] + bb[3]) * 0.5f;
        float boxCz = (bb[2] + bb[5]) * 0.5f;
        if (havePlayerPos) {
            float cx = boxCx - px;
            float cy = (bb[1] + bb[4]) * 0.5f - py;
            float cz = boxCz - pz;
            if (cx * cx + cy * cy + cz * cz > maxDistSq) continue;
        }
        EntityBox e{};
        e.id = id;
        e.minX = bb[0];
        e.minY = bb[1];
        e.minZ = bb[2];
        e.maxX = bb[3];
        e.maxY = bb[4];
        e.maxZ = bb[5];
        e.halfW = dx * 0.5f;
        e.height = dy;
        e.halfD = dz * 0.5f;
        e.isPlayer = isPlayer;
        e.isItem = isItem;
        if (hurtPool) {
            if (uintptr_t hp = ecs::component(layout, hurtPool, id, strideHurt))
                e.hurt = mem::get<int32_t>(hp, 0) > 0;
        }
        if (rpPool) {
            if (uintptr_t rp = ecs::component(layout, rpPool, id, strideRenderPos)) {
                float pos[3]{};
                if (mem::read(rp, pos) && std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2])) {
                    float ox = boxCx - pos[0], oy = bb[1] - pos[1], oz = boxCz - pos[2];
                    if (std::fabs(ox) < 2.f && std::fabs(oy) < 4.f && std::fabs(oz) < 2.f) {
                        // The tick box leads the interpolated model. Adding that difference
                        // to each frame doubles movement and changes abruptly on knockback.
                        e.offMinY = footOf(layout, statePool, e);
                        e.hasRenderPos = true;
                    }
                }
            }
        }
        if (rotPool && (isPlayer || (isMob && (!headPool || ecs::contains(layout, headPool, id)))))
            e.looks = lookOf(layout, rotPool, headPool, id, 1.f, e.pitch, e.yaw);
        next.push_back(e);
    }
    std::scoped_lock g(boxLock);
    boxes.swap(next);
    boxesRpPool = rpPool;
    boxesRotPool = rotPool;
    boxesHeadPool = headPool;
    boxesAt = std::chrono::steady_clock::now();
}

// The game's box, or the box of the lying item where Item Physics has laid it. Only the lines change, the box the
// game works with stays as it is.
void entityBox(uintptr_t tess, const EntityBox& e, bool followItems) {
    dropped::Placed p;
    if (!followItems || !e.isItem || !renderhooks::itemPlaced(e.id, p))
        return wireBox(tess, e.minX, e.minY, e.minZ, e.maxX, e.maxY, e.maxZ);
    const float middle[3] = {(e.minX + e.maxX) * 0.5f, (e.minY + e.maxY) * 0.5f, (e.minZ + e.maxZ) * 0.5f};
    float at[8][3];
    for (int i = 0; i < 8; i++)
        for (int r = 0; r < 3; r++)
            at[i][r] = middle[r] + p.offset[r] + (i & 1 ? 1.f : -1.f) * p.half[0] * p.turn[r] +
                       (i & 2 ? 1.f : -1.f) * p.half[1] * p.turn[3 + r] + (i & 4 ? 1.f : -1.f) * p.half[2] * p.turn[6 + r];
    for (int i = 0; i < 8; i++)
        for (int side : {1, 2, 4})
            if (!(i & side)) line(tess, at[i][0], at[i][1], at[i][2], at[i | side][0], at[i | side][1], at[i | side][2]);
}

void drawHitboxes(uintptr_t lrp, uintptr_t screenCtx) {
    if (!hitboxReady || !hitboxOn.load(std::memory_order_relaxed)) return;
    auto& list = perThread<std::vector<EntityBox>, struct DrawnBoxes>();
    uintptr_t rpPool = 0;
    uintptr_t rotPool = 0, headPool = 0;
    float alpha = 1.f; // how much of the 50 ms tick has passed
    {
        std::scoped_lock g(boxLock);
        const float age = std::chrono::duration<float>(std::chrono::steady_clock::now() - boxesAt).count();
        if (boxes.empty() || age > 0.15f) return;
        alpha = std::min(1.f, age * 20.f);
        list = boxes;
        rpPool = boxesRpPool;
        rotPool = boxesRotPool;
        headPool = boxesHeadPool;
    }
    HitboxCfg cfg;
    {
        std::scoped_lock g(cfgLock);
        cfg = hitboxCfg;
    }
    if (!cfg.enabled) return;
    float orig[3]{};
    if (!mem::read(lrp + uintptr_t(offLrpOrigin), orig)) return;
    uintptr_t tess = mem::pointer(screenCtx + uintptr_t(offScreenTess));
    if (!tess) return;
    uintptr_t mat = lrp + uintptr_t(offLrpMaterial);

    // Refresh every entity's position from live frame-interpolated RenderPositionComponent so moving mobs & players never jitter.
    auto layout = ecs::layout();
    if (layout.ok() && (rpPool || rotPool)) {
        for (auto& e : list) {
            if (rpPool && e.hasRenderPos) {
                if (uintptr_t rp = ecs::component(layout, rpPool, e.id, strideRenderPos)) {
                    float pos[3]{};
                    if (mem::read(rp, pos) && std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2])) {
                        float cx = pos[0];
                        float minY = pos[1] + e.offMinY;
                        float cz = pos[2];
                        float oldCx = (e.minX + e.maxX) * 0.5f;
                        float oldCz = (e.minZ + e.maxZ) * 0.5f;
                        if (std::fabs(cx - oldCx) < 6.f && std::fabs(minY - e.minY) < 6.f && std::fabs(cz - oldCz) < 6.f) {
                            e.minX = cx - e.halfW;
                            e.maxX = cx + e.halfW;
                            e.minY = minY;
                            e.maxY = minY + e.height;
                            e.minZ = cz - e.halfD;
                            e.maxZ = cz + e.halfD;
                        }
                    }
                }
            }
            float pitch, yaw;
            if (e.looks && cfg.lookVector && lookOf(layout, rotPool, headPool, e.id, alpha, pitch, yaw)) {
                e.pitch = pitch;
                e.yaw = yaw;
            }
        }
    }

    float r = cfg.r, g = cfg.g, b = cfg.b;
    if (cfg.rainbow) rainbowRgb(r, g, b, cfg.rainbowSpeed);

    bool anyNormal = false, anyHurt = false;
    for (const auto& e : list) {
        if (cfg.hurtFlash && e.hurt) anyHurt = true;
        else anyNormal = true;
    }
    if (anyNormal && beginLines(tess, orig)) {
        for (const auto& e : list) {
            if (!(cfg.hurtFlash && e.hurt)) entityBox(tess, e, cfg.followItems);
        }
        flushLines(screenCtx, tess, mat, r, g, b, cfg.a);
    }
    if (anyHurt && beginLines(tess, orig)) {
        for (const auto& e : list) {
            if (!e.hurt) continue;
            entityBox(tess, e, cfg.followItems);
        }
        flushLines(screenCtx, tess, mat, cfg.hurtR, cfg.hurtG, cfg.hurtB, cfg.a);
    }

    static std::atomic<bool> reported{false};
    if (!reported.load(std::memory_order_relaxed) && !reported.exchange(true))
        logger::info("hitbox: submitted entity boxes to the depth-tested pass");

    if (cfg.eyeLine) {
        bool any = false;
        for (const auto& e : list) {
            if (!e.isPlayer) continue;
            if (!any && !beginLines(tess, orig)) return;
            float eyeY = e.minY + eyesOf(e);
            float eps = 0.01f;
            wireBox(tess, e.minX - eps, eyeY - eps, e.minZ - eps, e.maxX + eps, eyeY + eps, e.maxZ + eps);
            any = true;
        }
        if (any) flushLines(screenCtx, tess, mat, cfg.eyeR, cfg.eyeG, cfg.eyeB, cfg.a);
    }

    if (cfg.lookVector) {
        bool any = false;
        for (const auto& e : list) {
            if (!e.looks) continue;
            if (!any && !beginLines(tess, orig)) return;
            float cx = (e.minX + e.maxX) * 0.5f;
            float cy = e.minY + eyesOf(e);
            float cz = (e.minZ + e.maxZ) * 0.5f;
            constexpr float deg2rad = 0.0174532925f;
            float yaw = e.yaw * deg2rad, pitch = e.pitch * deg2rad;
            float cp = std::cos(pitch);
            float vx = -std::sin(yaw) * cp;
            float vy = -std::sin(pitch);
            float vz = std::cos(yaw) * cp;
            float lookLen = std::clamp(cfg.lookLength, 0.5f, 4.f);
            line(tess, cx, cy, cz, cx + vx * lookLen, cy + vy * lookLen, cz + vz * lookLen);
            any = true;
        }
        if (any) flushLines(screenCtx, tess, mat, cfg.lookR, cfg.lookG, cfg.lookB, cfg.a);
    }
}

void hitSelectDetour(uintptr_t lrp, uintptr_t actorCtx, uintptr_t blockSource, const world::BlockPos* pos, bool flag) {
    hook::Active hold;
    bool custom = outlineOn.load(std::memory_order_relaxed);
    bool skipVanilla = false;
    OutlineCfg cfg;
    if (custom) {
        std::scoped_lock g(cfgLock);
        cfg = outlineCfg;
        skipVanilla = cfg.enabled && cfg.hideVanilla;
    }
    if (!skipVanilla) oHitSelect(lrp, actorCtx, blockSource, pos, flag);

    // The game can select several faces in one world pass. Avoid repeated
    // context reads after hitboxes have already drawn and no outline is needed.
    if (!custom && (!hitboxOn.load(std::memory_order_relaxed) ||
        (oRenderWorld && hitboxDrawnGen.load(std::memory_order_relaxed) == worldRenderGen.load(std::memory_order_relaxed)))) return;
    guard::call("render3d hitSelect", [&] {
        if (!lrp || !actorCtx) return;
        uintptr_t screenCtx = mem::pointer(actorCtx + uintptr_t(offCtxScreen));
        if (!screenCtx) return;
        if (custom && cfg.enabled && pos) {
            world::BlockPos p{};
            float orig[3]{};
            if (mem::read(uintptr_t(pos), p) && mem::read(lrp + uintptr_t(offLrpOrigin), orig)) {
                uintptr_t tess = mem::pointer(screenCtx + uintptr_t(offScreenTess));
                if (tess) {
                    float r = cfg.r, g = cfg.g, b = cfg.b;
                    if (cfg.rainbow) rainbowRgb(r, g, b);
                    int n = std::clamp(cfg.passes, 1, 3);
                    if (!beginLines(tess, orig)) return;
                    for (int pass = 0; pass < n; pass++) {
                        float e = cfg.expand + float(pass) * 0.0025f;
                        wireBox(tess, float(p.x) - e, float(p.y) - e, float(p.z) - e, float(p.x + 1) + e, float(p.y + 1) + e,
                                float(p.z + 1) + e);
                    }
                    flushLines(screenCtx, tess, lrp + uintptr_t(offLrpMaterial), r, g, b, cfg.a);
                    static std::atomic<bool> told{false};
                    logger::once(told, "block outline: first outline drawn");
                }
            }
        }
        uint64_t gen = worldRenderGen.load(std::memory_order_relaxed);
        if (hitboxDrawnGen.exchange(gen, std::memory_order_relaxed) != gen || !oRenderWorld)
            drawHitboxes(lrp, screenCtx);
    });
}

void renderWorldDetour(uintptr_t renderer, uintptr_t screenCtx, uintptr_t level, uintptr_t a4) {
    hook::Active hold;
    uint64_t gen = worldRenderGen.fetch_add(1, std::memory_order_relaxed) + 1;
    oRenderWorld(renderer, screenCtx, level, a4);
    if (!hitboxReady || !hitboxOn.load(std::memory_order_relaxed)) return;
    if (hitboxDrawnGen.load(std::memory_order_relaxed) == gen) return;
    guard::call("render3d renderWorld", [&] {
        if (!renderer || !screenCtx || offLrPlayer < 0 || clientOffset < 0 || rendererSlot < 0) return;
        // The receiver is GameRenderer. Follow the same client accessor as the vanilla pass.
        auto client = mem::pointer(renderer + uintptr_t(clientOffset));
        auto table = client ? mem::pointer(client) : 0;
        auto get = table ? mem::pointer(table + uintptr_t(rendererSlot) * 8) : 0;
        if (!get) return;
        auto levelRenderer = reinterpret_cast<uintptr_t (*)(uintptr_t)>(get)(client);
        if (!levelRenderer) return;
        uintptr_t lrp = mem::pointer(levelRenderer + uintptr_t(offLrPlayer));
        if (!lrp) return;
        hitboxDrawnGen.store(gen, std::memory_order_relaxed);
        drawHitboxes(lrp, screenCtx);
    });
}

}

void init() {
    if (!sigs::exact()) return;
    offCtxScreen = sigs::offset("actorCtx.screen", 0x28);
    offScreenColor = sigs::offset("screenCtx.color", 0x30);
    offScreenTess = sigs::offset("screenCtx.tess", 0xB0);
    offTessOffset = sigs::offset("tess.offset", 0x1CC);
    offLrpOrigin = sigs::offset("lrp.origin", 0x660);
    offLrpMaterial = sigs::offset("lrp.selectionMaterial", 0x10F0);
    offLrPlayer = sigs::offset("levelRenderer.player");
    clientOffset = sigs::offset("gameRenderer.client");
    rendererSlot = sigs::offset("client.getLevelRenderer");
    packedOffset = sigs::offset("pool.packed");
    offActorReg = sigs::offset("actor.registry");
    offActorId = sigs::offset("actor.id");
    offTypeCrystal = sigs::offset("type.crystal", 71);
    offTypePlayer = sigs::offset("type.player", 319);
    offFlagInvis = sigs::offset("flag.invisible", 5);
    strideAabb = sigs::offset("AABBShapeComponent", 32);
    strideType = sigs::offset("ActorTypeComponent", 4);
    strideRenderPos = sigs::offset("RenderPositionComponent", 12);
    strideRot = sigs::offset("ActorRotationComponent", 16);
    strideHead = sigs::offset("ActorHeadRotationComponent", 8);
    strideState = sigs::offset("StateVectorComponent", 36);
    strideFlags = sigs::offset("ActorDataFlagComponent", 24);
    strideHurt = sigs::offset("MobHurtTimeComponent", 4);

    uintptr_t hitSel = sigs::address("LevelRendererPlayer::renderHitSelect");
    uintptr_t worldRen = sigs::address("LevelRenderer::renderWorld");
    uintptr_t vtx = sigs::address("Tessellator::vertex");
    uintptr_t clr = sigs::address("Tessellator::clear");
    uintptr_t mesh = sigs::address("MeshHelpers::renderMeshImmediately");
    if (!hitSel || !vtx || !clr || !mesh) {
        logger::warn("render3d: missing 3D tessellator signatures, Block Outline and Hitbox stay grey");
        return;
    }
    tessVertex = reinterpret_cast<TessVertexFn>(vtx);
    tessClear = reinterpret_cast<TessClearFn>(clr);
    renderMesh = reinterpret_cast<RenderMeshFn>(mesh);
    if (!hook::create("LevelRendererPlayer::renderHitSelect", reinterpret_cast<void*>(hitSel), hitSelectDetour, &oHitSelect)) return;
    if (worldRen) hook::create("LevelRenderer::renderWorld", reinterpret_cast<void*>(worldRen), renderWorldDetour, &oRenderWorld);
    outlineReady = true;
    hitboxReady = packedOffset >= 0 && world::hooked() && offActorReg >= 0 && offActorId >= 0;
    if (hitboxReady) world::onTick(collectEntities, "Hitbox tick");
    logger::info("render3d: depth-tested 3D pass ready (outline {}, hitbox {})", outlineReady, hitboxReady);
}

bool outlineAvailable() { return outlineReady; }
bool hitboxAvailable() { return hitboxReady; }

void setBlockOutline(const OutlineCfg& cfg) {
    std::scoped_lock g(cfgLock);
    outlineCfg = cfg;
    outlineOn.store(cfg.enabled, std::memory_order_release);
}

void setHitbox(const HitboxCfg& cfg) {
    std::scoped_lock g(cfgLock);
    hitboxCfg = cfg;
    hitboxOn.store(cfg.enabled, std::memory_order_release);
}

}
