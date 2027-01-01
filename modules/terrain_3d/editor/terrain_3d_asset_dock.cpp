#include "terrain_3d_asset_dock.h"

#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "editor/editor_interface.h"
#include "editor/inspector/editor_resource_preview.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/box_container.h"
#include "scene/gui/label.h"
#include "scene/gui/separator.h"
#include "scene/resources/mesh.h"
#include "scene/resources/packed_scene.h"
#include "scene/resources/texture.h"

#include "terrain_3d_assets.h"
#include "terrain_3d_editor_icons.h"
#include "terrain_3d_mesh_asset.h"
#include "terrain_3d_texture_asset.h"

void Terrain3DAssetDock::_bind_methods() {
	ADD_SIGNAL(MethodInfo("assets_selected", PropertyInfo(Variant::BOOL, "is_mesh"), PropertyInfo(Variant::ARRAY, "ids")));
	ADD_SIGNAL(MethodInfo("tab_changed", PropertyInfo(Variant::INT, "tab_mode")));
}

Terrain3DAssetDock::Terrain3DAssetDock() {
	set_name("Terrain3D");
	set_title("Terrain3D");
	set_dock_icon(Terrain3DEditorIcons::get_icon("terrain3d"));
	set_default_slot(EditorDock::DOCK_SLOT_BOTTOM);
	set_closable(false);
	set_available_layouts(EditorDock::DOCK_LAYOUT_ALL);

	HBoxContainer *root = memnew(HBoxContainer);
	root->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	root->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	root->add_theme_constant_override("separation", Math::round(6 * EDSCALE));
	add_child(root);

	// Left sidebar controls (matching upstream wide bottom-dock layout)
	VBoxContainer *left_col = memnew(VBoxContainer);
	left_col->set_custom_minimum_size(Size2(150, 0) * EDSCALE);
	left_col->add_theme_constant_override("separation", Math::round(4 * EDSCALE));
	root->add_child(left_col);

	_search_box = memnew(LineEdit);
	_search_box->set_placeholder("Filter assets...");
	_search_box->set_clear_button_enabled(true);
	_search_box->connect("text_changed", callable_mp(this, &Terrain3DAssetDock::_on_search_changed));
	left_col->add_child(_search_box);

	Ref<ButtonGroup> tab_group;
	tab_group.instantiate();

	_textures_tab_btn = memnew(Button);
	_textures_tab_btn->set_text("Textures");
	_textures_tab_btn->set_toggle_mode(true);
	_textures_tab_btn->set_button_group(tab_group);
	_textures_tab_btn->set_pressed(true);
	_textures_tab_btn->connect("pressed", callable_mp(this, &Terrain3DAssetDock::_on_tab_selected).bind(int(TAB_TEXTURES)));
	left_col->add_child(_textures_tab_btn);

	_meshes_tab_btn = memnew(Button);
	_meshes_tab_btn->set_text("Meshes");
	_meshes_tab_btn->set_toggle_mode(true);
	_meshes_tab_btn->set_button_group(tab_group);
	_meshes_tab_btn->connect("pressed", callable_mp(this, &Terrain3DAssetDock::_on_tab_selected).bind(int(TAB_MESHES)));
	left_col->add_child(_meshes_tab_btn);

	_size_slider = memnew(HSlider);
	_size_slider->set_min(48.0);
	_size_slider->set_max(144.0);
	_size_slider->set_step(8.0);
	_size_slider->set_value(_tile_size);
	_size_slider->set_tooltip_text("Thumbnail Size");
	_size_slider->connect("value_changed", callable_mp(this, &Terrain3DAssetDock::_on_tile_size_changed));
	left_col->add_child(_size_slider);

	left_col->add_child(memnew(HSeparator));

	HBoxContainer *actions = memnew(HBoxContainer);
	_add_btn = memnew(Button);
	_add_btn->set_text("+ Add");
	_add_btn->set_tooltip_text("Add new asset (or drag & drop files from FileSystem)");
	_add_btn->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	_add_btn->connect("pressed", callable_mp(this, &Terrain3DAssetDock::_on_add_pressed));
	actions->add_child(_add_btn);

	_inspect_btn = memnew(Button);
	_inspect_btn->set_text("Edit");
	_inspect_btn->set_tooltip_text("Inspect selected asset in Inspector");
	_inspect_btn->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	_inspect_btn->connect("pressed", callable_mp(this, &Terrain3DAssetDock::_on_inspect_pressed));
	actions->add_child(_inspect_btn);
	left_col->add_child(actions);

	_remove_btn = memnew(Button);
	_remove_btn->set_text("Remove Selected");
	_remove_btn->connect("pressed", callable_mp(this, &Terrain3DAssetDock::_on_remove_pressed));
	left_col->add_child(_remove_btn);

	// Right asset grid
	_item_list = memnew(ItemList);
	_item_list->set_v_size_flags(Control::SIZE_EXPAND_FILL);
	_item_list->set_h_size_flags(Control::SIZE_EXPAND_FILL);
	_item_list->set_select_mode(ItemList::SELECT_MULTI);
	_item_list->set_max_columns(0);
	_item_list->set_icon_mode(ItemList::ICON_MODE_TOP);
	_item_list->set_same_column_width(true);
	_item_list->set_custom_minimum_size(Size2(240, 140) * EDSCALE);
	_item_list->set_drag_forwarding(Callable(), callable_mp(this, &Terrain3DAssetDock::can_drop_data), callable_mp(this, &Terrain3DAssetDock::drop_data));
	_item_list->connect("multi_selected", callable_mp(this, &Terrain3DAssetDock::_on_item_selected));
	_item_list->connect("item_activated", callable_mp(this, &Terrain3DAssetDock::_on_item_activated));
	root->add_child(_item_list);

	_update_tile_metrics();
}

