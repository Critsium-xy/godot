# NekoSR

The engine name for the PhaseLab 7.1 analytical upscaler. The Godot integration extends the standalone SDK shaders with orthographic depth, scene alpha, coverage and camera luminance. This directory contains the SDK implementation and shader sources. The integration in servers/rendering/renderer_rd/effects/nekosr.cpp schedules native commands inside the RenderingDevice graph.

## Build

Use the normal Godot build. No new shader compiler, runtime DLL, model or inference dependency is needed. The effects SCsub enables C++ exceptions locally for the SDK. Vulkan shares the engine loader. The D3D12 bridge resolves serialization through the already loaded runtime and explicitly supplies typed SRVs and an RGBA16F UAV for Godot typeless images.

Only when modifying shaders, regenerate both shaders.inl and d3d12/dxil.inl. Set PL_GLSLANG to the absolute path of the @webgpu/glslang 0.0.15 dist/node-devel/glslang.js file. Build d3d12/translate.cpp against SPIRV-Cross vulkan-sdk-1.4.309.0 with the HLSL and GLSL backends. Place translate.exe in a working directory and run python d3d12/convert.py WORK_DIRECTORY from this folder with Node.js, Python 3 and DXC available. Keep the same flags for both backends and rerun the engine test.

## Runtime

Use Forward+ with Vulkan or Direct3D 12. The D3D12 native callback requires enhanced barriers. Select Viewport.SCALING_3D_MODE_NEKOSR (7). On Windows set rendering/scaling_3d/mode.windows to 7 too. Set rendering/scaling_3d/nekosr_mode for the project or viewport.nekosr_mode per viewport. Use -1 on a viewport to inherit the project setting.

| Value | Preset | Motion reconstruction |
| --- | --- | --- |
| 4 | Default | Fixed grid uses up to five previous frames at low speed and three at higher speeds, one tap per frame |
| 5 | Performance | Fixed grid uses up to three previous frames at low speed and two at higher speeds, one tap per frame |
| 6 | Quality | Fixed grid uses up to seven previous frames at low speed and four at higher speeds, with a second tap at higher speeds |

Earlier projects can still load Pair6 (0), Layer6 (1), Guard6 (2) and Fast6 (3). These compatibility paths are hidden from new selections. The project default remains 4.

All three presets reuse the existing eight-slot history and output cache. Single-view NekoSR visits the same eight Halton positions in the order 0, 2, 1, 7, 6, 3, 4, 5 (zero based). This spreads the reprojected samples during near-axis pans without altering the phase count or the shared camera jitter array. Other temporal scalers keep their usual order. The input pass compares the outgoing slot before overwriting it, only when the old dimensions and jitter match. A matching neighborhood over consecutive frames enables reconstruction from all eight phases. The low depth bit marks a match on opaque backgrounds. Bit 8 serves the same purpose when bits 0 to 7 store coverage. The static kernel broadens smoothly from 80% to 100% input scale to approximate pixel coverage at native resolution. Mixed input sizes use a specialized kernel that reprojects into each historical grid. Both paths share the coverage and sharpening outputs with the earlier modes. PT uses direct motion and a zero composition hint when the optional mask is absent.

When all active input grids share one size, Default, Performance and Quality use the same fixed-grid reconstruction algorithm with the sampling budgets above. Up to 0.7 input pixels per frame they project the current motion over the window and fetch the nearest sample per phase. At higher speeds they follow the velocity chain. The shared filter compensates for bilinear blur and bounds reprojected color using the local history range. An isolated phase can miss fine detail. The filter reduces history when the previous color leaves the current footprint and depth or lighting changes support the difference. It also checks whether a new light exceeds the previous color range. Very fast motion further limits the window. During a resolution transition, the mixed-extent kernels retain the existing budgets of five, four and seven prior frames for Default, Performance and Quality respectively.

An apparently uniform footprint can be a missed thin foreground surface. The slow fixed-grid path tests this case only with weak lighting and transparency signals. To use the extended window, the current uniform background and an older matching background must surround a nearer observation in time. Every contributing nearer sample must share the local motion. If verification fails, keep the normal one-step estimate with its original motion and transparency checks. This avoids erasing the line during camera acceleration. A removed transparent layer blocks recovery. Counting foreground hits can toggle the entire estimate as a jitter cycle passes through a dense cluster of samples. Instead, the newest nearer observation controls the blend with the current background. The extended estimate receives 62.5% after one missed phase, 25% after two and zero from the third miss. Recursive color also loses weight as evidence ages. This can leave a short residual when an isolated line genuinely disappears. On mixed grids Default and Quality retain two taps per frame and Performance retains one.

