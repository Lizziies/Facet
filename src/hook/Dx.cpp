#include "Dx.hpp"
#include "Frames.hpp"
#include "Input.hpp"
#include "PostFx.hpp"
#include "Stalls.hpp"
#include "Hook.hpp"
#include "core/Client.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "game/Memory.hpp"
#include "ui/Ui.hpp"

#include <d3d11.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>
#include <vector>

namespace dx {

using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(WINAPI*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using Resize1Fn = HRESULT(WINAPI*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*, IUnknown* const*);

using ExecuteFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

static PresentFn oPresent = nullptr;
static ExecuteFn oExecute = nullptr;
static Present1Fn oPresent1 = nullptr;
static ResizeFn oResize = nullptr;
static Resize1Fn oResize1 = nullptr;

static bool dx12 = false;
static HWND hwnd = nullptr;
static thread_local bool inPresent = false;
static thread_local bool inResize = false;
static std::atomic<bool> dead{false};
static std::atomic<bool> retireAsked{false};
static std::atomic<bool> retired{false};
static std::atomic<double> lastOverlayMs{0.0};
static std::atomic<bool> unsynced{false};
static bool unsyncLogged = false;

static ID3D11Device* d11 = nullptr;
static ID3D11DeviceContext* ctx = nullptr;
static ID3D11On12Device* on12 = nullptr;
static ID3D12CommandQueue* queue = nullptr;
// first direct queue the game submits work on; used when the swapchain won't hand out its own queue
static std::atomic<ID3D12CommandQueue*> seenQueue{nullptr};
static std::atomic<bool> queuePending{false};
static IDXGISwapChain* chain = nullptr;
static bool ready = false;
static int setupFailures = 0;
static int setupCooldown = 0;
static double setupMs = 0.0, deviceMs = 0.0;

struct Buffer {
    ID3D11Resource* wrapped = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
};
static std::vector<Buffer> buffers;
static std::array<std::atomic<ImageHook>, 16> imageHooks{};
static std::array<std::atomic<ImageHook>, 8> postImageHooks{};
static std::mutex resetLock;
static std::array<void (*)(), 32> resetHooks{};
static int resetHookCount = 0;
static ID3D11RenderTargetView* rtv11 = nullptr;

static ID3D12Fence* fence = nullptr;
static HANDLE fenceEvent = nullptr;
static UINT64 fenceValue = 0;
static LARGE_INTEGER qpf{};

static double since(LARGE_INTEGER start) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return double(now.QuadPart - start.QuadPart) * 1000.0 / double(qpf.QuadPart);
}

static void showImage(ID3D11Device* dev, ID3D11DeviceContext* context, ID3D11Resource* back) {
    for (auto& slot : imageHooks)
        if (auto hook = slot.load()) guard::call("image hook", [&] { hook(dev, context, back); });
}

static void showPostImage(ID3D11Device* dev, ID3D11DeviceContext* context, ID3D11Resource* back) {
    for (auto& slot : postImageHooks)
        if (auto hook = slot.load()) guard::call("post image hook", [&] { hook(dev, context, back); });
}

static void notifyDeviceLost() {
    std::array<void (*)(), 32> copy{};
    int count = 0;
    {
        std::scoped_lock g(resetLock);
        count = resetHookCount;
        copy = resetHooks;
    }
    for (int i = 0; i < count; i++)
        if (copy[i]) guard::call("device lost", [&] { copy[i](); });
}

template <class T>
static void drop(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// 11on12 holds the swapchain buffers until the queue is done with the work that used them; ResizeBuffers
// fails (and the game gives up) while any reference is left.
static void waitGpu() {
    if (!queue) return;
    if (!fence) {
        ID3D12Device* device = nullptr;
        if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device)))) return;
        HRESULT hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        device->Release();
        if (FAILED(hr)) return;
        fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    if (!fenceEvent) return;
    UINT64 value = ++fenceValue;
    if (FAILED(queue->Signal(fence, value)) || fence->GetCompletedValue() >= value) return;
    if (SUCCEEDED(fence->SetEventOnCompletion(value, fenceEvent))) WaitForSingleObject(fenceEvent, 2000);
}

