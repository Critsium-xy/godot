#include "terrain_3d_editor_plugin.h"

#include "core/input/input.h"
#include "core/input/input_event.h"
#include "core/object/callable_mp.h"
#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/themes/editor_scale.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/navigation/navigation_region_3d.h"
#include "scene/gui/separator.h"

#include "terrain_3d_asset_resource.h"
#include "terrain_3d_assets.h"
#include "terrain_3d_data.h"
#include "terrain_3d_material.h"

void Terrain3DEditorPlugin::_bind_methods() {
	ClassDB::bind_method(D_METHOD("create_undo_action", "name"), &Terrain3DEditorPlugin::create_undo_action);
	ClassDB::bind_method(D_METHOD("add_undo_method", "callable"), &Terrain3DEditorPlugin::add_undo_method);
	ClassDB::bind_method(D_METHOD("add_do_method", "callable"), &Terrain3DEditorPlugin::add_do_method);
	ClassDB::bind_method(D_METHOD("commit_action", "execute"), &Terrain3DEditorPlugin::commit_action, DEFVAL(false));
	ClassDB::bind_method(D_METHOD("set_decal_rotation", "rotation"), &Terrain3DEditorPlugin::set_decal_rotation);
	ClassDB::bind_method(D_METHOD("_invoke_callable", "terrain_id", "callable"), &Terrain3DEditorPlugin::_invoke_callable);
}

Terrain3D *Terrain3DEditorPlugin::_get_terrain() const {
	if (_terrain_id.is_null()) {
		return nullptr;
	}
	return Object::cast_to<Terrain3D>(ObjectDB::get_instance(_terrain_id));
}

bool Terrain3DEditorPlugin::_is_related_object(Object *p_object) {
	if (!p_object) {
		return false;
	}
	return Object::cast_to<NavigationRegion3D>(p_object) != nullptr ||
			Object::cast_to<Terrain3DAssetResource>(p_object) != nullptr ||
			Object::cast_to<Terrain3DAssets>(p_object) != nullptr ||
			Object::cast_to<Terrain3DMaterial>(p_object) != nullptr;
}

Terrain3DEditorPlugin::Terrain3DEditorPlugin() {
	_editor = memnew(Terrain3DEditor);

	// Top menu button in 3D viewport menu (beside Transform / View)
	_tools_menu = memnew(Terrain3DToolsMenu);
	_tools_menu->hide();
	add_control_to_container(CONTAINER_SPATIAL_EDITOR_MENU, _tools_menu);

	// Bottom bar in 3D viewport (ToolSettings + Live Info, matching upstream Terrain3D layout)
	_bottom_bar = memnew(HBoxContainer);
	_bottom_bar->set_name("Terrain3DBottomBar");
	_bottom_bar->add_theme_constant_override("separation", Math::round(6 * EDSCALE));
	_bottom_bar->hide();

	_tool_settings = memnew(Terrain3DToolSettings);
	_tool_settings->connect("settings_changed", callable_mp(this, &Terrain3DEditorPlugin::_on_settings_changed));
	_bottom_bar->add_child(_tool_settings);

	_bottom_bar->add_child(memnew(VSeparator));

	_live_info_label = memnew(Label);
	_live_info_label->set_text("");
	_bottom_bar->add_child(_live_info_label);

	add_control_to_container(CONTAINER_SPATIAL_EDITOR_BOTTOM, _bottom_bar);

	// Left toolbar in 3D viewport
	_toolbar = memnew(Terrain3DToolbar);
	_toolbar->connect("tool_changed", callable_mp(this, &Terrain3DEditorPlugin::_on_tool_changed));
	_toolbar->hide();
	add_control_to_container(CONTAINER_SPATIAL_EDITOR_SIDE_LEFT, _toolbar);

	// Native EditorDock for Textures & Meshes
	_asset_dock = memnew(Terrain3DAssetDock);
	_asset_dock->connect("assets_selected", callable_mp(this, &Terrain3DEditorPlugin::_on_assets_selected));
	_asset_dock->connect("tab_changed", callable_mp(this, &Terrain3DEditorPlugin::_on_asset_dock_tab_changed));

	_toolbar->select_tool("Raise");
}

