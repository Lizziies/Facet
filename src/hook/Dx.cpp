#include "Dx.hpp"
#include "Hook.hpp"
#include "core/Config.hpp"
#include "core/Lang.hpp"
#include "core/Guard.hpp"
#include "core/Log.hpp"
#include "game/Memory.hpp"
#include "ui/Ui.hpp"

#include <d3d11.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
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

static ID3D11Device* d11 = nullptr;
static ID3D11DeviceContext* ctx = nullptr;
static ID3D11On12Device* on12 = nullptr;
static ID3D12CommandQueue* queue = nullptr;
// first direct queue the game submits work on; used when the swapchain won't hand out its own queue
static std::atomic<ID3D12CommandQueue*> seenQueue{nullptr};
static bool queuePending = false;
static IDXGISwapChain* chain = nullptr;
static bool ready = false;
static int setupFailures = 0;
static int setupCooldown = 0;

struct Buffer {
    ID3D11Resource* wrapped = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
};
static std::vector<Buffer> buffers;
static std::atomic<ImageHook> imageHook{nullptr};
static ID3D11RenderTargetView* rtv11 = nullptr;

static ID3D12Fence* fence = nullptr;
static HANDLE fenceEvent = nullptr;
static UINT64 fenceValue = 0;
static LARGE_INTEGER qpf{};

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

// On dx11 ctx is the game's own immediate context, which only the game's render thread may use.
static void dropTargets() {
    drop(rtv11);
    for (auto& b : buffers) {
        drop(b.rtv);
        drop(b.wrapped);
    }
    buffers.clear();
    if (ctx && (dx12 || inPresent || inResize)) {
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
    once(noOwn, "swapchain gives no queue, waiting for the game's direct queue");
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

static bool setup(IDXGISwapChain* sc) {
    static int noDevice = 0;
    ID3D12Device* d12 = nullptr;
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12)))) {
        ID3D12CommandQueue* q = findQueue(sc, d12);
        queuePending = !q;
        if (!q) {
            d12->Release();
            return false;
        }
        drop(queue);
        queue = q;
        IUnknown* queues[] = {queue};
        HRESULT hr = D3D11On12CreateDevice(d12, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, queues, 1, 0, &d11, &ctx, nullptr);
        d12->Release();
        if (FAILED(hr)) {
            logger::error("D3D11On12CreateDevice failed 0x{:08X}", unsigned(hr));
            return false;
        }
        d11->QueryInterface(IID_PPV_ARGS(&on12));
        dx12 = true;
    } else if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d11)))) {
        d11->GetImmediateContext(&ctx);
        dx12 = false;
    } else {
        once(noDevice, "swapchain gives neither a d3d12 nor a d3d11 device");
        return false;
    }
    hwnd = findWindow(sc);
    chain = sc;
    logger::info("renderer: {} window={}", dx12 ? "dx12 through 11on12" : "dx11", (void*)hwnd);
    ready = ui::init(hwnd, d11, ctx);
    return ready;
}

enum class Owner { Same, OtherWindow, OtherDevice, Unknown };

static Owner ownerOf(IDXGISwapChain* sc) {
    if (findWindow(sc) != hwnd) return Owner::OtherWindow;
    IUnknown* now = nullptr;
    IUnknown* mine = nullptr;
    ID3D12Device* d12 = nullptr;
    ID3D11Device* d = nullptr;
    if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d12)))) now = d12;
    else if (SUCCEEDED(sc->GetDevice(IID_PPV_ARGS(&d)))) now = d;
    ID3D12Device* queueDevice = nullptr;
    if (dx12 && queue && SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&queueDevice)))) mine = queueDevice;
    if (!dx12) mine = d11;
    Owner o = !now || !mine ? Owner::Unknown : now == mine ? Owner::Same : Owner::OtherDevice;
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
    logger::info("renderer: took over the game's new swapchain");
}