void Terrain3DAssetDock::_update_tile_metrics() {
	if (!_item_list) {
		return;
	}
	_item_list->set_fixed_icon_size(Size2i(_tile_size, _tile_size) * EDSCALE);
	_item_list->set_fixed_column_width(Math::round((_tile_size + 24) * EDSCALE));
}

void Terrain3DAssetDock::_update_tab_labels(int p_selected_count) {
	if (_tab_mode == TAB_MESHES && p_selected_count >= 2) {
		_meshes_tab_btn->set_text("Meshes (" + itos(p_selected_count) + ")");
	} else {
		_meshes_tab_btn->set_text("Meshes");
	}
	if (_tab_mode == TAB_TEXTURES && p_selected_count >= 2) {
		_textures_tab_btn->set_text("Textures (" + itos(p_selected_count) + ")");
	} else {
		_textures_tab_btn->set_text("Textures");
	}
}

Terrain3D *Terrain3DAssetDock::_get_terrain() const {
	if (_terrain_id.is_null()) {
		return nullptr;
	}
	return Object::cast_to<Terrain3D>(ObjectDB::get_instance(_terrain_id));
}

void Terrain3DAssetDock::_disconnect_assets_signals() {
	if (_connected_assets_id.is_valid()) {
		Terrain3DAssets *old_assets = Object::cast_to<Terrain3DAssets>(ObjectDB::get_instance(_connected_assets_id));
		if (old_assets) {
			if (old_assets->is_connected("textures_changed", callable_mp(this, &Terrain3DAssetDock::refresh))) {
				old_assets->disconnect("textures_changed", callable_mp(this, &Terrain3DAssetDock::refresh));
			}
			if (old_assets->is_connected("meshes_changed", callable_mp(this, &Terrain3DAssetDock::_on_meshes_changed))) {
				old_assets->disconnect("meshes_changed", callable_mp(this, &Terrain3DAssetDock::_on_meshes_changed));
			}
		}
		_connected_assets_id = ObjectID();
	}
}

