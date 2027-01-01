#pragma once

#include "editor/gui/editor_file_dialog.h"
#include "scene/gui/check_box.h"
#include "scene/gui/dialogs.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/menu_button.h"
#include "scene/gui/option_button.h"
#include "scene/gui/spin_box.h"

#include "terrain_3d.h"

class Terrain3DToolsMenu : public MenuButton {
	GDCLASS(Terrain3DToolsMenu, MenuButton);

public:
	enum MenuOption {
		MENU_DIRECTORY_SETUP,
		MENU_BAKE_MESH,
		MENU_BAKE_OCCLUDER,
		MENU_IMPORTER,
		MENU_CHANNEL_PACKER,
		MENU_REGION_MOVER,
		MENU_SAVE_DATA,
	};

private:
	ObjectID _terrain_id;

	Terrain3D *_get_terrain() const;

	// Directory Setup
	EditorFileDialog *_dir_setup_dialog = nullptr;

	// Baker dialog
	ConfirmationDialog *_bake_dialog = nullptr;
	SpinBox *_bake_lod_spin = nullptr;
	OptionButton *_bake_filter_opt = nullptr;
	bool _bake_as_occluder = false;

	// Importer dialog
	ConfirmationDialog *_import_dialog = nullptr;
	LineEdit *_imp_height_path = nullptr;
	LineEdit *_imp_control_path = nullptr;
	LineEdit *_imp_color_path = nullptr;
	SpinBox *_imp_pos_x = nullptr;
	SpinBox *_imp_pos_z = nullptr;
	SpinBox *_imp_offset = nullptr;
	SpinBox *_imp_scale = nullptr;
	SpinBox *_imp_r16_min = nullptr;
	SpinBox *_imp_r16_max = nullptr;
	SpinBox *_imp_r16_size = nullptr;

	// Channel Packer dialog
	ConfirmationDialog *_packer_dialog = nullptr;
	LineEdit *_pack_rgb_path = nullptr;
	LineEdit *_pack_a_path = nullptr;
	LineEdit *_pack_ao_path = nullptr;
	LineEdit *_pack_out_path = nullptr;
	CheckBox *_pack_invert_green = nullptr;
	CheckBox *_pack_invert_alpha = nullptr;
	CheckBox *_pack_normalize_alpha = nullptr;

	// Region Mover dialog
	ConfirmationDialog *_mover_dialog = nullptr;
	SpinBox *_move_dx_spin = nullptr;
	SpinBox *_move_dz_spin = nullptr;

	// Shared file picker
	EditorFileDialog *_file_picker = nullptr;
	LineEdit *_active_path_target = nullptr;

	void _on_menu_id_pressed(int p_id);
	void _browse_file(LineEdit *p_target, bool p_save_mode, const PackedStringArray &p_filters);
	void _on_file_picked(const String &p_path);

	void _on_dir_setup_selected(const String &p_dir);
	void _on_bake_confirmed();
	void _on_import_confirmed();
	void _on_packer_confirmed();
	void _on_mover_confirmed();

	void _ensure_dialogs();

protected:
	static void _bind_methods();

public:
	Terrain3DToolsMenu();

	void set_terrain(Terrain3D *p_terrain);
};