Terrain3DEditorPlugin::~Terrain3DEditorPlugin() {
	if (_editor) {
		memdelete(_editor);
		_editor = nullptr;
	}
}

void Terrain3DEditorPlugin::_notification(int p_what) {
	if (p_what == NOTIFICATION_EXIT_TREE) {
		if (Terrain3D *terrain = _get_terrain()) {
			_update_decal_preview(false);
			terrain->set_editor(nullptr);
			terrain->set_plugin(nullptr);
		}
		_terrain_id = ObjectID();
		if (_dock_added && _asset_dock) {
			EditorDockManager::get_singleton()->remove_dock(_asset_dock);
			_dock_added = false;
		}
		if (_asset_dock) {
			memdelete(_asset_dock);
			_asset_dock = nullptr;
		}
		if (_tools_menu) {
			remove_control_from_container(CONTAINER_SPATIAL_EDITOR_MENU, _tools_menu);
			memdelete(_tools_menu);
			_tools_menu = nullptr;
		}
		if (_bottom_bar) {
			remove_control_from_container(CONTAINER_SPATIAL_EDITOR_BOTTOM, _bottom_bar);
			memdelete(_bottom_bar);
			_bottom_bar = nullptr;
		}
		if (_toolbar) {
			remove_control_from_container(CONTAINER_SPATIAL_EDITOR_SIDE_LEFT, _toolbar);
			memdelete(_toolbar);
			_toolbar = nullptr;
		}
	}
}

bool Terrain3DEditorPlugin::handles(Object *p_object) const {
	if (Object::cast_to<Terrain3D>(p_object) != nullptr) {
		return true;
	}
	if (_is_related_object(p_object) && _get_terrain() != nullptr) {
		return true;
	}
	return false;
}

void Terrain3DEditorPlugin::edit(Object *p_object) {
	Terrain3D *cur_terrain = _get_terrain();
	Terrain3D *new_terrain = Object::cast_to<Terrain3D>(p_object);
	if (!new_terrain && _is_related_object(p_object) && cur_terrain != nullptr) {
		// Keep editing current terrain when inspecting related assets/material or NavigationRegion3D.
		return;
	}

	if (cur_terrain && cur_terrain != new_terrain) {
		if (_editor->is_operating()) {
			_editor->stop_operation();
		}
		_update_decal_preview(false);
		cur_terrain->set_editor(nullptr);
		cur_terrain->set_plugin(nullptr);
	}

	_terrain_id = new_terrain ? new_terrain->get_instance_id() : ObjectID();
	_gradient_points.clear();
	_tool_settings->clear_picking();
	_tool_settings->set_gradient_points(_gradient_points);

	if (new_terrain) {
		_tool_settings->ensure_brushes_initialized();
		new_terrain->set_plugin(this);
		new_terrain->set_editor(_editor);
		_editor->set_terrain(new_terrain);
		_tools_menu->set_terrain(new_terrain);
		_asset_dock->set_terrain(new_terrain);
		_push_brush_data();
		if (new_terrain->get_material().is_valid()) {
			new_terrain->get_material()->update(Terrain3DMaterial::FULL_REBUILD);
		}
	} else {
		_editor->set_terrain(nullptr);
		_tools_menu->set_terrain(nullptr);
		_asset_dock->set_terrain(nullptr);
	}
}