void Terrain3DAssetDock::_connect_assets_signals(Terrain3D *p_terrain) {
	_disconnect_assets_signals();
	if (p_terrain && p_terrain->get_assets().is_valid()) {
		Ref<Terrain3DAssets> assets = p_terrain->get_assets();
		if (!assets->is_connected("textures_changed", callable_mp(this, &Terrain3DAssetDock::refresh))) {
			assets->connect("textures_changed", callable_mp(this, &Terrain3DAssetDock::refresh));
		}
		if (!assets->is_connected("meshes_changed", callable_mp(this, &Terrain3DAssetDock::_on_meshes_changed))) {
			assets->connect("meshes_changed", callable_mp(this, &Terrain3DAssetDock::_on_meshes_changed));
		}
		_connected_assets_id = assets->get_instance_id();
	}
}

void Terrain3DAssetDock::_on_terrain_assets_changed() {
	_mesh_preview_cache.clear();
	_connect_assets_signals(_get_terrain());
	refresh();
}

void Terrain3DAssetDock::_on_meshes_changed() {
	_mesh_preview_cache.clear();
	refresh();
}

bool Terrain3DAssetDock::can_drop_data(const Point2 &p_point, const Variant &p_data) const {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_assets().is_null() || p_data.get_type() != Variant::DICTIONARY) {
		return false;
	}
	Dictionary d = p_data;
	return d.has("type") && String(d["type"]) == "files" && d.has("files");
}

void Terrain3DAssetDock::drop_data(const Point2 &p_point, const Variant &p_data) {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_assets().is_null() || p_data.get_type() != Variant::DICTIONARY) {
		return;
	}
	Dictionary d = p_data;
	if (!d.has("files")) {
		return;
	}
	PackedStringArray files = d["files"];
	Ref<Terrain3DAssets> assets = terrain->get_assets();
	int last_added = -1;

	_suppress_refresh = true;
	for (int i = 0; i < files.size(); i++) {
		Ref<Resource> res = ResourceLoader::load(files[i]);
		if (res.is_null()) {
			continue;
		}
		if (_tab_mode == TAB_TEXTURES) {
			Ref<Texture2D> tex = res;
			if (tex.is_valid()) {
				int new_id = assets->get_texture_count();
				if (new_id < Terrain3DAssets::MAX_TEXTURES) {
					Ref<Terrain3DTextureAsset> ta;
					ta.instantiate();
					ta->set_name(files[i].get_file().get_basename());
					ta->set_albedo_texture(tex);
					assets->set_texture_asset(new_id, ta);
					last_added = new_id;
				}
			}
		} else {
			Ref<PackedScene> ps = res;
			if (ps.is_valid()) {
				int new_id = assets->get_mesh_count();
				if (new_id < Terrain3DAssets::MAX_MESHES) {
					Ref<Terrain3DMeshAsset> ma;
					ma.instantiate();
					ma->set_name(files[i].get_file().get_basename());
					ma->set_scene_file(ps);
					assets->set_mesh_asset(new_id, ma);
					last_added = new_id;
				}
			}
		}
	}
	_suppress_refresh = false;

	if (last_added >= 0) {
		refresh();
		select_asset_id(_tab_mode, last_added);
	}
}

void Terrain3DAssetDock::set_terrain(Terrain3D *p_terrain) {
	Terrain3D *old_terrain = _get_terrain();
	if (old_terrain == p_terrain) {
		_connect_assets_signals(p_terrain);
		refresh();
		return;
	}
	if (old_terrain && old_terrain->is_connected("assets_changed", callable_mp(this, &Terrain3DAssetDock::_on_terrain_assets_changed))) {
		old_terrain->disconnect("assets_changed", callable_mp(this, &Terrain3DAssetDock::_on_terrain_assets_changed));
	}
	_disconnect_assets_signals();
	_mesh_preview_cache.clear();

	_terrain_id = p_terrain ? p_terrain->get_instance_id() : ObjectID();
	if (p_terrain) {
		if (!p_terrain->is_connected("assets_changed", callable_mp(this, &Terrain3DAssetDock::_on_terrain_assets_changed))) {
			p_terrain->connect("assets_changed", callable_mp(this, &Terrain3DAssetDock::_on_terrain_assets_changed));
		}
		_connect_assets_signals(p_terrain);
	}
	refresh();
}