// On dx11 ctx is the game's own immediate context; never call ClearState() on it or we wipe the game's pipeline.
static void dropTargets() {
    drop(rtv11);
    for (auto& b : buffers) {
        drop(b.rtv);
        drop(b.wrapped);
    }
    buffers.clear();
    if (ctx && dx12) {
        ctx->ClearState();
        ctx->Flush();
    }
    if (dx12) waitGpu();
}

static HWND findWindow(IDXGISwapChain* sc) {
    DXGI_SWAP_CHAIN_DESC desc{};
    if (SUCCEEDED(sc->GetDesc(&desc)) && desc.OutputWindow) return desc.OutputWindow;
    IDXGISwapChain1* sc1 = nullptr;
    HWND out = nullptr;
    if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc1)))) {
        sc1->GetHwnd(&out);
        sc1->Release();
    }
    return out;
}

static void once(int& flag, const char* what) {
    if (!std::exchange(flag, 1)) logger::warn("renderer: {}", what);
}

// A D3D12 swapchain hands out the command queue it was made with through GetDevice. Wrapped swapchains (a dxgi.dll
// proxy like OderSo's) may not, then the queue comes from the game's own ExecuteCommandLists calls.
static ID3D12CommandQueue* findQueue(IDXGISwapChain* sc, ID3D12Device* d12) {
    static int noOwn = 0, wrongDevice = 0;
    ID3D12CommandQueue* q = nullptr;
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&q))) && q) return q;
    // the usual case next to another client, so it is no warning
    if (!std::exchange(noOwn, 1)) logger::info("renderer: the swapchain is wrapped by another overlay, taking the game's own direct queue");
    q = seenQueue.load();
    if (!q) return nullptr;
    ID3D12Device* dev = nullptr;
    bool same = SUCCEEDED(q->GetDevice(IID_PPV_ARGS(&dev))) && dev == d12;
    drop(dev);
    if (!same) {
        once(wrongDevice, "queue belongs to another device, looking again");
        if (seenQueue.compare_exchange_strong(q, nullptr)) q->Release();
        return nullptr;
    }
    q->AddRef();
    return q;
}

static const char* swapEffect(DXGI_SWAP_EFFECT e) {
    switch (e) {
    case DXGI_SWAP_EFFECT_FLIP_DISCARD: return "flip discard";
    case DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL: return "flip sequential";
    case DXGI_SWAP_EFFECT_SEQUENTIAL: return "blit sequential";
    default: return "blit discard";
    }
}

// What the game created its swapchain with: tearing has to be allowed here before a Present may ask for it, and a
// waitable swapchain with a low frame latency is how a game shortens its queue for input.
static void describe(IDXGISwapChain* sc) {
    IDXGISwapChain1* sc1 = nullptr;
    if (FAILED(sc->QueryInterface(IID_PPV_ARGS(&sc1)))) return;
    DXGI_SWAP_CHAIN_DESC1 d{};
    const bool known = SUCCEEDED(sc1->GetDesc1(&d));
    sc1->Release();
    if (!known) return;
    const bool waitable = d.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    UINT latency = 0;
    IDXGISwapChain2* sc2 = nullptr;
    if (waitable && SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc2)))) {
        sc2->GetMaximumFrameLatency(&latency);
        sc2->Release();
    }
    logger::info("swapchain: {} buffers, {}, tearing {}, waitable {}, frame latency {}", d.BufferCount, swapEffect(d.SwapEffect),
                 d.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING ? "allowed" : "off", waitable ? "yes" : "no", latency);
}