void Terrain3DEditorPlugin::make_visible(bool p_visible) {
	_visible = p_visible;
	Terrain3D *terrain = _get_terrain();
	const bool show_ui = p_visible && terrain != nullptr;
	if (show_ui && _tool_settings) {
		_tool_settings->ensure_brushes_initialized();
	}
	if (_tools_menu) {
		_tools_menu->set_visible(show_ui);
	}
	if (_bottom_bar) {
		_bottom_bar->set_visible(show_ui);
	}
	if (_toolbar) {
		_toolbar->set_visible(show_ui);
	}
	if (_asset_dock) {
		if (show_ui) {
			if (!_dock_added) {
				EditorDockManager::get_singleton()->add_dock(_asset_dock);
				_dock_added = true;
			}
			_asset_dock->refresh();
			_asset_dock->open();
			_asset_dock->make_visible();
		} else if (_dock_added) {
			EditorDockManager::get_singleton()->remove_dock(_asset_dock);
			_dock_added = false;
		}
	}
	if (!p_visible) {
		if (_tool_settings) {
			_tool_settings->clear_picking();
		}
		if (_editor && _editor->is_operating()) {
			_editor->stop_operation();
		}
		_update_decal_preview(false);
	}
}

void Terrain3DEditorPlugin::_on_tool_changed(int p_tool, int p_op) {
	_base_tool = Terrain3DEditor::Tool(p_tool);
	_base_op = Terrain3DEditor::Operation(p_op);
	_gradient_points.clear();
	_tool_settings->clear_picking();
	_tool_settings->set_gradient_points(_gradient_points);
	_tool_settings->update_visibility_for_tool(_base_tool, _base_op);

	if (_asset_dock) {
		if (_base_tool == Terrain3DEditor::INSTANCER) {
			_asset_dock->set_tab_mode(Terrain3DAssetDock::TAB_MESHES, false);
			if (_dock_added) {
				_asset_dock->open();
				_asset_dock->make_visible();
			}
		} else if (_base_tool == Terrain3DEditor::TEXTURE || _base_tool == Terrain3DEditor::AUTOSHADER) {
			_asset_dock->set_tab_mode(Terrain3DAssetDock::TAB_TEXTURES, false);
			if (_dock_added) {
				_asset_dock->open();
				_asset_dock->make_visible();
			}
		}
	}

	_apply_effective_operation(false, false, false);
	_push_brush_data();
}

void Terrain3DEditorPlugin::_on_settings_changed() {
	_push_brush_data();
}

void Terrain3DEditorPlugin::_on_assets_selected(bool p_is_mesh, const TypedArray<int> &p_ids) {
	if (p_is_mesh) {
		_tool_settings->set_selected_mesh_ids(p_ids);
	} else {
		_tool_settings->set_selected_texture_ids(p_ids);
	}
}

void Terrain3DEditorPlugin::_on_asset_dock_tab_changed(int p_tab_mode) {
	if (!_toolbar) {
		return;
	}
	if (p_tab_mode == Terrain3DAssetDock::TAB_MESHES && _base_tool != Terrain3DEditor::INSTANCER) {
		_toolbar->select_tool("InstanceMeshes");
	} else if (p_tab_mode == Terrain3DAssetDock::TAB_TEXTURES && _base_tool != Terrain3DEditor::TEXTURE) {
		_toolbar->select_tool("PaintTexture");
	}
}

void Terrain3DEditorPlugin::_apply_effective_operation(bool p_shift, bool p_ctrl, bool p_alt) {
	if (!_editor) {
		return;
	}
	Terrain3DEditor::Tool eff_tool = _base_tool;
	Terrain3DEditor::Operation eff_op = _base_op;

	if (p_shift && _base_tool == Terrain3DEditor::SCULPT) {
		eff_op = Terrain3DEditor::AVERAGE;
	} else if (p_ctrl) {
		if (_base_op == Terrain3DEditor::ADD) {
			eff_op = Terrain3DEditor::SUBTRACT;
		} else if (_base_op == Terrain3DEditor::SUBTRACT) {
			eff_op = Terrain3DEditor::ADD;
		} else if (_base_op == Terrain3DEditor::REPLACE && _base_tool == Terrain3DEditor::TEXTURE) {
			eff_op = Terrain3DEditor::SUBTRACT;
		}
	}

	_editor->set_tool(eff_tool);
	_editor->set_operation(eff_op);
	_tool_settings->set_modifiers(p_shift, p_ctrl, p_alt);
}

void Terrain3DEditorPlugin::_push_brush_data() {
	if (_editor && _tool_settings && _get_terrain() != nullptr) {
		_editor->set_brush_data(_tool_settings->build_brush_data());
	}
}