Keep phase integration and recursive history in scene-linear RGB. Compressing highlights before averaging can erase thin emissive details when the exposure meter sees a mostly dark image. The light pass still compares exposure-adjusted luminance. A filtered change vote constrains outliers even on high-frequency detail where raw sample admission discounts the vote.

Unlocked stationary pixels accumulate the current observations with recursive feedback only. On loss of an exact lock all three presets discard the cached value immediately, so old phase taps cannot reintroduce the removed surface. Flat regions limit the influence of feedback when brightness changes. An unchanged transparent layer can enter the lock, provided the packed observations repeat. The existing mixed-size path remains active until the last differently sized grid leaves the history.

With scene reactivity enabled on opaque viewports, each current preset records the presence of a transparent layer in bit 1 of the packed depth. When the layer disappears, covered taps are excluded and the nearest previous covered sample releases recursive history. The flag is disabled when the low byte contains coverage. Uniform areas can skip tracing when both reprojected grids agree with the current footprint. A repeated static phase can reuse its packed color while stability is unchanged. At age 7 the mass bits temporarily hold the stability setting in hundredths. A locked sample must never be interpreted as a regular feedback weight. Other settings force recomputation. No additional per-view buffers are required.

Set viewport.nekosr_stability between 0 (detail) and 1 (stability). New viewports take the project value rendering/scaling_3d/nekosr_stability, initially 0.5. This control changes filter width and history weights without invalidating the history. For all three fixed-grid presets, 0.5 enables the full motion-coherent filter. Higher values further increase history retention and reduce high-frequency compensation. Modes 0 to 3 ignore it.

Layer6 takes a snapshot after PRE_TRANSPARENT. Raster MSAA resolves its multisampled scene into a dedicated texture. PT uses its single-sample output directly. Any later composition, including clouds drawn after MSAA resolve, enters the current layer. Raster motion decoding fills missing camera vectors. PT supplies its own motion.

A full, single-view RGBA16F scene supports perspective and orthographic reverse Z. The orthographic path converts depth with an affine mapping. The raster and PT paths supply reactive alpha on opaque-background viewports. Transparent backgrounds use alpha for coverage instead. Coverage occupies the low eight depth mantissa bits in history. The resolve follows up to four coverage samples and bounds them by the current footprint. A separate sharpening pass preserves alpha. Set Viewport.nekosr_sharpness to -1 to follow Viewport.fsr_sharpness (default). An explicit range from 0 to 2 maps to a limited strength from 0.18 to 0. The last adapted camera luminance and exposure scale drive contrast classification when available. The SDK uses internal metering otherwise. Tonemapping remains in the engine.

Partial regions, multiview, unsupported devices and failed resource validation use the existing Forward+ FSR2 fallback. Editor and game builds must use matching custom export templates.

## History and diagnostics

Set viewport.nekosr_max_scale to the largest expected input fraction before the first render. A value of zero uses the current scale. Within the reservation, change viewport.scaling_3d_scale normally. Godot recreates size-dependent scene textures, while the SDK keeps its history, per-frame offsets and capacity. A larger input grows the allocation and restarts history. A smaller input keeps the high-water allocation. Changing output resolution or leaving NekoSR releases it after the last GPU reference retires. Compatible contexts share immutable pipelines on the same device and render thread.

Camera or scenario switches, skipped frames, mode changes, MSAA changes, projection type changes and large camera jumps reset accumulation. Small zoom changes retain it. Call viewport.reset_nekosr_history() on discontinuities known to gameplay.

    var vp := get_viewport()
    vp.scaling_3d_mode = Viewport.SCALING_3D_MODE_NEKOSR
    vp.nekosr_mode = 4
    vp.nekosr_stability = 0.5
    vp.nekosr_sharpness = 0.2
    vp.nekosr_max_scale = 0.75
    vp.scaling_3d_scale = 0.5
    RenderingServer.viewport_set_measure_render_time(vp.get_viewport_rid(), true)
    for i in range(8):
        await RenderingServer.frame_post_draw
    print(vp.get_nekosr_stats())

GPU timestamps exclude unrelated transparency draws and arrive after frame retirement. Native memory counts Vulkan allocation requirements or D3D12 committed buffer allocations, including upload and sharpening buffers. RD buffer and total statistics include those allocations until retirement. Per-view texture_bytes is an estimate for extra RG16F motion, RGBA8 composition and RGBA16F opaque textures. The counters exclude driver pipeline and descriptor overhead. See the Viewport documentation for individual keys.

Run the regression in misc/tests/nekosr on each target device before release.
