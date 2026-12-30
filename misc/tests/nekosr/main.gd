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
			print("STATE frame=",frame," pixel=",sample)
			if sample.b < .2 or (frame in [68, 119, 131] and sample.g < .6):
				failed = true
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