void Terrain3DEditorPlugin::_update_decal_preview(bool p_show) {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_material().is_null()) {
		return;
	}
	Ref<Terrain3DMaterial> mat = terrain->get_material();
	RID mat_rid = mat->get_material_rid();
	if (!mat_rid.is_valid()) {
		return;
	}

	RenderingServer *rs = RenderingServer::get_singleton();
	const bool show_main = p_show && _has_mouse_hit;
	const bool is_region = (_base_tool == Terrain3DEditor::REGION);

	PackedVector2Array positions;
	positions.resize(3);
	positions.write[0] = Vector2(_mouse_global_pos.x, _mouse_global_pos.z);
	positions.write[1] = (_gradient_points.size() >= 1) ? Vector2(_gradient_points[0].x, _gradient_points[0].z) : Vector2();
	positions.write[2] = (_gradient_points.size() >= 2) ? Vector2(_gradient_points[1].x, _gradient_points[1].z) : Vector2();

	const real_t main_size = is_region ? (real_t(terrain->get_region_size()) * terrain->get_vertex_spacing()) : _tool_settings->get_size();
	PackedFloat32Array sizes;
	sizes.resize(3);
	sizes.write[0] = MAX(main_size, 0.1f);
	sizes.write[1] = MAX(_tool_settings->get_size(), 1.0f);
	sizes.write[2] = MAX(_tool_settings->get_size(), 1.0f);

	const real_t rot = _has_decal_rotation_override ? _decal_rotation : (_tool_settings->is_align_to_view() ? _camera_yaw : 0.0f);
	PackedFloat32Array rotations;
	rotations.resize(3);
	rotations.write[0] = rot;
	rotations.write[1] = 0.0f;
	rotations.write[2] = 0.0f;

	Color main_col = Color(0.95f, 0.95f, 0.95f, 0.85f);
	if (_editor && _editor->get_operation() == Terrain3DEditor::SUBTRACT) {
		main_col = Color(1.0f, 0.35f, 0.35f, 0.85f);
	} else if (_base_tool == Terrain3DEditor::COLOR) {
		main_col = _tool_settings->get_color();
		main_col.a = 0.85f;
	}
	PackedColorArray colors;
	colors.resize(3);
	colors.write[0] = main_col;
	colors.write[1] = Color(0.2f, 0.9f, 0.3f, 0.9f);
	colors.write[2] = Color(0.9f, 0.3f, 0.2f, 0.9f);

	Array vis;
	vis.resize(3);
	vis[0] = show_main;
	vis[1] = p_show && (_gradient_points.size() >= 1);
	vis[2] = p_show && (_gradient_points.size() >= 2);

	Array parts;
	parts.resize(2);
	parts[0] = !is_region && _base_tool != Terrain3DEditor::INSTANCER && _tool_settings->is_show_brush_texture();
	parts[1] = true;

	Ref<ImageTexture> btex = _tool_settings->get_current_brush_texture();
	if (btex.is_valid()) {
		rs->material_set_param(mat_rid, "_editor_brush_texture", btex->get_rid());
	}
	rs->material_set_param(mat_rid, "_editor_decal_position", positions);
	rs->material_set_param(mat_rid, "_editor_decal_size", sizes);
	rs->material_set_param(mat_rid, "_editor_decal_rotation", rotations);
	rs->material_set_param(mat_rid, "_editor_decal_color", colors);
	rs->material_set_param(mat_rid, "_editor_decal_visible", vis);
	rs->material_set_param(mat_rid, "_editor_decal_part", parts);
}

