# NekoSR regression

Run from the repository root with a graphical Forward+ device. Keep the window at 960 by 540. The test project disables ray tracing and the pipeline cache for Intel Vulkan startup compatibility.

    godot --path misc/tests/nekosr --rendering-driver vulkan --verbose
    godot --path misc/tests/nekosr --rendering-driver d3d12 --verbose

Require exit code zero and SUMMARY effect=true clean=6 failed=false. Verify the requested API appears in the NekoSR HDR message, reset messages appear for all three presets and all four legacy modes, and there are no errors or resets between ZOOM begin and ZOOM end. A fallback to another API invalidates the run.

The scene compares two independent views before and after removing a translucent object. Frames 30 through 35 must match byte for byte in RGB8. It exercises camera cuts, continuous zoom, orthographic projection, MSAA, FSR2 switching and viewport destruction. The additional checks cover per-view mode selection, explicit reset, sharpening, pipeline reuse, delayed GPU timestamps, memory, dynamic resolution, camera exposure and allocation growth. A transparent SubViewport checks clear, translucent and solid coverage, including a moving orthographic camera with legacy Layer6 and all three presets under MSAA. Require PRESET_CHECK for modes 4, 5 and 6. The checks cover stability, external exposure, the independent sharpening override and legacy fallback, mixed input sizes and an explicit history reset. At native scale, the project selects Quality and per-viewport overrides select Default and Performance. Finally the test disables rendering and requires zero draws during 24 idle process frames after pending work drains.

Require SCALE_CHECK for modes 4 through 6 and QUALITY_SCALE_CHECK completed. This exercises transitions between fixed and mixed input grids, including static history, non-hundredth stability values, sharpening and auto-exposure without a history reset or reallocation.

## History and radiance

Run the dedicated history scene with the same 960 by 540 viewport.

    godot --path misc/tests/nekosr --rendering-driver d3d12 --fixed-fps 60 --verbose res://history.tscn
    godot --path misc/tests/nekosr --rendering-driver vulkan --fixed-fps 60 --verbose res://history.tscn

Require exit code zero, the expected NekoSR HDR backend, three HISTORY lines for modes 4 through 6, and HISTORY_CHECK failed=false. With no camera motion, white half-pixel lines against black should stay visible, their appearance through a stationary transparent layer should repeat, and a removed bright panel should leave no persistent signal on the dark background. The script checks the first three frames after removal, including the first frame.

## Moving lines

    godot --path misc/tests/nekosr --rendering-driver d3d12 --fixed-fps 60 --verbose res://sampling.tscn
    godot --path misc/tests/nekosr --rendering-driver vulkan --fixed-fps 60 --verbose res://sampling.tscn

Require exit code zero, the requested NekoSR HDR backend, four SAMPLING case lines per preset (twelve total) and SAMPLING_CHECK failed=false. At 50% input scale the camera travels one or three input pixels per eight phases. After 32 warmup frames the test tracks 32 line positions over 32 frames. The largest per-line mean absolute change in peak contrast catches periodic dropouts that disappear in the scene average. The test also checks average contrast to catch over-blurring and measures residual contrast over frames five through eight after removal.
