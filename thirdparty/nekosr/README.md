# NekoSR

The engine name for the PhaseLab 7.1 analytical upscaler. The embedded SPIR-V and DXIL come from the same SDK revision used in the standalone GPU tests. This directory contains the SDK implementation and shader sources. The integration in servers/rendering/renderer_rd/effects/nekosr.cpp schedules native commands inside the RenderingDevice graph.

## Build

Use the normal Godot build. No new shader compiler, runtime DLL, model or inference dependency is needed. The effects SCsub enables C++ exceptions locally for the SDK. Vulkan shares the engine loader. The D3D12 bridge resolves serialization through the already loaded runtime and explicitly supplies typed SRVs and an RGBA16F UAV for Godot typeless images.

Only when modifying shaders, regenerate both shaders.inl and d3d12/dxil.inl. Set PL_GLSLANG to the absolute path of the @webgpu/glslang 0.0.15 dist/node-devel/glslang.js file. Build d3d12/translate.cpp against SPIRV-Cross vulkan-sdk-1.4.309.0 with the HLSL and GLSL backends. Place translate.exe in a working directory and run python d3d12/convert.py WORK_DIRECTORY from this folder with Node.js, Python 3 and DXC available. Keep the same flags for both backends and rerun the engine test.

## Runtime

Select Forward+ and Viewport.SCALING_3D_MODE_NEKOSR (7). On Windows also set rendering/scaling_3d/mode.windows to 7. Direct3D 12 requires enhanced barriers for the render graph to transition the native callback resources. The global rendering/scaling_3d/nekosr_mode values are 0 Pair6, 1 Layer6, 2 Guard6 and 3 Fast6. Start with 0. Layer6 copies the scene after PRE_TRANSPARENT and before raster transparency, so later full-screen compositing also enters its difference signal. With 3D MSAA it uses Pair6. Guard6 uses a local color constraint. Fast6 changes history budgets near moving depth boundaries.

The supported path is a single full-size perspective view with opaque background, RGBA16F scene/output and reversed depth. Orthographic, transparent background, partial render regions, multiview and unsupported devices use the existing fallback. The PT path supplies its own motion, raster uses a separate RG16F texture to complete missing camera motion. Each view has independent history. A focal length ratio over 1.25 or an off-axis shift over 0.5 NDC units in a single frame, camera or scenario switch, skipped render, gap above 250 ms, translation over 10 world units per frame or forward direction change above 60 degrees resets it. Temporal history is recreated on render buffer configuration changes. Continuous small zoom and clip-plane changes retain history. Returning to the FSR2 fallback after an interruption resets its history. SDK internal metering is independent of Godot display exposure.

## Regression

Run the built editor in game mode with --path misc/tests/nekosr --rendering-driver d3d12 --verbose and repeat with vulkan. Check for all four reset mode messages and SUMMARY effect=true clean=6 failed=false, no errors and a successful exit. Expected warnings cover the MSAA substitution and orthographic fallback. The test deliberately disables the driver pipeline cache inside its own project for Intel Arc Vulkan startup compatibility.