static IDXGIAdapter3* adapterOf(IDXGISwapChain* sc) {
    IDXGIAdapter3* adapter = nullptr;
    ID3D12Device* d12 = nullptr;
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12)))) {
        const LUID luid = d12->GetAdapterLuid();
        d12->Release();
        IDXGIFactory4* factory = nullptr;
        if (FAILED(sc->GetParent(IID_PPV_ARGS(&factory)))) return nullptr;
        factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter));
        factory->Release();
        return adapter;
    }
    IDXGIDevice* device = nullptr;
    if (!d11 || FAILED(d11->QueryInterface(IID_PPV_ARGS(&device)))) return nullptr;
    IDXGIAdapter* plain = nullptr;
    if (SUCCEEDED(device->GetAdapter(&plain))) {
        plain->QueryInterface(IID_PPV_ARGS(&adapter));
        plain->Release();
    }
    device->Release();
    return adapter;
}

static void watchAdapter(IDXGISwapChain* sc) {
    IDXGIAdapter3* adapter = adapterOf(sc);
    if (!adapter) logger::warn("renderer: no adapter for the video memory budget");
    frames::watch(adapter);
    if (adapter) adapter->Release();
}

static bool setup(IDXGISwapChain* sc) {
    static int noDevice = 0;
    if (client::unloading() || retireAsked || dead) return false;
    HWND win = findWindow(sc);
    if (!win) return false;
    ID3D12Device* d12 = nullptr;
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12)))) {
        ID3D12CommandQueue* q = findQueue(sc, d12);
        queuePending.store(!q, std::memory_order_release);
        if (!q) {
            d12->Release();
            return false;
        }
        drop(queue);
        queue = q;
        IUnknown* queues[] = {queue};
        LARGE_INTEGER began;
        QueryPerformanceCounter(&began);
        HRESULT hr = D3D11On12CreateDevice(d12, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, queues, 1, 0, &d11, &ctx, nullptr);
        d12->Release();
        deviceMs = since(began);
        if (FAILED(hr)) {
            logger::error("D3D11On12CreateDevice failed 0x{:08X}", unsigned(hr));
            return false;
        }
        if (FAILED(d11->QueryInterface(IID_PPV_ARGS(&on12))) || !on12) {
            logger::error("ID3D11On12Device QueryInterface failed");
            return false;
        }
        if (auto* seen = seenQueue.exchange(nullptr)) seen->Release();
        dx12 = true;
    } else if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d11)))) {
        d11->GetImmediateContext(&ctx);
        if (!ctx) return false;
        dx12 = false;
    } else {
        once(noDevice, "swapchain gives neither a d3d12 nor a d3d11 device");
        return false;
    }
    hwnd = win;
    chain = sc;
    logger::info("renderer: {} window={}", dx12 ? "dx12 through 11on12" : "dx11", (void*)hwnd);
    describe(sc);
    watchAdapter(sc);
    ready = ui::init(hwnd, d11, ctx);
    return ready;
}

enum class Owner { Same, OtherWindow, OtherDevice, Unknown };

static IUnknown* identityOf(IUnknown* obj) {
    if (!obj) return nullptr;
    IUnknown* id = nullptr;
    obj->QueryInterface(IID_PPV_ARGS(&id));
    return id;
}

static Owner ownerOf(IDXGISwapChain* sc) {
    if (findWindow(sc) != hwnd) return Owner::OtherWindow;
    ID3D12Device* d12 = nullptr;
    ID3D11Device* d = nullptr;
    IUnknown* nowRaw = nullptr;
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12)))) nowRaw = d12;
    else if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d)))) nowRaw = d;
    ID3D12Device* queueDevice = nullptr;
    IUnknown* mineRaw = nullptr;
    if (dx12 && queue && SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&queueDevice)))) mineRaw = queueDevice;
    if (!dx12) mineRaw = d11;
    IUnknown* nowId = identityOf(nowRaw);
    IUnknown* mineId = identityOf(mineRaw);
    Owner o = !nowId || !mineId ? Owner::Unknown : nowId == mineId ? Owner::Same : Owner::OtherDevice;
    drop(nowId);
    drop(mineId);
    drop(d12);
    drop(d);
    drop(queueDevice);
    return o;
}

