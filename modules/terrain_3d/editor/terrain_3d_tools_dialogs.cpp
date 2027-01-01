#include "terrain_3d_tools_dialogs.h"

#include "core/io/dir_access.h"
#include "core/object/callable_mp.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/themes/editor_scale.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/occluder_instance_3d.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/label.h"
#include "scene/gui/popup_menu.h"

#include "terrain_3d_assets.h"
#include "terrain_3d_data.h"
#include "terrain_3d_material.h"
#include "terrain_3d_util.h"

void Terrain3DToolsMenu::_bind_methods() {
}

Terrain3DToolsMenu::Terrain3DToolsMenu() {
	set_name("Terrain3DMenu");
	set_text("Terrain");
	set_flat(true);

	PopupMenu *popup = get_popup();
	popup->add_item("Directory Setup...", MENU_DIRECTORY_SETUP);
	popup->add_separator();
	popup->add_item("Bake ArrayMesh...", MENU_BAKE_MESH);
	popup->add_item("Bake Occluder3D...", MENU_BAKE_OCCLUDER);
	popup->add_separator();
	popup->add_item("Import Height / Control / Color...", MENU_IMPORTER);
	popup->add_item("Channel Packer...", MENU_CHANNEL_PACKER);
	popup->add_item("Move All Regions...", MENU_REGION_MOVER);
	popup->add_separator();
	popup->add_item("Save All Terrain Data", MENU_SAVE_DATA);

	popup->connect("id_pressed", callable_mp(this, &Terrain3DToolsMenu::_on_menu_id_pressed));
}

Terrain3D *Terrain3DToolsMenu::_get_terrain() const {
	if (_terrain_id.is_null()) {
		return nullptr;
	}
	return Object::cast_to<Terrain3D>(ObjectDB::get_instance(_terrain_id));
}

void Terrain3DToolsMenu::set_terrain(Terrain3D *p_terrain) {
	_terrain_id = p_terrain ? p_terrain->get_instance_id() : ObjectID();
}