bool Terrain3DEditorPlugin::_handle_hotkey(const Ref<InputEventKey> &p_key) {
	Key kc = p_key->get_keycode();
	switch (kc) {
		case Key::BRACKETLEFT:
			_tool_settings->set_size(MAX(1.0f, _tool_settings->get_size() - 2.0f));
			return true;
		case Key::BRACKETRIGHT:
			_tool_settings->set_size(_tool_settings->get_size() + 2.0f);
			return true;
		case Key::MINUS:
			_tool_settings->set_strength(MAX(1.0f, _tool_settings->get_strength() - 5.0f));
			return true;
		case Key::EQUAL:
			_tool_settings->set_strength(MIN(100.0f, _tool_settings->get_strength() + 5.0f));
			return true;
		default:
			break;
	}
	if (p_key->is_echo()) {
		return false;
	}
	Terrain3D *terrain = _get_terrain();
	if (!terrain) {
		return false;
	}
	switch (kc) {
		case Key::KEY_1:
		case Key::KP_1:
			terrain->set_show_region_grid(!terrain->get_show_region_grid());
			return true;
		case Key::KEY_2:
		case Key::KP_2:
			terrain->set_label_distance(Math::is_zero_approx(terrain->get_label_distance()) ? 4096.0f : 0.0f);
			return true;
		case Key::KEY_3:
		case Key::KP_3:
			terrain->set_show_contours(!terrain->get_show_contours());
			return true;
		case Key::KEY_4:
		case Key::KP_4:
			terrain->set_show_slope(!terrain->get_show_slope());
			return true;
		case Key::KEY_5:
		case Key::KP_5:
			terrain->set_show_vertex_grid(!terrain->get_show_vertex_grid());
			return true;
		case Key::E:
			_toolbar->select_tool("AddRegion");
			return true;
		case Key::R:
			_toolbar->select_tool("Raise");
			return true;
		case Key::H:
			_toolbar->select_tool("Height");
			return true;
		case Key::S:
			_toolbar->select_tool("Slope");
			return true;
		case Key::C:
			_toolbar->select_tool("PaintColor");
			return true;
		case Key::N:
			_toolbar->select_tool("PaintNavigableArea");
			return true;
		case Key::I:
			_toolbar->select_tool("InstanceMeshes");
			return true;
		case Key::X:
			_toolbar->select_tool("AddHoles");
			return true;
		case Key::W:
			_toolbar->select_tool("PaintWetness");
			return true;
		case Key::B:
			_toolbar->select_tool("PaintTexture");
			return true;
		case Key::V:
			_toolbar->select_tool("SprayTexture");
			return true;
		case Key::A:
			_toolbar->select_tool("PaintAutoshader");
			return true;
		case Key::T:
			_tool_settings->inverse_slope_range();
			return true;
		default:
			return false;
	}
}

void Terrain3DEditorPlugin::_handle_eyedropper(const Vector3 &p_hit_pos) {
	_handle_eyedropper_for_tool(_base_tool, p_hit_pos);
}

void Terrain3DEditorPlugin::_handle_eyedropper_for_tool(Terrain3DEditor::Tool p_tool, const Vector3 &p_hit_pos) {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || !terrain->get_data()) {
		return;
	}
	Terrain3DData *data = terrain->get_data();
	switch (p_tool) {
		case Terrain3DEditor::HEIGHT:
		case Terrain3DEditor::SCULPT: {
			real_t h = data->get_height(p_hit_pos);
			if (!std::isnan(h)) {
				_tool_settings->set_height(h);
			}
		} break;
		case Terrain3DEditor::COLOR: {
			Color c = data->get_color(p_hit_pos);
			if (!std::isnan(c.r)) {
				_tool_settings->set_color(c);
			}
		} break;
		case Terrain3DEditor::ROUGHNESS: {
			real_t r = data->get_roughness(p_hit_pos);
			if (!std::isnan(r)) {
				_tool_settings->set_roughness(Math::round((r - 0.5f) * 200.0f));
			}
		} break;
		case Terrain3DEditor::TEXTURE: {
			Vector3 tid = data->get_texture_id(p_hit_pos);
			if (!std::isnan(tid.x)) {
				int base_id = int(tid.x);
				_asset_dock->select_asset_id(Terrain3DAssetDock::TAB_TEXTURES, base_id);
			}
		} break;
		default:
			break;
	}
	_push_brush_data();
}