// The game makes a new swapchain on some fullscreen and video changes; one for the same window and device is
// taken over.
static void adopt(IDXGISwapChain* sc) {
    dropTargets();
    chain = sc;
    frames::restart();
    logger::info("renderer: took over the game's new swapchain");
    describe(sc);
}

// A new device for the same window (device removed, a graphics mode switch): everything made on the old one is let
// go, and setup runs again on the next frame instead of the overlay staying off for good.
static void rebuild() {
    showImage(nullptr, nullptr, nullptr);
    showPostImage(nullptr, nullptr, nullptr);
    postfx::reset();
    notifyDeviceLost();
    dropTargets();
    ui::unbind();
    if (auto* q = seenQueue.exchange(nullptr)) q->Release();
    queuePending.store(false, std::memory_order_release);
    drop(on12);
    drop(ctx);
    drop(d11);
    drop(queue);
    drop(fence);
    if (fenceEvent) CloseHandle(fenceEvent);
    fenceEvent = nullptr;
    chain = nullptr;
    ready = false;
    setupFailures = 0;
    frames::restart();
    frames::watch(nullptr);
    logger::info("renderer: the game's window has a new device, starting over");
}

static bool follow(IDXGISwapChain* sc) {
    switch (ownerOf(sc)) {
    case Owner::Same:
        adopt(sc);
        return true;
    case Owner::OtherDevice:
        rebuild();
        return false;
    default:
        return false;
    }
}

static bool waitingForQueue() { return queuePending.load(std::memory_order_acquire); }

static bool wrap(IDXGISwapChain* sc, UINT index, Buffer& out) {
    ID3D12Resource* res = nullptr;
    if (FAILED(sc->GetBuffer(index, IID_PPV_ARGS(&res)))) return false;
    D3D11_RESOURCE_FLAGS flags{D3D11_BIND_RENDER_TARGET};
    HRESULT hr = on12->CreateWrappedResource(res, &flags, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT,
                                             IID_PPV_ARGS(&out.wrapped));
    res->Release();
    return SUCCEEDED(hr) && SUCCEEDED(d11->CreateRenderTargetView(out.wrapped, nullptr, &out.rtv));
}


// The first drawn frame builds the menu's shaders and font atlas; together with the device setup this is the one
// pause Facet can add while it attaches, so the log says how long both took.
static void timedFrame(bool& drew) {
    static bool first = true;
    LARGE_INTEGER began;
    QueryPerformanceCounter(&began);
    guard::call("ui frame", [&] { drew = ui::frame(); });
    if (!std::exchange(first, false)) return;
    logger::info("overlay attached: setup {:.1f} ms (11on12 device {:.1f} ms), first frame {:.1f} ms", setupMs, deviceMs,
                 since(began));
}