void Terrain3DToolsMenu::_ensure_dialogs() {
	if (_file_picker) {
		return;
	}
	Control *base = this;

	// Shared file picker
	_file_picker = memnew(EditorFileDialog);
	_file_picker->set_access(EditorFileDialog::ACCESS_FILESYSTEM);
	_file_picker->connect("file_selected", callable_mp(this, &Terrain3DToolsMenu::_on_file_picked));
	base->add_child(_file_picker);

	// 1. Directory Setup dialog
	_dir_setup_dialog = memnew(EditorFileDialog);
	_dir_setup_dialog->set_title("Select Terrain3D Data Directory");
	_dir_setup_dialog->set_file_mode(EditorFileDialog::FILE_MODE_OPEN_DIR);
	_dir_setup_dialog->set_access(EditorFileDialog::ACCESS_RESOURCES);
	_dir_setup_dialog->connect("dir_selected", callable_mp(this, &Terrain3DToolsMenu::_on_dir_setup_selected));
	base->add_child(_dir_setup_dialog);

	// 2. Baker dialog
	_bake_dialog = memnew(ConfirmationDialog);
	_bake_dialog->set_title("Bake Terrain3D Mesh");
	_bake_dialog->connect("confirmed", callable_mp(this, &Terrain3DToolsMenu::_on_bake_confirmed));
	{
		GridContainer *grid = memnew(GridContainer);
		grid->set_columns(2);
		_bake_dialog->add_child(grid);

		Label *lod_lbl = memnew(Label);
		lod_lbl->set_text("LOD (0 = highest, 8 = lowest):");
		grid->add_child(lod_lbl);

		_bake_lod_spin = memnew(SpinBox);
		_bake_lod_spin->set_min(0);
		_bake_lod_spin->set_max(8);
		_bake_lod_spin->set_step(1);
		_bake_lod_spin->set_value(4);
		grid->add_child(_bake_lod_spin);

		Label *flt_lbl = memnew(Label);
		flt_lbl->set_text("Height Filter:");
		grid->add_child(flt_lbl);

		_bake_filter_opt = memnew(OptionButton);
		_bake_filter_opt->add_item("Nearest (Mesh)", Terrain3DData::HEIGHT_FILTER_NEAREST);
		_bake_filter_opt->add_item("Minimum (Occluder)", Terrain3DData::HEIGHT_FILTER_MINIMUM);
		grid->add_child(_bake_filter_opt);
	}
	base->add_child(_bake_dialog);

	auto make_path_row = [&](GridContainer *p_grid, const String &p_label, LineEdit *&r_edit, bool p_save, const PackedStringArray &p_filters) {
		Label *lbl = memnew(Label);
		lbl->set_text(p_label);
		p_grid->add_child(lbl);

		HBoxContainer *hb = memnew(HBoxContainer);
		hb->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		r_edit = memnew(LineEdit);
		r_edit->set_h_size_flags(Control::SIZE_EXPAND_FILL);
		r_edit->set_custom_minimum_size(Size2(260, 0) * EDSCALE);
		hb->add_child(r_edit);

		Button *btn = memnew(Button);
		btn->set_text("...");
		btn->connect("pressed", callable_mp(this, &Terrain3DToolsMenu::_browse_file).bind(r_edit, p_save, p_filters));
		hb->add_child(btn);
		p_grid->add_child(hb);
	};

	PackedStringArray img_filters = { "*.exr,*.r16,*.raw,*.png,*.webp,*.jpg,*.tres,*.res ; Terrain Images" };
	PackedStringArray png_filters = { "*.png ; PNG Image", "*.exr ; EXR Image" };

	// 3. Importer dialog
	_import_dialog = memnew(ConfirmationDialog);
	_import_dialog->set_title("Import Terrain3D Maps");
	_import_dialog->set_ok_button_text("Import");
	_import_dialog->connect("confirmed", callable_mp(this, &Terrain3DToolsMenu::_on_import_confirmed));
	{
		GridContainer *grid = memnew(GridContainer);
		grid->set_columns(2);
		_import_dialog->add_child(grid);

		make_path_row(grid, "Height Map:", _imp_height_path, false, img_filters);
		make_path_row(grid, "Control Map:", _imp_control_path, false, img_filters);
		make_path_row(grid, "Color Map:", _imp_color_path, false, img_filters);

		auto add_spin = [&](const String &p_lbl, double p_min, double p_max, double p_step, double p_val, SpinBox *&r_spin) {
			Label *l = memnew(Label);
			l->set_text(p_lbl);
			grid->add_child(l);
			r_spin = memnew(SpinBox);
			r_spin->set_min(p_min);
			r_spin->set_max(p_max);
			r_spin->set_step(p_step);
			r_spin->set_value(p_val);
			grid->add_child(r_spin);
		};

		add_spin("World Pos X:", -100000.0, 100000.0, 1.0, 0.0, _imp_pos_x);
		add_spin("World Pos Z:", -100000.0, 100000.0, 1.0, 0.0, _imp_pos_z);
		add_spin("Height Offset:", -10000.0, 10000.0, 0.5, 0.0, _imp_offset);
		add_spin("Height Scale:", 0.001, 10000.0, 0.1, 1.0, _imp_scale);
		add_spin("R16 Min Height:", -10000.0, 10000.0, 1.0, 0.0, _imp_r16_min);
		add_spin("R16 Max Height:", -10000.0, 10000.0, 1.0, 255.0, _imp_r16_max);
		add_spin("R16 Size (0=Auto):", 0.0, 16384.0, 64.0, 0.0, _imp_r16_size);
	}
	base->add_child(_import_dialog);

	// 4. Channel Packer dialog
	_packer_dialog = memnew(ConfirmationDialog);
	_packer_dialog->set_title("Terrain3D Channel Packer");
	_packer_dialog->set_ok_button_text("Pack & Save");
	_packer_dialog->connect("confirmed", callable_mp(this, &Terrain3DToolsMenu::_on_packer_confirmed));
	{
		GridContainer *grid = memnew(GridContainer);
		grid->set_columns(2);
		_packer_dialog->add_child(grid);

		make_path_row(grid, "RGB Source (Albedo or Normal):", _pack_rgb_path, false, img_filters);
		make_path_row(grid, "Alpha Source (Height or Roughness):", _pack_a_path, false, img_filters);
		make_path_row(grid, "AO Source (Optional, for Albedo):", _pack_ao_path, false, img_filters);
		make_path_row(grid, "Output File (.png/.exr):", _pack_out_path, true, png_filters);

		_pack_invert_green = memnew(CheckBox);
		_pack_invert_green->set_text("Invert Green Channel (DX -> GL Normal)");
		grid->add_child(memnew(Control));
		grid->add_child(_pack_invert_green);

		_pack_invert_alpha = memnew(CheckBox);
		_pack_invert_alpha->set_text("Invert Alpha (Gloss -> Roughness)");
		grid->add_child(memnew(Control));
		grid->add_child(_pack_invert_alpha);

		_pack_normalize_alpha = memnew(CheckBox);
		_pack_normalize_alpha->set_text("Normalize Alpha Range");
		grid->add_child(memnew(Control));
		grid->add_child(_pack_normalize_alpha);
	}
	base->add_child(_packer_dialog);

	// 5. Region Mover dialog
	_mover_dialog = memnew(ConfirmationDialog);
	_mover_dialog->set_title("Move All Terrain3D Regions");
	_mover_dialog->set_ok_button_text("Move");
	_mover_dialog->connect("confirmed", callable_mp(this, &Terrain3DToolsMenu::_on_mover_confirmed));
	{
		GridContainer *grid = memnew(GridContainer);
		grid->set_columns(2);
		_mover_dialog->add_child(grid);

		Label *lx = memnew(Label);
		lx->set_text("Region Offset X:");
		grid->add_child(lx);
		_move_dx_spin = memnew(SpinBox);
		_move_dx_spin->set_min(-32);
		_move_dx_spin->set_max(32);
		_move_dx_spin->set_step(1);
		_move_dx_spin->set_value(0);
		grid->add_child(_move_dx_spin);

		Label *lz = memnew(Label);
		lz->set_text("Region Offset Z:");
		grid->add_child(lz);
		_move_dz_spin = memnew(SpinBox);
		_move_dz_spin->set_min(-32);
		_move_dz_spin->set_max(32);
		_move_dz_spin->set_step(1);
		_move_dz_spin->set_value(0);
		grid->add_child(_move_dz_spin);
	}
	base->add_child(_mover_dialog);
}