void Terrain3DAssetDock::set_tab_mode(TabMode p_mode, bool p_emit_tab_signal) {
	if (_tab_mode == p_mode) {
		return;
	}
	_tab_mode = p_mode;
	_textures_tab_btn->set_pressed_no_signal(_tab_mode == TAB_TEXTURES);
	_meshes_tab_btn->set_pressed_no_signal(_tab_mode == TAB_MESHES);
	refresh();
	if (p_emit_tab_signal) {
		emit_signal("tab_changed", int(_tab_mode));
	}
}

void Terrain3DAssetDock::select_asset_id(TabMode p_mode, int p_asset_id) {
	set_tab_mode(p_mode, false);
	_item_list->deselect_all();
	for (int i = 0; i < _item_list->get_item_count(); i++) {
		if (int(_item_list->get_item_metadata(i)) == p_asset_id) {
			_item_list->select(i, true);
			_item_list->ensure_current_is_visible();
			break;
		}
	}
	_emit_selection();
}

void Terrain3DAssetDock::refresh() {
	if (_suppress_refresh) {
		return;
	}
	const HashSet<int> &saved_selection = (_tab_mode == TAB_TEXTURES) ? _saved_texture_selection : _saved_mesh_selection;

	_item_list->clear();
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_assets().is_null()) {
		_update_tab_labels(0);
		return;
	}
	Ref<Terrain3DAssets> assets = terrain->get_assets();
	const String filter = _search_box->get_text().strip_edges().to_lower();

	if (_tab_mode == TAB_TEXTURES) {
		const int count = assets->get_texture_count();
		for (int i = 0; i < count; i++) {
			Ref<Terrain3DTextureAsset> ta = assets->get_texture_asset(i);
			if (ta.is_null()) {
				continue;
			}
			String name = ta->get_name();
			if (name.is_empty()) {
				name = "Texture " + itos(i);
			}
			if (!filter.is_empty() && !name.to_lower().contains(filter)) {
				continue;
			}
			Ref<Texture2D> icon = ta->get_albedo_texture();
			if (icon.is_null()) {
				icon = Terrain3DEditorIcons::get_icon("texture_paint");
			}
			int idx = _item_list->add_item(itos(i) + ": " + name, icon);
			_item_list->set_item_metadata(idx, i);
			_item_list->set_item_icon_modulate(idx, ta->get_albedo_color());
		}
	} else {
		const int count = assets->get_mesh_count();
		Ref<Texture2D> fallback_icon = Terrain3DEditorIcons::get_icon("multimesh");
		EditorResourcePreview *erp = EditorResourcePreview::get_singleton();

		for (int i = 0; i < count; i++) {
			Ref<Terrain3DMeshAsset> ma = assets->get_mesh_asset(i);
			if (ma.is_null()) {
				continue;
			}
			String name = ma->get_name();
			if (name.is_empty()) {
				name = "Mesh " + itos(i);
			}
			if (!filter.is_empty() && !name.to_lower().contains(filter)) {
				continue;
			}
			Ref<Texture2D> icon = ma->get_thumbnail();
			Ref<Mesh> mesh = ma->get_mesh(0);
			Ref<Material> mat_override = ma->get_material_override();
			const ObjectID mesh_id = mesh.is_valid() ? mesh->get_instance_id() : (ma->get_scene_file().is_valid() ? ma->get_scene_file()->get_instance_id() : ObjectID());
			const ObjectID mat_id = mat_override.is_valid() ? mat_override->get_instance_id() : ObjectID();

			bool needs_preview = false;
			if (icon.is_null()) {
				const MeshPreviewCacheEntry *cached = _mesh_preview_cache.getptr(i);
				if (cached && cached->mesh_id == mesh_id && cached->mat_override_id == mat_id && cached->preview.is_valid()) {
					icon = cached->preview;
				} else {
					icon = fallback_icon;
					needs_preview = true;
				}
			}
			int idx = _item_list->add_item(itos(i) + ": " + name, icon);
			_item_list->set_item_metadata(idx, i);

			// Safely request async thumbnail via Godot's EditorResourcePreview instead of synchronous RS->draw().
			if (erp && needs_preview) {
				Ref<Resource> preview_res;
				if (mesh.is_valid()) {
					if (mat_override.is_valid()) {
						Ref<Mesh> preview_mesh = mesh->duplicate(false);
						if (preview_mesh.is_valid()) {
							for (int s = 0; s < preview_mesh->get_surface_count(); s++) {
								preview_mesh->surface_set_material(s, mat_override);
							}
							preview_res = preview_mesh;
						}
					}
					if (preview_res.is_null()) {
						preview_res = mesh;
					}
				} else {
					preview_res = ma->get_scene_file();
				}
				if (preview_res.is_valid()) {
					erp->queue_edited_resource_preview(preview_res, callable_mp(this, &Terrain3DAssetDock::_on_preview_loaded).bind(idx, i, uint64_t(mesh_id), uint64_t(mat_id)));
				}
			}
		}
	}

	bool restored_any = false;
	if (!saved_selection.is_empty()) {
		for (int i = 0; i < _item_list->get_item_count(); i++) {
			if (saved_selection.has(int(_item_list->get_item_metadata(i)))) {
				_item_list->select(i, !restored_any);
				restored_any = true;
			}
		}
	}
	if (!restored_any && _item_list->get_item_count() > 0) {
		_item_list->select(0, true);
	}
	_emit_selection();
}