EditorPlugin::AfterGUIInput Terrain3DEditorPlugin::forward_3d_gui_input(Camera3D *p_camera, const Ref<InputEvent> &p_event) {
	Terrain3D *terrain = _get_terrain();
	if (!_visible || !terrain || !_editor || !p_camera) {
		return AFTER_GUI_INPUT_PASS;
	}

	Input *inp = Input::get_singleton();
	const bool rmb = inp->is_mouse_button_pressed(MouseButton::RIGHT);
	const bool mmb = inp->is_mouse_button_pressed(MouseButton::MIDDLE);
	if (rmb || mmb) {
		if (rmb && _tool_settings && _tool_settings->is_picking()) {
			_tool_settings->clear_picking();
		}
		if (_editor->is_operating()) {
			_editor->stop_operation();
		}
		return AFTER_GUI_INPUT_PASS;
	}

	const bool shift = inp->is_key_pressed(Key::SHIFT);
	const bool ctrl = inp->is_key_pressed(Key::CTRL);
	const bool alt = inp->is_key_pressed(Key::ALT);

	Ref<InputEventKey> key_ev = p_event;
	if (key_ev.is_valid()) {
		if (key_ev->is_pressed() && key_ev->get_keycode() == Key::ESCAPE && _tool_settings && _tool_settings->is_picking()) {
			_tool_settings->clear_picking();
			return AFTER_GUI_INPUT_STOP;
		}
		_apply_effective_operation(shift, ctrl, alt);
		if (key_ev->is_pressed() && !shift && !ctrl && !alt && _handle_hotkey(key_ev)) {
			return AFTER_GUI_INPUT_STOP;
		}
		return AFTER_GUI_INPUT_PASS;
	}

	Ref<InputEventMouse> mouse_ev = p_event;
	if (mouse_ev.is_null()) {
		return AFTER_GUI_INPUT_PASS;
	}

	_apply_effective_operation(shift, ctrl, alt);

	// Raycast against terrain (GPU depth intersection with Y=0 plane fallback for Region Add)
	Vector2 mpos = mouse_ev->get_position();
	Vector3 ray_orig = p_camera->project_ray_origin(mpos);
	Vector3 ray_dir = p_camera->project_ray_normal(mpos);

	Vector3 hit = terrain->get_intersection(ray_orig, ray_dir, true);
	bool valid_hit = (hit.x < 3.0e37f && !std::isnan(hit.x) && !std::isnan(hit.y) && !std::isnan(hit.z));
	if (!valid_hit && _base_tool == Terrain3DEditor::REGION && std::abs(ray_dir.y) > 1e-5f) {
		real_t t = -ray_orig.y / ray_dir.y;
		if (t > 0.0f && t < 100000.0f) {
			hit = ray_orig + ray_dir * t;
			valid_hit = true;
		}
	}

	_has_mouse_hit = valid_hit;
	_camera_yaw = p_camera->get_rotation().y;
	if (!_editor->is_operating()) {
		_has_decal_rotation_override = false;
	}
	if (valid_hit) {
		_mouse_global_pos = hit;
		_update_decal_preview(true);
		if (_live_info_label && terrain->get_data()) {
			Vector2i rloc = terrain->get_data()->get_region_location(hit);
			_live_info_label->set_text(vformat("Pos:(%.1f, %.1f, %.1f) Reg:(%d,%d)", hit.x, hit.y, hit.z, rloc.x, rloc.y));
		}
	} else {
		_update_decal_preview(false);
	}

	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid() && mb->get_button_index() == MouseButton::LEFT) {
		if (mb->is_pressed()) {
			// Active toolbar picker button mode (clicking empty space cancels picking without losing selection)
			if (_tool_settings && _tool_settings->is_picking()) {
				if (valid_hit) {
					_handle_eyedropper_for_tool(_tool_settings->get_picking_tool(), hit);
				}
				_tool_settings->clear_picking();
				return AFTER_GUI_INPUT_STOP;
			}
			if (!valid_hit) {
				return AFTER_GUI_INPUT_PASS;
			}
			// Alt + Click = Eyedropper
			if (alt) {
				_handle_eyedropper(hit);
				return AFTER_GUI_INPUT_STOP;
			}
			// Ctrl + Click in Height tool = Pick height from terrain and immediately brush at that height
			if (ctrl && _base_tool == Terrain3DEditor::HEIGHT && _base_op != Terrain3DEditor::GRADIENT && terrain->get_data()) {
				real_t h = terrain->get_data()->get_height(hit);
				if (!std::isnan(h)) {
					_tool_settings->set_height(h);
				}
			}
			// Gradient / Slope two-point mode
			if (_base_tool == Terrain3DEditor::HEIGHT && _base_op == Terrain3DEditor::GRADIENT) {
				_gradient_points.push_back(hit);
				if (_gradient_points.size() >= 2) {
					_tool_settings->set_gradient_points(_gradient_points);
					_push_brush_data();
					_editor->start_operation(_gradient_points[0]);
					_editor->operate(_gradient_points[1], p_camera->get_rotation().y);
					_editor->stop_operation();
					_gradient_points.clear();
					_tool_settings->set_gradient_points(_gradient_points);
					_update_decal_preview(true);
				} else {
					_update_decal_preview(true);
				}
				return AFTER_GUI_INPUT_STOP;
			}
			// Skip redundant Region add/remove
			if (_base_tool == Terrain3DEditor::REGION && terrain->get_data()) {
				bool has_reg = terrain->get_data()->has_regionp(hit);
				Terrain3DEditor::Operation op = _editor->get_operation();
				if ((has_reg && op == Terrain3DEditor::ADD) || (!has_reg && op == Terrain3DEditor::SUBTRACT)) {
					return AFTER_GUI_INPUT_STOP;
				}
			}

			_push_brush_data();
			_editor->start_operation(hit);
			_editor->operate(hit, p_camera->get_rotation().y);
			return AFTER_GUI_INPUT_STOP;
		} else {
			if (_editor->is_operating()) {
				_editor->stop_operation();
				return AFTER_GUI_INPUT_STOP;
			}
		}
	}

	Ref<InputEventMouseMotion> mm = p_event;
	if (mm.is_valid() && _editor->is_operating() && valid_hit) {
		_editor->operate(hit, p_camera->get_rotation().y);
		return AFTER_GUI_INPUT_STOP;
	}

	return AFTER_GUI_INPUT_PASS;
}