void Terrain3DToolsMenu::_browse_file(LineEdit *p_target, bool p_save_mode, const PackedStringArray &p_filters) {
	_active_path_target = p_target;
	_file_picker->clear_filters();
	for (int i = 0; i < p_filters.size(); i++) {
		_file_picker->add_filter(p_filters[i]);
	}
	_file_picker->set_file_mode(p_save_mode ? EditorFileDialog::FILE_MODE_SAVE_FILE : EditorFileDialog::FILE_MODE_OPEN_FILE);
	_file_picker->popup_file_dialog();
}

void Terrain3DToolsMenu::_on_file_picked(const String &p_path) {
	if (_active_path_target) {
		_active_path_target->set_text(p_path);
	}
}

void Terrain3DToolsMenu::_on_menu_id_pressed(int p_id) {
	Terrain3D *terrain = _get_terrain();
	if (!terrain) {
		return;
	}
	_ensure_dialogs();

	switch (p_id) {
		case MENU_DIRECTORY_SETUP: {
			_dir_setup_dialog->popup_file_dialog();
		} break;
		case MENU_BAKE_MESH: {
			_bake_as_occluder = false;
			_bake_dialog->set_title("Bake Terrain3D ArrayMesh");
			_bake_filter_opt->select(0);
			_bake_dialog->popup_centered();
		} break;
		case MENU_BAKE_OCCLUDER: {
			_bake_as_occluder = true;
			_bake_dialog->set_title("Bake Terrain3D Occluder3D");
			_bake_filter_opt->select(1);
			_bake_dialog->popup_centered();
		} break;
		case MENU_IMPORTER: {
			_import_dialog->popup_centered();
		} break;
		case MENU_CHANNEL_PACKER: {
			_packer_dialog->popup_centered();
		} break;
		case MENU_REGION_MOVER: {
			_mover_dialog->popup_centered();
		} break;
		case MENU_SAVE_DATA: {
			if (!terrain->get_data_directory().is_empty() && terrain->get_data()) {
				terrain->get_data()->save_directory(terrain->get_data_directory());
			}
			if (terrain->get_material().is_valid()) {
				terrain->get_material()->save();
			}
			if (terrain->get_assets().is_valid()) {
				terrain->get_assets()->save();
			}
		} break;
	}
}

