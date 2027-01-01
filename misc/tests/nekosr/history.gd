extends Node3D

# NekoSR history regression. One input pixel spans two output pixels.
var failed := false


func check(ok: bool, message: String):
	if not ok:
		push_error(message)
		failed = true


func plane(pos: Vector3, extent: Vector2, color: Color) -> MeshInstance3D:
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.albedo_color = color
	if color.a < 1.0:
		mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	var quad := QuadMesh.new()
	quad.size = extent
	var node := MeshInstance3D.new()
	node.mesh = quad
	node.material_override = mat
	node.position = pos
	add_child(node)
	return node


func _ready():
	var vp := get_viewport()
	check(vp.get_visible_rect().size == Vector2(960, 540), "Run at 960 x 540")
	vp.scaling_3d_scale = 0.5
	vp.nekosr_stability = 0.5
	vp.nekosr_sharpness = 0.2
	var cam := Camera3D.new()
	cam.position.z = 5.0
	cam.projection = Camera3D.PROJECTION_ORTHOGONAL
	cam.size = 2.7
	cam.environment = Environment.new()
	cam.environment.background_mode = Environment.BG_COLOR
	cam.environment.background_color = Color.BLACK
	add_child(cam)

	# A half-output-pixel line at 16 subpixel offsets. The left half is
	# seen through glass. A dark background exercises internal metering.
	for k in range(16):
		var y := -0.01 * ((k - 7.5) * 12.0 + (k + 0.5) / 16.0)
		plane(Vector3(0, y, 0), Vector2(4.6, 0.0025), Color.WHITE)
	plane(Vector3(-1.2, 0, 0.5), Vector2(2, 2), Color(0.05, 0.25, 0.6, 0.3))
	var panel := plane(Vector3(1.1, 0, 0.5), Vector2(0.4, 0.25), Color.WHITE)

	for mode in [4, 5, 6]:
		panel.visible = true
		vp.nekosr_mode = mode
		vp.reset_nekosr_history()
		for i in range(32):
			await RenderingServer.frame_post_draw
		var stats := vp.get_nekosr_stats()
		check(stats.active and stats.mode == mode, "Wrong reconstruction mode")
		var first := PackedInt32Array()
		var peak_delta := 0
		var visible_lines := 0
		for i in range(16):
			await RenderingServer.frame_post_draw
			var img := vp.get_texture().get_image()
			img.convert(Image.FORMAT_RGB8)
			for y in range(80, 460):
				var value := img.get_pixel(240, y).r8
				if i == 0:
					first.append(value)
				else:
					peak_delta = maxi(peak_delta, absi(first[y - 80] - value))
			if i == 0:
				for k in range(16):
					var center := roundi(269.5 + 2.0 * ((k - 7.5) * 12.0 + (k + 0.5) / 16.0))
					var peak := 0
					for y in range(center - 4, center + 5):
						peak = maxi(peak, img.get_pixel(870, y).r8)
					if peak >= 32:
						visible_lines += 1
				check(img.get_pixel(700, 270).r8 > 240, "Missing panel before reveal")
		check(visible_lines >= 15, "Static bright subpixel detail was lost")
		check(peak_delta <= 2, "Static glass shimmered")
		panel.visible = false
		var residual := 0
		for i in range(3):
			await RenderingServer.frame_post_draw
			residual = maxi(residual, vp.get_texture().get_image().get_pixel(700, 270).r8)
		check(residual <= 8, "Stale history survived reveal")
		print("HISTORY mode=", mode, " visible=", visible_lines, " glass_delta=", peak_delta, " residual=", residual)
	print("HISTORY_CHECK failed=", failed)
	get_tree().quit(1 if failed else 0)
