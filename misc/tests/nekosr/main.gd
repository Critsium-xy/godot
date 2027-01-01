extends Node3D
var camera := Camera3D.new()
var veil: MeshInstance3D
func box(pos:Vector3, size:Vector3, col:Color) -> MeshInstance3D:
	var obj := MeshInstance3D.new()
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.albedo_color = col
	if col.a < 1.0:
		mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	var shape := BoxMesh.new()
	shape.size = size
	obj.mesh = shape
	obj.material_override = mat
	add_child(obj)
	obj.position=pos
	return obj
var paired := SubViewport.new()
var other := Camera3D.new()
var cut := Camera3D.new()
var seen := false
var clean := 0
var before := false
var failed := false

func verify(ok: bool, message: String):
	if not ok:
		push_error(message)
		failed = true

func check_features():
	var vp := get_viewport()
	vp.nekosr_mode = 1
	vp.nekosr_max_scale = 0.75
	vp.scaling_3d_scale = 0.5
	vp.fsr_sharpness = 2.0
	RenderingServer.viewport_set_measure_render_time(vp.get_viewport_rid(), true)
	for i in range(8):
		await RenderingServer.frame_post_draw
	var initial := vp.get_nekosr_stats()
	print("RESERVED ", initial)
	verify(initial.active and initial.mode == 1 and initial.capacity == Vector2i(720, 405), "Reservation failed")
	verify(initial.sharpness == 0 and initial.native_bytes > 0 and initial.texture_bytes > 0, "Unexpected buffer or sharpness state")
	verify(initial.resolve_ms > 0 and initial.snapshot_ms > 0, "Missing GPU timestamps")
	for scale in [0.6, 0.7, 0.75, 0.667, 0.5, 0.625, 0.5]:
		vp.scaling_3d_scale = scale
		await RenderingServer.frame_post_draw
		var stats := vp.get_nekosr_stats()
		print("DRS ", scale, " active=", stats.active, " resets=", stats.resets, " allocations=", stats.allocations)
		verify(stats.active and stats.allocations == initial.allocations and stats.resets == initial.resets, "Dynamic resize lost history")
		var sample := vp.get_texture().get_image().get_pixel(480, 430)
		verify(sample.b > 0.35, "Invalid output after dynamic resize")
	vp.reset_nekosr_history()
	vp.fsr_sharpness = 0.0
	await RenderingServer.frame_post_draw
	var reset := vp.get_nekosr_stats()
	verify(reset.resets == initial.resets + 1 and reset.sharpness > 0 and reset.allocations == initial.allocations, "Explicit reset failed")
	var attrs := CameraAttributesPractical.new()
	attrs.auto_exposure_enabled = true
	camera.attributes = attrs
	for i in range(8):
		await RenderingServer.frame_post_draw
	var exposed := vp.get_nekosr_stats()
	print("EXPOSURE ", exposed)
	verify(exposed.active and exposed.external_exposure, "Missing camera luminance")
	var original := vp.get_texture().get_image().get_pixel(480, 430).b
	for scale in [0.6, 0.7, 0.5, 0.75, 0.5]:
		vp.scaling_3d_scale = scale
		await RenderingServer.frame_post_draw
		var after := vp.get_nekosr_stats()
		var brightness := vp.get_texture().get_image().get_pixel(480, 430).b
		print("METER resize=", scale, " brightness=", brightness, " reference=", original)
		verify(after.active and after.external_exposure and after.resets == exposed.resets, "Lost exposure during resize")
		verify(original > 0.1 and abs(brightness - original) < 0.06, "Exposure flashed during resize")
	camera.attributes = null
	RenderingServer.viewport_set_measure_render_time(vp.get_viewport_rid(), false)

	# A second viewport uses real coverage, not reactive alpha. Isolate the
	# test objects from both the main scene and one another by cull mask.
	var overlay := SubViewport.new()
	overlay.size = Vector2i(320, 180)
	overlay.transparent_bg = true
	overlay.scaling_3d_mode = Viewport.SCALING_3D_MODE_NEKOSR
	overlay.scaling_3d_scale = 0.5
	overlay.nekosr_mode = 2
	overlay.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	add_child(overlay)
	var cam := Camera3D.new()
	cam.cull_mask = 4
	cam.position = Vector3(0, 0, 5)
	overlay.add_child(cam)
	var panel := box(Vector3.ZERO, Vector3(2, 2, 0.1), Color(0.1, 0.6, 1.0, 0.5))
	panel.layers = 4
	var solid := box(Vector3(-3, 0, 0), Vector3(1.5, 2, 0.1), Color(1, 0.3, 0.1))
	solid.layers = 4
	for mode in [2, 0, 3, 4, 5, 6, 1]:
		overlay.nekosr_mode = mode
		if mode == 4:
			overlay.msaa_3d = Viewport.MSAA_2X
		for i in range(20 if mode >= 4 else 6):
			await RenderingServer.frame_post_draw
		var stats := overlay.get_nekosr_stats()
		verify(stats.active and stats.transparent and stats.mode == mode and vp.get_nekosr_stats().mode == 1, "Viewport override failed")
		verify(stats.pipeline_builds == 0, "A concurrent view rebuilt shared pipelines")
		var img := overlay.get_texture().get_image()
		var a := img.get_pixel(160, 90).a
		var b := img.get_pixel(90, 90).a
		var c := img.get_pixel(10, 10).a
		print("ALPHA mode=", mode, " translucent=", a, " solid=", b, " clear=", c)
		verify(abs(a - 0.5) < 0.06 and b > 0.95 and c < 0.02, "Incorrect coverage")
	# Combine a moving orthographic camera with translucent edges and MSAA.
	cam.projection = Camera3D.PROJECTION_ORTHOGONAL
	cam.size = 7.5
	overlay.msaa_3d = Viewport.MSAA_4X
	for mode in [1, 4, 5, 6]:
		panel.visible = true
		overlay.nekosr_mode = mode
		overlay.nekosr_stability = 0.75
		cam.position.x = 0.0
		for i in range(8):
			cam.position.x += 0.012
			await RenderingServer.frame_post_draw
			var current := overlay.get_nekosr_stats()
			var image := overlay.get_texture().get_image()
			verify(current.active and current.orthogonal and current.transparent and current.mode == mode, "Combined view fell back")
			verify(current.stability == 0.75 and vp.get_nekosr_stats().stability == 0.5, "Viewport stability leaked")
			verify(abs(image.get_pixel(160, 90).a - 0.5) < 0.06 and image.get_pixel(86, 90).a > 0.95, "Orthographic coverage mismatch")
		panel.visible = false
		await RenderingServer.frame_post_draw
		verify(overlay.get_texture().get_image().get_pixel(160, 90).a < 0.02, "Coverage ghost after removal")
	print("COMBINED orthographic + alpha + MSAA checked")
	# Test a growth past the existing reservation and recovery at a smaller input.
	var baseline := vp.get_nekosr_stats()
	vp.scaling_3d_scale = 0.8
	await RenderingServer.frame_post_draw
	var grown := vp.get_nekosr_stats()
	verify(grown.active and grown.allocations == baseline.allocations + 1 and grown.native_bytes > baseline.native_bytes, "Missing capacity growth")
	verify(grown.pipeline_builds == baseline.pipeline_builds, "Input growth rebuilt the pipelines")
	vp.scaling_3d_scale = 0.5
	await RenderingServer.frame_post_draw
	verify(vp.get_nekosr_stats().resets == grown.resets, "Shrinking inside high-water capacity lost history")
	overlay.queue_free()
	solid.queue_free()
	panel.queue_free()
	vp.nekosr_mode = -1
	await RenderingServer.frame_post_draw
	verify(vp.get_nekosr_stats().mode == 3, "Project default not restored")