// A new device for the same window (device removed, a graphics mode switch): everything made on the old one is let
// go, and setup runs again on the next frame instead of the overlay staying off for good.
static void rebuild() {
    if (auto hook = imageHook.load()) guard::call("image hook", [&] { hook(nullptr, nullptr, nullptr); });
    dropTargets();
    ui::unbind();
    if (auto* q = seenQueue.exchange(nullptr)) q->Release();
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

static bool waitingForQueue() { return queuePending; }

static bool wrap(IDXGISwapChain* sc, UINT index, Buffer& out) {
    ID3D12Resource* res = nullptr;
    if (FAILED(sc->GetBuffer(index, IID_PPV_ARGS(&res)))) return false;
    D3D11_RESOURCE_FLAGS flags{D3D11_BIND_RENDER_TARGET};
    HRESULT hr = on12->CreateWrappedResource(res, &flags, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_PRESENT,
                                             IID_PPV_ARGS(&out.wrapped));
    res->Release();
    return SUCCEEDED(hr) && SUCCEEDED(d11->CreateRenderTargetView(out.wrapped, nullptr, &out.rtv));
}

static void draw(IDXGISwapChain* sc) {
    if (retireAsked && !retired) {
        release();
        retired = true;
        return;
    }
    if (dead) return;
    if (!ready) {
        if (setupCooldown > 0) {
            setupCooldown--;
            return;
        }
        if (!setup(sc)) {
            drop(on12);
            drop(ctx);
            drop(d11);
            setupCooldown = 30;
            if (waitingForQueue()) return;
            if (++setupFailures >= 10) {
                logger::error("renderer setup failed {} times, the menu stays off", setupFailures);
                dead = true;
            }
            return;
        }
    }
    if (sc != chain && !follow(sc)) return;
    mem::nextFrame();
    config::tick();
    i18n::tick();
    if (!ui::wantsFrame()) return;

    if (!dx12) {
        if (!rtv11) {
            ID3D11Texture2D* back = nullptr;
            if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&back)))) return;
            HRESULT hr = d11->CreateRenderTargetView(back, nullptr, &rtv11);
            back->Release();
            if (FAILED(hr)) return;
        }
        if (auto hook = imageHook.load()) {
            ID3D11Resource* back = nullptr;
            rtv11->GetResource(&back);
            guard::call("image hook", [&] { hook(d11, ctx, back); });
            if (back) back->Release();
        }
        ctx->OMSetRenderTargets(1, &rtv11, nullptr);
        ui::frame();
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
    if (auto hook = imageHook.load()) guard::call("image hook", [&] { hook(d11, ctx, b.wrapped); });
    ctx->OMSetRenderTargets(1, &b.rtv, nullptr);
    guard::call("ui frame", [] { ui::frame(); });
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    on12->ReleaseWrappedResources(&b.wrapped, 1);
    ctx->Flush();
}

// once a minute the log gets the frame rate and what the overlay costs, so a slower feel can be measured
static void account(LARGE_INTEGER start, double ms) {
    static LARGE_INTEGER since{};
    static int frames = 0;
    static double total = 0.0, worst = 0.0;
    if (!since.QuadPart) since = start;
    frames++;
    total += ms;
    worst = std::max(worst, ms);
    double seconds = double(start.QuadPart - since.QuadPart) / double(qpf.QuadPart);
    if (seconds < 60.0) return;
    logger::info("frames: {:.0f} fps, overlay {:.2f} ms average, {:.2f} ms worst", frames / seconds, total / frames, worst);
    since = start;
    frames = 0;
    total = worst = 0.0;
}

static void beforePresent(IDXGISwapChain* sc, UINT flags) {
    if (flags & DXGI_PRESENT_TEST) return;
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    guard::call("present", [&] { draw(sc); });
    QueryPerformanceCounter(&b);
    lastOverlayMs = double(b.QuadPart - a.QuadPart) * 1000.0 / double(qpf.QuadPart);
    if (sc == chain) account(a, lastOverlayMs);
}

