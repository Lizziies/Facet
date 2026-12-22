#pragma once

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Resource;
struct ID3D11RenderTargetView;

// Single-pass DX11 post-processing stage combining Motion Blur and Saturation.
// Runs on the render thread after ItemIcons capture and before Frost/ImGui so menu & HUD stay crisp.
// Zero cost when both modules are off; saves & restores all D3D11 pipeline state so DX11 Minecraft stays intact.
namespace postfx {

// Precompiles the tiny HLSL shaders on Facet's boot thread so enabling a module never hitches Present.
void prepare();

// Fast lock-free check; decoupled from ui::wantsFrame() so PostFx does not force ImGui frames.
bool active();

// strength 0..1 (mapped safely to dt-normalized EMA blend), maxAlpha 0.35..0.78, centerClear 0..1 (keeps crosshair crisp)
void setMotionBlur(bool enabled, float strength, float maxAlpha = 0.78f, float centerClear = 0.f, bool pauseInUi = false);
void setUiPaused(bool paused);
void setSaturation(bool enabled, float saturation, float contrast, float vibrance);

// Render thread only: composites directly into `rtv` using `back` as source copy.
void apply(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Resource* back, ID3D11RenderTargetView* rtv);

// Render thread only: drops swapchain-sized textures on resize or device loss.
void reset();

// Render thread only: frees the pass's textures once both modules are off.
void rest();

}