void Terrain3DToolsMenu::_on_dir_setup_selected(const String &p_dir) {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || p_dir.is_empty()) {
		return;
	}
	DirAccess::make_dir_recursive_absolute(p_dir);
	terrain->set_data_directory(p_dir);
	if (terrain->get_data() && terrain->get_data()->get_region_count() == 0) {
		terrain->get_data()->add_region_blank(Vector2i(0, 0), true);
	}
	if (terrain->get_assets().is_valid()) {
		terrain->get_assets()->save(p_dir.path_join("assets.tres"));
	}
	if (terrain->get_material().is_valid()) {
		terrain->get_material()->save(p_dir.path_join("material.tres"));
	}
	if (terrain->get_data()) {
		terrain->get_data()->save_directory(p_dir);
	}
	if (EditorFileSystem::get_singleton() && !EditorFileSystem::get_singleton()->is_scanning()) {
		EditorFileSystem::get_singleton()->scan();
	}
}

void Terrain3DToolsMenu::_on_bake_confirmed() {
	Terrain3D *terrain = _get_terrain();
	if (!terrain) {
		return;
	}
	int lod = int(_bake_lod_spin->get_value());
	Terrain3DData::HeightFilter flt = Terrain3DData::HeightFilter(_bake_filter_opt->get_selected_id());
	Ref<Mesh> mesh = terrain->bake_mesh(lod, flt);
	if (mesh.is_null() || mesh->get_surface_count() == 0) {
		ERR_PRINT("Terrain3D Bake: failed to generate mesh (no active regions?).");
		return;
	}

	Node *owner = terrain->get_owner();
	if (!owner) {
		owner = EditorNode::get_singleton()->get_edited_scene();
	}
	Node *parent = terrain->get_parent() ? terrain->get_parent() : owner;
	if (!parent) {
		return;
	}

	Node *created_node = nullptr;
	String action_name;
	if (!_bake_as_occluder) {
		MeshInstance3D *mi = memnew(MeshInstance3D);
		mi->set_name("Terrain3D_BakedMesh_LOD" + itos(lod));
		mi->set_mesh(mesh);
		created_node = mi;
		action_name = "Bake Terrain3D ArrayMesh";
	} else {
		Array arrays = mesh->surface_get_arrays(0);
		PackedVector3Array verts = arrays[Mesh::ARRAY_VERTEX];
		PackedInt32Array indices = arrays[Mesh::ARRAY_INDEX];
		if (indices.is_empty()) {
			indices.resize(verts.size());
			for (int i = 0; i < verts.size(); i++) {
				indices.write[i] = i;
			}
		}
		Ref<ArrayOccluder3D> occ;
		occ.instantiate();
		occ->set_arrays(verts, indices);

		OccluderInstance3D *oi = memnew(OccluderInstance3D);
		oi->set_name("Terrain3D_Occluder_LOD" + itos(lod));
		oi->set_occluder(occ);
		created_node = oi;
		action_name = "Bake Terrain3D Occluder3D";
	}

	EditorUndoRedoManager *ur = EditorUndoRedoManager::get_singleton();
	if (ur) {
		ur->create_action(action_name);
		ur->add_do_method(parent, "add_child", created_node, true);
		ur->add_do_method(created_node, "set_owner", owner);
		ur->add_do_reference(created_node);
		ur->add_undo_method(parent, "remove_child", created_node);
		ur->commit_action();
	} else {
		parent->add_child(created_node, true);
		created_node->set_owner(owner);
	}
}

void Terrain3DToolsMenu::_on_import_confirmed() {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || !terrain->get_data()) {
		return;
	}
	const Vector2 r16_range(real_t(_imp_r16_min->get_value()), real_t(_imp_r16_max->get_value()));
	const int r16_sz = int(_imp_r16_size->get_value());
	const Vector2i r16_vsize(r16_sz, r16_sz);

	TypedArray<Image> images;
	images.resize(TYPE_MAX);

	auto load_opt = [&](LineEdit *p_edit) -> Ref<Image> {
		String p = p_edit->get_text().strip_edges();
		if (p.is_empty()) {
			return Ref<Image>();
		}
		return Terrain3DUtil::load_image(p, ResourceFormatLoader::CACHE_MODE_IGNORE, r16_range, r16_vsize);
	};

	images[TYPE_HEIGHT] = load_opt(_imp_height_path);
	images[TYPE_CONTROL] = load_opt(_imp_control_path);
	images[TYPE_COLOR] = load_opt(_imp_color_path);

	Vector3 pos(real_t(_imp_pos_x->get_value()), 0.0f, real_t(_imp_pos_z->get_value()));
	terrain->get_data()->import_images(images, pos, real_t(_imp_offset->get_value()), real_t(_imp_scale->get_value()));
}