static void draw(IDXGISwapChain* sc, bool& drew) {
    if (retireAsked && !retired) {
        release();
        retired = true;
        return;
    }
    if (dead) return;
    if (!ready) {
        // ignore windowless helper swapchains without counting them as setup failures
        if (!findWindow(sc)) return;
        if (setupCooldown > 0) {
            setupCooldown--;
            return;
        }
        LARGE_INTEGER began;
        QueryPerformanceCounter(&began);
        if (setup(sc)) {
            setupMs = since(began);
        } else {
            drop(on12);
            drop(ctx);
            drop(d11);
            drop(queue);
            setupCooldown = 30;
            if (waitingForQueue() || client::unloading()) return;
            if (++setupFailures >= 10) {
                logger::error("renderer setup failed {} times, the menu stays off", setupFailures);
                dead = true;
            }
            return;
        }
    }
    if (sc != chain && !follow(sc)) return;
    // a minimized game has nothing to show; under Wine its first overlay frame there stalled for seconds
    if (hwnd && IsIconic(hwnd)) return;
    postfx::setUiPaused(ui::menuOpen() || !input::gameMouse());
    const bool wantPost = postfx::active();
    if (!wantPost) postfx::rest();
    const bool wantUi = ui::wantsFrame();
    if (!wantPost && !wantUi) return;

    if (!dx12) {
        if (!rtv11) {
            ID3D11Texture2D* back = nullptr;
            if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
            HRESULT hr = d11->CreateRenderTargetView(back, nullptr, &rtv11);
            back->Release();
            if (FAILED(hr)) return;
        }
        ID3D11Resource* back = nullptr;
        rtv11->GetResource(&back);
        if (wantUi) showImage(d11, ctx, back);
        if (wantPost && back) {
            guard::call("postfx", [&] {
                postfx::apply(d11, ctx, back, rtv11);
                drew = true;
            });
        }
        if (wantUi) showPostImage(d11, ctx, back);
        if (back) back->Release();
        if (wantUi) {
            ID3D11RenderTargetView* prevRtv = nullptr;
            ID3D11DepthStencilView* prevDsv = nullptr;
            ctx->OMGetRenderTargets(1, &prevRtv, &prevDsv);
            ctx->OMSetRenderTargets(1, &rtv11, nullptr);
            timedFrame(drew);
            ctx->OMSetRenderTargets(1, &prevRtv, prevDsv);
            drop(prevRtv);
            drop(prevDsv);
        }
        return;
    }
    IDXGISwapChain3* sc3 = nullptr;
    if (FAILED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) return;
    UINT idx = sc3->GetCurrentBackBufferIndex();
    sc3->Release();
    if (idx >= 16) return;
    if (buffers.size() <= idx) buffers.resize(idx + 1);
    auto& b = buffers[idx];
    if (!b.wrapped && !wrap(sc, idx, b)) {
        drop(b.rtv);
        drop(b.wrapped);
        return;
    }
    on12->AcquireWrappedResources(&b.wrapped, 1);
    if (wantUi) showImage(d11, ctx, b.wrapped);
    if (wantPost) {
        guard::call("postfx", [&] {
            postfx::apply(d11, ctx, b.wrapped, b.rtv);
            drew = true;
        });
    }
    if (wantUi) {
        showPostImage(d11, ctx, b.wrapped);
        ctx->OMSetRenderTargets(1, &b.rtv, nullptr);
        timedFrame(drew);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
    }
    on12->ReleaseWrappedResources(&b.wrapped, 1);
    ctx->Flush();
}

static bool beforePresent(IDXGISwapChain* sc) {
    // the game hooks count frames by this, also while the overlay is not up or gave up
    if (sc == chain || !chain) mem::nextFrame();
    if (dead && retired) return false;
    bool drew = false;
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    guard::call("present", [&] { draw(sc, drew); });
    QueryPerformanceCounter(&b);
    const double ms = double(b.QuadPart - a.QuadPart) * 1000.0 / double(qpf.QuadPart);
    lastOverlayMs = ms;
    if (sc == chain) {
        frames::present(a, ms, hwnd);
        stalls::frame(hwnd);
    }
    return drew;
}

// The game's VSync stays on in options.txt when the player wants improved input response without VSync, so its
// Presents go out with sync interval 0 instead. The swapchain has no tearing flag, so a newer frame replaces a queued
// one; a driver that forces VSync off can still let the image tear.
static UINT syncFor(IDXGISwapChain* sc, UINT sync) {
    if (sc != chain) return sync;
    const bool on = unsynced.load(std::memory_order_relaxed);
    if (on != unsyncLogged && (!on || sync)) {
        unsyncLogged = on;
        if (on) logger::info("vsync: off through facet, the game asked for sync interval {}", sync);
        else logger::info("vsync: the game's own sync interval again");
    }
    return on ? 0 : sync;
}