func check_presets():
	var vp := get_viewport()
	verify(ProjectSettings.property_get_revert("rendering/scaling_3d/nekosr_mode") == 4, "Unexpected engine preset")
	var mode_hint := ""
	for property in vp.get_property_list():
		if property.name == "nekosr_mode":
			mode_hint = property.hint_string
	verify(mode_hint == "Use Project Setting:-1,Default:4,Performance:5,Quality:6", "Unexpected viewport preset list")
	verify(vp.nekosr_sharpness == -1.0, "Expected inherited sharpening")
	vp.nekosr_sharpness = -0.1
	verify(vp.nekosr_sharpness == -1.0, "Negative sharpening should select inheritance")
	var attrs := CameraAttributesPractical.new()
	attrs.auto_exposure_enabled = true
	camera.attributes = attrs
	for mode in [4, 5, 6]:
		vp.nekosr_mode = mode
		vp.nekosr_stability = 0.5
		vp.fsr_sharpness = 2.0
		for i in range(24):
			await RenderingServer.frame_post_draw
		var stats := vp.get_nekosr_stats()
		verify(stats.active and stats.mode == mode and stats.external_exposure, "Missing preset dispatch or exposure")
		# The same static scene should change with the reconstruction filter.
		# Sample the same jitter phase, with output sharpening disabled.
		var samples: Array[PackedByteArray] = []
		for value in [0.0, 1.0]:
			vp.nekosr_stability = value
			for i in range(8):
				await RenderingServer.frame_post_draw
			var tuned := vp.get_nekosr_stats()
			verify(tuned.stability == value and tuned.resets == stats.resets, "Stability change lost history")
			samples.append(vp.get_texture().get_image().get_data())
		verify(samples[0] != samples[1], "Stability did not change the output")
		vp.nekosr_sharpness = 0.2
		await RenderingServer.frame_post_draw
		var sharpened := vp.get_nekosr_stats()
		verify(is_equal_approx(sharpened.sharpness, 0.162) and vp.fsr_sharpness == 2.0, "Independent sharpening failed")
		vp.nekosr_sharpness = -1.0
		await RenderingServer.frame_post_draw
		verify(vp.get_nekosr_stats().sharpness == 0, "Legacy sharpening fallback failed")
		vp.fsr_sharpness = 0.2
		for scale in [0.71, 0.6, 0.75, 0.5]:
			vp.scaling_3d_scale = scale
			camera.position.x += 0.01
			await RenderingServer.frame_post_draw
			var current := vp.get_nekosr_stats()
			verify(current.mode == mode and current.active and current.external_exposure and current.sharpness > 0, "Mixed extent dispatch failed")
			verify(current.allocations == stats.allocations and current.resets == stats.resets, "Mixed extents lost history")
			verify(vp.get_texture().get_image().get_pixel(480, 430).b > 0.1, "Invalid sharpened result")
		# Switch input grids with a locked history, wait for the
		# mixed-size window to drain, then change an unquantized setting.
		for scale in [0.5, 0.64, 0.625, 0.667, 0.5]:
			vp.scaling_3d_scale = scale
			vp.nekosr_stability = 0.5
			for i in range(24):
				await RenderingServer.frame_post_draw
			vp.nekosr_stability = 0.373
			await RenderingServer.frame_post_draw
			var settled := vp.get_nekosr_stats()
			verify(settled.active and settled.mode == mode and is_equal_approx(settled.stability, 0.373), "Preset stability change failed")
			verify(settled.allocations == stats.allocations and settled.resets == stats.resets, "Preset scale change lost history")
			verify(vp.get_texture().get_image().get_pixel(480, 430).b > 0.1, "Invalid preset result after scale change")
		print("SCALE_CHECK mode=", mode)
		if mode == 6:
			print("QUALITY_SCALE_CHECK completed")
		vp.reset_nekosr_history()
		await RenderingServer.frame_post_draw
		verify(vp.get_nekosr_stats().resets == stats.resets + 1, "Missing explicit reset")
		print("PRESET_CHECK mode=", mode, " stability, exposure, DRS and reset checked")
	camera.attributes = null
	vp.scaling_3d_scale = 1.0
	vp.nekosr_stability = 0.5
	ProjectSettings.set_setting("rendering/scaling_3d/nekosr_mode", 6)
	vp.nekosr_mode = -1
	for mode in [6, 4, 5]:
		if mode != 6:
			vp.nekosr_mode = mode
		for i in range(24):
			await RenderingServer.frame_post_draw
		var native := vp.get_nekosr_stats()
		verify(native.active and native.mode == mode and native.capacity == Vector2i(vp.get_visible_rect().size), "Native AA dispatch failed")
		verify(vp.get_texture().get_image().get_pixel(480, 430).b > 0.1, "Invalid native AA output")