void Terrain3DEditorPlugin::create_undo_action(const String &p_name) {
	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
	Terrain3D *terrain = _get_terrain();
	if (ur && terrain) {
		ur->create_action(p_name, UndoRedo::MERGE_DISABLE, terrain);
	}
}

void Terrain3DEditorPlugin::_invoke_callable(uint64_t p_terrain_id, const Callable &p_callable) {
	Terrain3D *target = Object::cast_to<Terrain3D>(ObjectDB::get_instance(ObjectID(p_terrain_id)));
	if (!target || !_editor || !p_callable.is_valid()) {
		return;
	}
	Terrain3D *prev_editor_terrain = _editor->get_terrain();
	Object *prev_plugin = target->get_plugin();
	_editor->set_terrain(target);
	target->set_plugin(this);
	p_callable.call();
	target->set_plugin(prev_plugin);
	_editor->set_terrain(prev_editor_terrain);
}

void Terrain3DEditorPlugin::add_undo_method(const Callable &p_callable) {
	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
	if (ur && _terrain_id.is_valid()) {
		ur->add_undo_method(this, "_invoke_callable", uint64_t(_terrain_id), p_callable);
	}
}

void Terrain3DEditorPlugin::add_do_method(const Callable &p_callable) {
	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
	if (ur && _terrain_id.is_valid()) {
		ur->add_do_method(this, "_invoke_callable", uint64_t(_terrain_id), p_callable);
	}
}

void Terrain3DEditorPlugin::commit_action(bool p_execute) {
	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
	if (ur) {
		ur->commit_action(p_execute);
	}
}

void Terrain3DEditorPlugin::set_decal_rotation(real_t p_rotation) {
	_decal_rotation = p_rotation;
	_has_decal_rotation_override = true;
	_update_decal_preview(true);
}
