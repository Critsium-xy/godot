# NekoSR two-view regression

Run from the repository root with a graphical Forward+ device. The test compares two independent, identical views. Only one sees the translucent object. Frames 30 through 35 must match after its removal. The test also changes camera, projection, viewport lifetime, MSAA, resolution, NekoSR mode and FSR2 selection. Finally, it disables the render loop and checks for zero draws over 24 idle process frames after pending work drains. Keep the test window at 960 by 540.

    godot --path misc/tests/nekosr --rendering-driver vulkan --verbose
    godot --path misc/tests/nekosr --rendering-driver d3d12 --verbose

Require exit code zero, SUMMARY effect=true clean=6 failed=false and NekoSR reset messages for modes 0 through 3. A driver fallback for the entire run invalidates the result. Expect three "NekoSR: reset FSR2 fallback" messages for the three orthographic intervals, including re-entry with the same render buffers, and no resets between "ZOOM begin" and "ZOOM end". The supplied Check.cmd in the Windows bundle performs these checks.
