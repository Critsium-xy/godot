extends Node3D

# Check each subpixel offset separately. Averages can hide phase-locked dropouts.
const LINES := 32
const FRAMES := 32
var failed := false


func check(ok: bool, message: String):
	if not ok:
		push_error(message)
		failed = true


func line_offset(k: int) -> float:
	return (k - 15.5) * 6.0 + (k + 0.5) / LINES


func _ready():
	var vp := get_viewport()
	check(vp.get_visible_rect().size == Vector2(960, 540), "Run at 960 x 540")
	vp.scaling_3d_scale = 0.5
	vp.nekosr_stability = 0.5
	vp.nekosr_sharpness = 0.2
	vp.scaling_3d_mode = Viewport.SCALING_3D_MODE_NEKOSR
	var cam := Camera3D.new()
	cam.projection = Camera3D.PROJECTION_ORTHOGONAL
	cam.size = 2.7
	cam.environment = Environment.new()
	cam.environment.background_mode = Environment.BG_COLOR
	cam.environment.background_color = Color(0.3, 0.3, 0.3)
	add_child(cam)
	var wires := Node3D.new()
	add_child(wires)
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	var quad := QuadMesh.new()
	for k in range(LINES):
		var line := MeshInstance3D.new()
		line.mesh = quad
		line.material_override = material
		line.position.y = -0.01 * line_offset(k)
		wires.add_child(line)

	for mode in [4, 5, 6]:
		vp.nekosr_mode = mode
		await check_motion(vp, cam, wires, quad, mode)
	print("SAMPLING_CHECK failed=", failed)
	get_tree().quit(1 if failed else 0)


func check_motion(vp: Viewport, cam: Camera3D, wires: Node3D, quad: QuadMesh, mode: int):
	# Travel an integer number of input pixels per eight jitter phases.
	for test in [Vector3(1, -0.375, 0.5), Vector3(0, -0.375, 0.5), Vector3(0, 0.125, 1.0), Vector3(1, 0.375, 0.5)]:
		var vertical: bool = test.x > 0.0
		var speed: float = test.y
		wires.rotation.z = PI * 0.5 if vertical else 0.0
		quad.size = Vector2(4.6, test.z * 0.005)
		vp.reset_nekosr_history()
		var last := PackedInt32Array()
		var variation := PackedInt32Array()
		last.resize(LINES)
		variation.resize(LINES)
		var total := 0
		var tail := 0
		for i in range(-32, FRAMES + 8):
			var offset := speed * i * 0.01
			wires.visible = i < FRAMES
			cam.position = Vector3(-offset if vertical else 0.0, 0.0 if vertical else offset, 5.0)
			await RenderingServer.frame_post_draw
			if i < 0:
				continue
			var img := vp.get_texture().get_image()
			img.convert(Image.FORMAT_RGB8)
			var bg := img.get_pixel(0, 270).r8 if vertical else img.get_pixel(480, 0).r8
			for k in range(LINES):
				var center := roundi((479.5 if vertical else 269.5) + 2.0 * (line_offset(k) + speed * i))
				var peak := 0
				for j in range(center - 4, center + 5):
					var value := img.get_pixel(j, 270).r8 if vertical else img.get_pixel(480, j).r8
					peak = maxi(peak, absi(value - bg))
				if i < FRAMES:
					total += peak
					if i > 0:
						variation[k] += absi(peak - last[k])
					last[k] = peak
				elif i >= FRAMES + 4:
					tail += peak
		var stats := vp.get_nekosr_stats()
		check(stats.active and stats.mode == mode, "Requested NekoSR preset did not run")
		var worst := 0.0
		for value in variation:
			worst = maxf(worst, value)
		worst /= FRAMES - 1
		var contrast := float(total) / (LINES * FRAMES)
		var residual := float(tail) / (LINES * 4)
		print("SAMPLING case=", test, " mode=", mode, " worst=", worst, " contrast=", contrast, " tail=", residual)
		check(worst < 26.0, "Excessive brightness variation on a moving line")
		check(contrast > 32.0 * test.z, "Line contrast collapsed")
		check(residual < 6.0, "Removed lines left a persistent trail")