void Terrain3DAssetDock::_on_preview_loaded(const String &p_path, const Ref<Texture2D> &p_preview, const Ref<Texture2D> &p_small_preview, int p_item_idx, int p_asset_id, uint64_t p_mesh_id, uint64_t p_mat_override_id) {
	if (p_preview.is_null()) {
		return;
	}
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_assets().is_null()) {
		return;
	}
	Ref<Terrain3DAssets> assets = terrain->get_assets();
	if (p_asset_id < 0 || p_asset_id >= assets->get_mesh_count()) {
		return;
	}
	Ref<Terrain3DMeshAsset> ma = assets->get_mesh_asset(p_asset_id);
	if (ma.is_null()) {
		return;
	}
	Ref<Mesh> cur_mesh = ma->get_mesh(0);
	Ref<Material> cur_mat = ma->get_material_override();
	const ObjectID cur_mesh_id = cur_mesh.is_valid() ? cur_mesh->get_instance_id() : (ma->get_scene_file().is_valid() ? ma->get_scene_file()->get_instance_id() : ObjectID());
	const ObjectID cur_mat_id = cur_mat.is_valid() ? cur_mat->get_instance_id() : ObjectID();
	if (cur_mesh_id != ObjectID(p_mesh_id) || cur_mat_id != ObjectID(p_mat_override_id)) {
		return;
	}

	_mesh_preview_cache[p_asset_id] = { cur_mesh_id, cur_mat_id, p_preview };
	if (_tab_mode != TAB_MESHES) {
		return;
	}
	if (p_item_idx >= 0 && p_item_idx < _item_list->get_item_count()) {
		if (int(_item_list->get_item_metadata(p_item_idx)) == p_asset_id) {
			_item_list->set_item_icon(p_item_idx, p_preview);
		}
	}
}

void Terrain3DAssetDock::_on_tab_selected(int p_tab) {
	TabMode new_mode = TabMode(p_tab);
	if (_tab_mode != new_mode) {
		_tab_mode = new_mode;
		refresh();
	}
	emit_signal("tab_changed", int(_tab_mode));
}

void Terrain3DAssetDock::_on_search_changed(const String &p_text) {
	refresh();
}

void Terrain3DAssetDock::_on_tile_size_changed(double p_value) {
	_tile_size = CLAMP(int(p_value), 48, 144);
	_update_tile_metrics();
}