static HRESULT presentVia(PresentFn next, IDXGISwapChain* sc, UINT sync, UINT flags) {
    hook::Active active;
    if (inPresent || (flags & DXGI_PRESENT_TEST)) return next(sc, sync, flags);
    inPresent = true;
    beforePresent(sc);
    const UINT sent = syncFor(sc, sync);
    LARGE_INTEGER began;
    QueryPerformanceCounter(&began);
    HRESULT hr = next(sc, sent, flags);
    if (sc == chain) frames::presented(since(began), sync, sent, flags);
    inPresent = false;
    return hr;
}

static HRESULT present1Via(Present1Fn next, IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    hook::Active active;
    if (inPresent || (flags & DXGI_PRESENT_TEST)) return next(sc, sync, flags, params);
    inPresent = true;
    const bool drew = beforePresent(sc);
    // the menu draws outside the rectangles the game marked as changed, so the whole frame goes out
    DXGI_PRESENT_PARAMETERS full{};
    const UINT sent = syncFor(sc, sync);
    LARGE_INTEGER began;
    QueryPerformanceCounter(&began);
    HRESULT hr = next(sc, sent, flags, drew ? &full : params);
    if (sc == chain) frames::presented(since(began), sync, sent, flags);
    inPresent = false;
    return hr;
}

static void beforeResize(IDXGISwapChain* sc) {
    if (!retireAsked && !dead && sc == chain)
        guard::call("resize", [] {
            postfx::reset();
            dropTargets();
        });
}

static HRESULT resizeVia(ResizeFn next, IDXGISwapChain* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    hook::Active active;
    if (inResize) return next(sc, count, w, h, fmt, flags);
    inResize = true;
    beforeResize(sc);
    HRESULT hr = next(sc, count, w, h, fmt, flags);
    inResize = false;
    return hr;
}

static HRESULT resize1Via(Resize1Fn next, IDXGISwapChain3* sc, UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags,
                          const UINT* nodes, IUnknown* const* queues) {
    hook::Active active;
    if (inResize) return next(sc, count, w, h, fmt, flags, nodes, queues);
    inResize = true;
    beforeResize(sc);
    HRESULT hr = next(sc, count, w, h, fmt, flags, nodes, queues);
    inResize = false;
    return hr;
}

static HRESULT WINAPI present(IDXGISwapChain* sc, UINT sync, UINT flags) { return presentVia(oPresent, sc, sync, flags); }
static HRESULT WINAPI present1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    return present1Via(oPresent1, sc, sync, flags, p);
}
static HRESULT WINAPI resize(IDXGISwapChain* sc, UINT c, UINT w, UINT h, DXGI_FORMAT f, UINT fl) { return resizeVia(oResize, sc, c, w, h, f, fl); }
static HRESULT WINAPI resize1(IDXGISwapChain3* sc, UINT c, UINT w, UINT h, DXGI_FORMAT f, UINT fl, const UINT* n, IUnknown* const* q) {
    return resize1Via(oResize1, sc, c, w, h, f, fl, n, q);
}

// Overlays and other clients sometimes put the first bytes of dxgi's Present back, which silently removes an
// inline hook. The swapchain table is patched as well; the thread-local flags keep a frame from being drawn twice.
struct Slot {
    void** at = nullptr;
    void* original = nullptr;
    void* detour = nullptr;
    bool patched = false;
};
static Slot sPresent, sPresent1, sResize, sResize1;

static HRESULT WINAPI presentTable(IDXGISwapChain* sc, UINT sync, UINT flags) {
    return presentVia(reinterpret_cast<PresentFn>(sPresent.original), sc, sync, flags);
}
static HRESULT WINAPI present1Table(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* p) {
    return present1Via(reinterpret_cast<Present1Fn>(sPresent1.original), sc, sync, flags, p);
}
static HRESULT WINAPI resizeTable(IDXGISwapChain* sc, UINT c, UINT w, UINT h, DXGI_FORMAT f, UINT fl) {
    return resizeVia(reinterpret_cast<ResizeFn>(sResize.original), sc, c, w, h, f, fl);
}
static HRESULT WINAPI resize1Table(IDXGISwapChain3* sc, UINT c, UINT w, UINT h, DXGI_FORMAT f, UINT fl, const UINT* n, IUnknown* const* q) {
    return resize1Via(reinterpret_cast<Resize1Fn>(sResize1.original), sc, c, w, h, f, fl, n, q);
}

