# NekoSR regression

Run from the repository root with a graphical Forward+ device. Keep the window at 960 by 540. The test project disables ray tracing and the pipeline cache for Intel Vulkan startup compatibility.

    godot --path misc/tests/nekosr --rendering-driver vulkan --verbose
    godot --path misc/tests/nekosr --rendering-driver d3d12 --verbose

Require exit code zero and SUMMARY effect=true clean=6 failed=false. Verify the requested API appears in the NekoSR HDR message, all six reset mode messages appear, and there are no errors or resets between ZOOM begin and ZOOM end. A fallback to another API invalidates the run.

The scene compares two independent views before and after removing a translucent object. Frames 30 through 35 must match byte for byte in RGB8. It exercises camera cuts, continuous zoom, orthographic projection, MSAA, FSR2 switching and viewport destruction. The additional checks cover per-view mode selection, explicit reset, sharpening, pipeline reuse, delayed GPU timestamps, memory, dynamic resolution, camera exposure and allocation growth. A transparent SubViewport checks clear, translucent and solid coverage, including a moving orthographic camera with Layer6, Echo and Pulse under MSAA. The ECHO_CHECK lines verify both new modes with adjusted stability, external exposure, sharpening, mixed input sizes and an explicit history reset. Finally the test disables rendering and requires zero draws during 24 idle process frames after pending work drains.