void Terrain3DAssetDock::_on_item_selected(int p_index, bool p_selected) {
	_emit_selection();
}

void Terrain3DAssetDock::_on_item_activated(int p_index) {
	_on_inspect_pressed();
}

void Terrain3DAssetDock::_emit_selection() {
	TypedArray<int> ids;
	HashSet<int> &saved_selection = (_tab_mode == TAB_TEXTURES) ? _saved_texture_selection : _saved_mesh_selection;
	saved_selection.clear();
	Vector<int> sel = _item_list->get_selected_items();
	for (int i = 0; i < sel.size(); i++) {
		int id = int(_item_list->get_item_metadata(sel[i]));
		ids.push_back(id);
		saved_selection.insert(id);
	}
	_update_tab_labels(sel.size());
	emit_signal("assets_selected", _tab_mode == TAB_MESHES, ids);
}

void Terrain3DAssetDock::_on_add_pressed() {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_assets().is_null()) {
		return;
	}
	Ref<Terrain3DAssets> assets = terrain->get_assets();
	if (_tab_mode == TAB_TEXTURES) {
		int new_id = assets->get_texture_count();
		if (new_id >= Terrain3DAssets::MAX_TEXTURES) {
			return;
		}
		Ref<Terrain3DTextureAsset> ta;
		ta.instantiate();
		ta->set_name("Texture " + itos(new_id));
		_suppress_refresh = true;
		assets->set_texture_asset(new_id, ta);
		_suppress_refresh = false;
		refresh();
		select_asset_id(TAB_TEXTURES, new_id);
		EditorInterface::get_singleton()->edit_resource(ta);
	} else {
		int new_id = assets->get_mesh_count();
		if (new_id >= Terrain3DAssets::MAX_MESHES) {
			return;
		}
		Ref<Terrain3DMeshAsset> ma;
		ma.instantiate();
		ma->set_name("Mesh " + itos(new_id));
		_suppress_refresh = true;
		assets->set_mesh_asset(new_id, ma);
		_suppress_refresh = false;
		refresh();
		select_asset_id(TAB_MESHES, new_id);
		EditorInterface::get_singleton()->edit_resource(ma);
	}
}

void Terrain3DAssetDock::_on_inspect_pressed() {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_assets().is_null()) {
		return;
	}
	Vector<int> sel = _item_list->get_selected_items();
	if (sel.is_empty()) {
		return;
	}
	int asset_id = int(_item_list->get_item_metadata(sel[0]));
	Ref<Terrain3DAssets> assets = terrain->get_assets();
	if (_tab_mode == TAB_TEXTURES) {
		Ref<Terrain3DTextureAsset> ta = assets->get_texture_asset(asset_id);
		if (ta.is_valid()) {
			EditorInterface::get_singleton()->edit_resource(ta);
		}
	} else {
		Ref<Terrain3DMeshAsset> ma = assets->get_mesh_asset(asset_id);
		if (ma.is_valid()) {
			EditorInterface::get_singleton()->edit_resource(ma);
		}
	}
}

void Terrain3DAssetDock::_on_remove_pressed() {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || terrain->get_assets().is_null()) {
		return;
	}
	Vector<int> sel = _item_list->get_selected_items();
	if (sel.is_empty()) {
		return;
	}
	Ref<Terrain3DAssets> assets = terrain->get_assets();
	Vector<int> ids;
	for (int i = 0; i < sel.size(); i++) {
		ids.push_back(int(_item_list->get_item_metadata(sel[i])));
	}
	ids.sort();
	_suppress_refresh = true;
	for (int i = ids.size() - 1; i >= 0; i--) {
		if (_tab_mode == TAB_TEXTURES) {
			assets->set_texture_asset(ids[i], Ref<Terrain3DTextureAsset>());
		} else {
			assets->set_mesh_asset(ids[i], Ref<Terrain3DMeshAsset>());
		}
	}
	if (_tab_mode == TAB_MESHES) {
		_mesh_preview_cache.clear();
	}
	_suppress_refresh = false;
	refresh();
}