static HRESULT presentVia(PresentFn next, IDXGISwapChain* sc, UINT sync, UINT flags) {
    hook::Active active;
    if (inPresent) return next(sc, sync, flags);
    inPresent = true;
    beforePresent(sc, flags);
    HRESULT hr = next(sc, sync, flags);
    inPresent = false;
    return hr;
}

static HRESULT present1Via(Present1Fn next, IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    hook::Active active;
    if (inPresent) return next(sc, sync, flags, params);
    inPresent = true;
    beforePresent(sc, flags);
    // the menu draws outside the rectangles the game marked as changed, so the whole frame goes out
    DXGI_PRESENT_PARAMETERS full{};
    HRESULT hr = next(sc, sync, flags, sc == chain && ready && ui::drewLastFrame() ? &full : params);
    inPresent = false;
    return hr;
}

static void beforeResize(IDXGISwapChain* sc) {
    if (sc == chain) guard::call("resize", [] { dropTargets(); });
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

static void patch(void* object, int index, void* detour, Slot& slot) {
    void** at = *static_cast<void***>(object) + index;
    DWORD old = 0;
    if (!VirtualProtect(at, sizeof(void*), PAGE_READWRITE, &old)) return;
    slot = {at, *at, detour};
    *at = detour;
    VirtualProtect(at, sizeof(void*), old, &old);
}

// The original stays in the slot record: a thread that read the table entry just before it was put back still
// enters the table detour and calls through it.
static bool restore(Slot& slot) {
    if (!slot.at) return true;
    bool free = false;
    DWORD old = 0;
    if (VirtualProtect(slot.at, sizeof(void*), PAGE_READWRITE, &old)) {
        if (*slot.at == slot.detour) *slot.at = slot.original;
        free = *slot.at == slot.original;
        VirtualProtect(slot.at, sizeof(void*), old, &old);
    }
    slot.at = nullptr;
    return free;
}

bool unhookTables() {
    bool free = restore(sPresent);
    free &= restore(sPresent1);
    free &= restore(sResize);
    free &= restore(sResize1);
    return free;
}

void onImage(ImageHook hook) { imageHook = hook; }

// Unload takes the overlay down on the render thread, between two of the game's frames. A game that presents
// nothing for a while (minimised) leaves it to release() from Facet's thread.
bool retire(unsigned timeoutMs) {
    retireAsked = true;
    for (ULONGLONG end = GetTickCount64() + timeoutMs; !retired && GetTickCount64() < end;) Sleep(5);
    return retired;
}

void release() {
    dead = true;
    if (auto hook = imageHook.exchange(nullptr)) guard::call("image hook", [&] { hook(nullptr, nullptr, nullptr); });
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
}

static void STDMETHODCALLTYPE execute(ID3D12CommandQueue* q, UINT n, ID3D12CommandList* const* lists) {
    hook::Active active;
    if (!seenQueue.load(std::memory_order_relaxed) && !dead) {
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
    if (ok) {
        patch(sc, 8, reinterpret_cast<void*>(presentTable), sPresent);
        patch(sc, 13, reinterpret_cast<void*>(resizeTable), sResize);
    }
    IDXGISwapChain1* sc1 = nullptr;
    if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc1)))) {
        hook::create("Present1", hook::vfunc(sc1, 22), present1, &oPresent1);
        patch(sc1, 22, reinterpret_cast<void*>(present1Table), sPresent1);
        sc1->Release();
    }
    IDXGISwapChain3* sc3 = nullptr;
    if (SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&sc3)))) {
        hook::create("ResizeBuffers1", hook::vfunc(sc3, 39), resize1, &oResize1);
        patch(sc3, 39, reinterpret_cast<void*>(resize1Table), sResize1);
        sc3->Release();
    }
    hookQueue();
    sc->Release();
    dc->Release();
    dev->Release();
    DestroyWindow(tmp);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok && hook::enableAll();
}

HWND window() { return hwnd; }
double overlayMs() { return lastOverlayMs; }

}