static std::mutex tableLock;
static bool tablesWanted = false;

static void locate(void* object, int index, void* detour, Slot& slot) {
    slot.at = *static_cast<void***>(object) + index;
    slot.detour = detour;
}

static void patch(Slot& slot) {
    DWORD old = 0;
    if (!slot.at || slot.patched || !VirtualProtect(slot.at, sizeof(void*), PAGE_READWRITE, &old)) return;
    // The original is in the record before the table points at the detour: a Present on the render thread can
    // enter the table detour the moment the entry changes.
    for (;;) {
        void* current = *static_cast<void* volatile*>(slot.at);
        InterlockedExchangePointer(&slot.original, current);
        if (InterlockedCompareExchangePointer(slot.at, slot.detour, current) == current) break;
    }
    slot.patched = true;
    VirtualProtect(slot.at, sizeof(void*), old, &old);
}

// The original stays in the slot record: a thread that read the table entry just before it was put back still
// enters the table detour and calls through it. A slot someone else patched over Facet's stays as it is.
static bool restore(Slot& slot) {
    if (!slot.patched) return true;
    bool free = false;
    DWORD old = 0;
    if (VirtualProtect(slot.at, sizeof(void*), PAGE_READWRITE, &old)) {
        void* prev = InterlockedCompareExchangePointer(slot.at, slot.original, slot.detour);
        free = prev == slot.detour || prev == slot.original;
        VirtualProtect(slot.at, sizeof(void*), old, &old);
    }
    slot.patched = !free;
    return free;
}

void tables(bool on) {
    std::scoped_lock g(tableLock);
    tablesWanted = on;
    for (Slot* slot : {&sPresent, &sResize, &sPresent1, &sResize1}) {
        if (on) patch(*slot);
        else restore(*slot);
    }
}

bool unhookTables() {
    std::scoped_lock g(tableLock);
    bool free = restore(sPresent);
    free &= restore(sPresent1);
    free &= restore(sResize);
    free &= restore(sResize1);
    return free;
}

void onImage(ImageHook hook) {
    for (auto& slot : imageHooks)
        if (slot.load() == hook) return;
    for (auto& slot : imageHooks) {
        ImageHook empty = nullptr;
        if (slot.compare_exchange_strong(empty, hook)) return;
    }
    logger::warn("dx::onImage limit reached");
}

void onPostImage(ImageHook hook) {
    for (auto& slot : postImageHooks)
        if (slot.load() == hook) return;
    for (auto& slot : postImageHooks) {
        ImageHook empty = nullptr;
        if (slot.compare_exchange_strong(empty, hook)) return;
    }
    logger::warn("dx::onPostImage limit reached");
}

void unsync(bool on) { unsynced.store(on, std::memory_order_relaxed); }

void onDeviceLost(void (*hook)()) {
    if (!hook) return;
    std::scoped_lock g(resetLock);
    for (int i = 0; i < resetHookCount; i++)
        if (resetHooks[i] == hook) return;
    if (resetHookCount < int(resetHooks.size())) resetHooks[resetHookCount++] = hook;
    else logger::warn("dx::onDeviceLost limit reached");
}

// Unload takes the overlay down on the render thread, between two of the game's frames. A game that presents
// nothing for a while (minimised) leaves it to release() from Facet's thread.
bool retire(unsigned timeoutMs) {
    retireAsked = true;
    for (ULONGLONG end = GetTickCount64() + timeoutMs; !retired && GetTickCount64() < end;) Sleep(5);
    return retired;
}