func _ready():
	add_child(camera)
	camera.position = Vector3(0,1,5)
	camera.cull_mask = 3
	if get_viewport().scaling_3d_mode != Viewport.SCALING_3D_MODE_NEKOSR:
		push_error("The project scaling mode did not select NekoSR.")
		get_tree().quit(1)
		return
	add_child(paired)
	paired.size = Vector2i(960,540)
	paired.scaling_3d_mode = Viewport.SCALING_3D_MODE_NEKOSR
	paired.scaling_3d_scale = .5
	paired.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	paired.add_child(other)
	other.cull_mask = 1
	other.position = camera.position
	for i in range(-36,37):
		var o = box(Vector3(i*.14,1,-1),Vector3(.022,3,.025),Color(.9,.55,.26))
		o.rotation.z = .25
	box(Vector3(0,-.8,0),Vector3(12,.1,8),Color(.24,.35,.55))
	box(Vector3(-1,1,.15),Vector3(.35,2,.4),Color(.15,.9,.8))
	veil = box(Vector3(0,1,.6),Vector3(1.7,2,.1),Color(.2,.4,.95,.65))
	veil.layers = 2
	veil.visible = false
	for frame in range(139):
		if frame == 12:
			veil.visible = true
		if frame == 30:
			veil.visible = false
		if frame == 40:
			paired.size = Vector2i(793,451)
		if frame == 43:
			paired.queue_free()
		if frame == 46:
			add_child(cut)
			cut.position = Vector3(.2,1,5)
			cut.make_current()
		if frame == 50:
			camera.make_current()
		if frame == 54:
			get_viewport().msaa_3d = Viewport.MSAA_2X
		if frame == 61:
			get_viewport().msaa_3d = Viewport.MSAA_DISABLED
		if frame == 65:
			camera.size = 5.0
			camera.projection = Camera3D.PROJECTION_ORTHOGONAL
		if frame == 70:
			camera.projection = Camera3D.PROJECTION_PERSPECTIVE
		if frame == 75:
			get_viewport().scaling_3d_mode = Viewport.SCALING_3D_MODE_FSR2
		if frame == 80:
			get_viewport().scaling_3d_mode = Viewport.SCALING_3D_MODE_NEKOSR
			get_viewport().scaling_3d_scale = .667
		if frame in [85,90,95,100]:
			ProjectSettings.set_setting("rendering/scaling_3d/nekosr_mode",int((frame-85)/5.0))
		if frame == 106:
			print("ZOOM begin")
		if frame >= 106 and frame < 116:
			camera.fov -= 0.5
			camera.near += 0.001
		if frame == 116:
			print("ZOOM end")
			camera.projection = Camera3D.PROJECTION_ORTHOGONAL
		if frame == 121:
			camera.projection = Camera3D.PROJECTION_PERSPECTIVE
		# Re-enter fallback without recreating the FSR2 context.
		if frame == 128:
			camera.projection = Camera3D.PROJECTION_ORTHOGONAL
		if frame == 133:
			camera.projection = Camera3D.PROJECTION_PERSPECTIVE
		await RenderingServer.frame_post_draw
		if frame in [10,22,30,31,32,33,34,35]:
			var pic = get_viewport().get_texture().get_image()
			var base = paired.get_texture().get_image()
			pic.convert(Image.FORMAT_RGB8)
			base.convert(Image.FORMAT_RGB8)
			var equal := pic.get_data() == base.get_data()
			print("DUAL frame=",frame," equal=",equal," pixel=",pic.get_pixel(480,270)," ref=",base.get_pixel(480,270))
			if frame == 10:
				before = equal
			if frame == 22:
				seen = !equal and pic.get_pixel(480, 270).b > base.get_pixel(480, 270).b + 0.2
			elif frame >= 30 and equal:
				clean += 1
			if pic.get_pixel(480,430).b < .2:
				failed = true
		if frame in [48,57,68,73,78,83,88,93,98,105,114,119,126,131,137]:
			# The floor is edge-on in orthographic projection. Probe the upright post instead.
			var loc := Vector2i(372, 270) if frame in [68, 119, 131] else Vector2i(480, 430)
			var sample = get_viewport().get_texture().get_image().get_pixelv(loc)
			var stats := get_viewport().get_nekosr_stats()
			verify(stats.active == (frame != 78), "Unexpected upscaler at frame " + str(frame))
			if frame in [68, 119, 131]:
				verify(stats.orthogonal, "Orthographic view did not use NekoSR")
			if frame == 57:
				verify(stats.mode == 1, "MSAA did not keep Layer6")
			print("STATE frame=",frame," pixel=",sample)
			if sample.b < .2 or (frame in [68, 119, 131] and sample.g < .6):
				failed = true
	await check_features()
	await check_presets()
	# Callback references must not keep an explicitly disabled render loop alive.
	RenderingServer.render_loop_enabled = false
	for i in range(12):
		await get_tree().process_frame
	var start := Engine.get_frames_drawn()
	for i in range(24):
		await get_tree().process_frame
	var draws := Engine.get_frames_drawn() - start
	print("IDLE draws=", draws)
	RenderingServer.render_loop_enabled = true
	await RenderingServer.frame_post_draw
	if draws != 0:
		failed = true
	print("SUMMARY effect=",seen," clean=",clean," failed=",failed)
	get_tree().quit(0 if before and seen and clean==6 and not failed else 1)