void Terrain3DToolsMenu::_on_packer_confirmed() {
	String out_path = _pack_out_path->get_text().strip_edges();
	if (out_path.is_empty()) {
		ERR_PRINT("Terrain3D Channel Packer: Output path is empty.");
		return;
	}
	auto load_opt = [&](LineEdit *p_edit) -> Ref<Image> {
		String p = p_edit->get_text().strip_edges();
		if (p.is_empty()) {
			return Ref<Image>();
		}
		return Terrain3DUtil::load_image(p, ResourceFormatLoader::CACHE_MODE_IGNORE);
	};

	Ref<Image> src_rgb = load_opt(_pack_rgb_path);
	Ref<Image> src_a = load_opt(_pack_a_path);
	Ref<Image> src_ao = load_opt(_pack_ao_path);

	Ref<Image> packed = Terrain3DUtil::pack_image(
			src_rgb,
			src_a,
			src_ao,
			_pack_invert_green->is_pressed(),
			_pack_invert_alpha->is_pressed(),
			_pack_normalize_alpha->is_pressed());
	if (packed.is_null() || packed->is_empty()) {
		ERR_PRINT("Terrain3D Channel Packer: Failed to pack images.");
		return;
	}

	Error err = OK;
	if (out_path.get_extension().to_lower() == "exr") {
		err = packed->save_exr(out_path, false);
	} else {
		err = packed->save_png(out_path);
	}
	if (err != OK) {
		ERR_PRINT("Terrain3D Channel Packer: Failed to save packed image to " + out_path);
	} else if (EditorFileSystem::get_singleton() && !EditorFileSystem::get_singleton()->is_scanning()) {
		EditorFileSystem::get_singleton()->scan();
	}
}

void Terrain3DToolsMenu::_on_mover_confirmed() {
	Terrain3D *terrain = _get_terrain();
	if (!terrain || !terrain->get_data()) {
		return;
	}
	Vector2i delta(int(_move_dx_spin->get_value()), int(_move_dz_spin->get_value()));
	if (delta == Vector2i(0, 0)) {
		return;
	}
	Terrain3DData *data = terrain->get_data();
	TypedArray<Vector2i> old_locs = data->get_region_locations().duplicate();

	// Pre-validate all target locations before mutating anything to avoid losing out-of-bounds regions.
	for (int i = 0; i < old_locs.size(); i++) {
		Vector2i loc = old_locs[i];
		Vector2i dst = loc + delta;
		if (data->get_region_map_index(dst) < 0) {
			ERR_PRINT(vformat("Terrain3D Region Mover: moving region (%d, %d) by (%d, %d) exceeds valid region map bounds. Move cancelled.", loc.x, loc.y, delta.x, delta.y));
			return;
		}
	}

	Vector<Ref<Terrain3DRegion>> moved_regions;
	for (int i = 0; i < old_locs.size(); i++) {
		Vector2i loc = old_locs[i];
		Ref<Terrain3DRegion> reg = data->get_region(loc);
		if (reg.is_valid() && !reg->is_deleted()) {
			Ref<Terrain3DRegion> copy = reg->duplicate(true);
			copy->set_location(loc + delta);
			copy->set_modified(true);
			moved_regions.push_back(copy);
		}
	}
	for (int i = 0; i < old_locs.size(); i++) {
		Ref<Terrain3DRegion> reg = data->get_region(old_locs[i]);
		if (reg.is_valid()) {
			data->remove_region(reg, false);
		}
	}
	for (int i = 0; i < moved_regions.size(); i++) {
		data->add_region(moved_regions[i], false);
	}
	data->update_maps(TYPE_MAX, true, false);
}