void release() {
    dead = true;
    queuePending.store(false, std::memory_order_release);
    for (auto& slot : imageHooks)
        if (auto hook = slot.exchange(nullptr)) guard::call("image hook", [&] { hook(nullptr, nullptr, nullptr); });
    for (auto& slot : postImageHooks)
        if (auto hook = slot.exchange(nullptr)) guard::call("post image hook", [&] { hook(nullptr, nullptr, nullptr); });
    postfx::reset();
    notifyDeviceLost();
    dropTargets();
    if (auto* q = seenQueue.exchange(nullptr)) q->Release();
    ui::shutdown();
    drop(on12);
    drop(ctx);
    drop(d11);
    drop(queue);
    drop(fence);
    if (fenceEvent) CloseHandle(fenceEvent);
    fenceEvent = nullptr;
    chain = nullptr;
    ready = false;
    frames::watch(nullptr);
}

static void STDMETHODCALLTYPE execute(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists) {
    hook::Active active;
    if (queuePending.load(std::memory_order_relaxed) && !seenQueue.load(std::memory_order_relaxed) && !dead) {
        guard::call("execute", [&] {
            if (q->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
            ID3D12CommandQueue* none = nullptr;
            q->AddRef();
            if (!seenQueue.compare_exchange_strong(none, q)) q->Release();
        });
    }
    oExecute(q, n, lists);
}

static void hookQueue() {
    ID3D12Device* d12 = nullptr;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d12)))) {
        logger::warn("probe d3d12 device failed, the queue comes only from the swapchain");
        return;
    }
    D3D12_COMMAND_QUEUE_DESC qd{};
    ID3D12CommandQueue* q = nullptr;
    if (SUCCEEDED(d12->CreateCommandQueue(&qd, IID_PPV_ARGS(&q)))) {
        hook::create("ExecuteCommandLists", hook::vfunc(q, 10), execute, &oExecute);
        q->Release();
    }
    d12->Release();
}

static LRESULT CALLBACK dummyProc(HWND w, UINT m, WPARAM wp, LPARAM lp) { return DefWindowProcW(w, m, wp, lp); }

bool install() {
    QueryPerformanceFrequency(&qpf);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = dummyProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FacetProbe";
    RegisterClassExW(&wc);
    HWND tmp = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = tmp;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* dc = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &dc);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &sd, &sc, &dev, nullptr, &dc);
    if (FAILED(hr)) {
        logger::error("probe swapchain failed 0x{:08X}", unsigned(hr));
        DestroyWindow(tmp);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    bool ok = hook::create("Present", hook::vfunc(sc, 8), present, &oPresent) &&
              hook::create("ResizeBuffers", hook::vfunc(sc, 13), resize, &oResize);
    IDXGISwapChain1* sc1 = nullptr;
    bool hasSc1 = ok && SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc1)));
    if (hasSc1) hook::create("Present1", hook::vfunc(sc1, 22), present1, &oPresent1);
    IDXGISwapChain3* sc3 = nullptr;
    bool hasSc3 = ok && SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc3)));
    if (hasSc3) hook::create("ResizeBuffers1", hook::vfunc(sc3, 39), resize1, &oResize1);
    if (ok) {
        hookQueue();
        // the table entries are patched by tables() once the hooks are in, and only where no client hooks from them
        locate(sc, 8, reinterpret_cast<void*>(presentTable), sPresent);
        locate(sc, 13, reinterpret_cast<void*>(resizeTable), sResize);
        if (hasSc1) locate(sc1, 22, reinterpret_cast<void*>(present1Table), sPresent1);
        if (hasSc3) locate(sc3, 39, reinterpret_cast<void*>(resize1Table), sResize1);
    }
    if (sc1) sc1->Release();
    if (sc3) sc3->Release();
    sc->Release();
    dc->Release();
    dev->Release();
    DestroyWindow(tmp);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    bool enabled = ok && hook::enableAll();
    if (enabled) {
        std::scoped_lock g(tableLock);
        if (tablesWanted) {
            for (Slot* slot : {&sPresent, &sResize, &sPresent1, &sResize1}) patch(*slot);
        }
    }
    return enabled;
}

HWND window() { return hwnd; }
double overlayMs() { return lastOverlayMs; }

}
