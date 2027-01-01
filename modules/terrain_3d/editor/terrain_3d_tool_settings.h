#pragma once

#include "scene/gui/box_container.h"
#include "scene/gui/button.h"
#include "scene/gui/check_box.h"
#include "scene/gui/color_picker.h"
#include "scene/gui/grid_container.h"
#include "scene/gui/label.h"
#include "scene/gui/popup.h"
#include "scene/gui/spin_box.h"

#include "terrain_3d.h"
#include "terrain_3d_editor.h"
#include "terrain_3d_editor_brushes.h"

class Terrain3DToolSettings : public HBoxContainer {
	GDCLASS(Terrain3DToolSettings, HBoxContainer);

private:
	Terrain3DEditorBrushes _brushes;
	int _selected_brush_index = 0;

	// Brush picker button + grid popup
	Button *_brush_button = nullptr;
	PopupPanel *_brush_popup = nullptr;
	GridContainer *_brush_grid = nullptr;
	bool _brushes_populated = false;

	Label *_instructions_label = nullptr;

	// Core brush controls
	HBoxContainer *_size_box = nullptr;
	SpinBox *_size_spin = nullptr;

	HBoxContainer *_strength_box = nullptr;
	SpinBox *_strength_spin = nullptr;

	HBoxContainer *_height_box = nullptr;
	SpinBox *_height_spin = nullptr;
	Button *_height_picker_btn = nullptr;

	HBoxContainer *_color_box = nullptr;
	ColorPickerButton *_color_picker = nullptr;
	Button *_color_picker_btn = nullptr;

	HBoxContainer *_roughness_box = nullptr;
	SpinBox *_roughness_spin = nullptr;
	Button *_roughness_picker_btn = nullptr;

	// Texture controls
	CheckBox *_enable_texture_cb = nullptr;
	Button *_texture_picker_btn = nullptr;
	CheckBox *_texture_filter_cb = nullptr;
	HBoxContainer *_margin_box = nullptr;
	SpinBox *_margin_spin = nullptr;

	HBoxContainer *_slope_box = nullptr;
	SpinBox *_slope_min_spin = nullptr;
	SpinBox *_slope_max_spin = nullptr;

	HBoxContainer *_angle_box = nullptr;
	CheckBox *_enable_angle_cb = nullptr;
	SpinBox *_angle_spin = nullptr;
	CheckBox *_dynamic_angle_cb = nullptr;

	HBoxContainer *_scale_box = nullptr;
	CheckBox *_enable_scale_cb = nullptr;
	SpinBox *_scale_spin = nullptr;

	// Instancer submenu buttons & controls
	Button *_inst_height_btn = nullptr;
	PopupPanel *_inst_height_popup = nullptr;
	SpinBox *_inst_height_offset_spin = nullptr;
	SpinBox *_inst_random_height_spin = nullptr;

	Button *_inst_scale_btn = nullptr;
	PopupPanel *_inst_scale_popup = nullptr;
	SpinBox *_inst_fixed_scale_spin = nullptr;
	SpinBox *_inst_random_scale_spin = nullptr;

	Button *_inst_rot_btn = nullptr;
	PopupPanel *_inst_rot_popup = nullptr;
	SpinBox *_inst_fixed_spin_spin = nullptr;
	SpinBox *_inst_random_spin_spin = nullptr;
	SpinBox *_inst_fixed_tilt_spin = nullptr;
	SpinBox *_inst_random_tilt_spin = nullptr;
	CheckBox *_inst_align_normal_cb = nullptr;

	Button *_inst_color_btn = nullptr;
	PopupPanel *_inst_color_popup = nullptr;
	ColorPickerButton *_inst_vertex_color_picker = nullptr;
	SpinBox *_inst_random_hue_spin = nullptr;
	SpinBox *_inst_random_darken_spin = nullptr;

	Button *_inst_col_btn = nullptr;
	PopupPanel *_inst_col_popup = nullptr;
	CheckBox *_inst_on_collision_cb = nullptr;
	SpinBox *_inst_raycast_height_spin = nullptr;

	// Advanced submenu
	Button *_advanced_btn = nullptr;
	PopupPanel *_advanced_popup = nullptr;
	CheckBox *_auto_regions_cb = nullptr;
	CheckBox *_show_brush_texture_cb = nullptr;
	CheckBox *_align_to_view_cb = nullptr;
	SpinBox *_brush_spin_speed_spin = nullptr;
	SpinBox *_gamma_spin = nullptr;

	TypedArray<int> _selected_texture_ids;
	TypedArray<int> _selected_mesh_ids;
	PackedVector3Array _gradient_points;

	bool _modifier_shift = false;
	bool _modifier_ctrl = false;
	bool _modifier_alt = false;

	Terrain3DEditor::Tool _picking_tool = Terrain3DEditor::TOOL_MAX;

	VBoxContainer *_create_submenu(const String &p_title, Button *&r_btn, PopupPanel *&r_popup);
	Button *_create_picker_button(Terrain3DEditor::Tool p_tool, const String &p_tooltip);
	void _update_picker_icons();
	void _on_picker_toggled(bool p_pressed, int p_tool);
	void _popup_above_button(Button *p_btn, PopupPanel *p_popup);
	void _on_brush_button_pressed();
	void _on_brush_selected(int p_index);
	void _on_submenu_pressed(Button *p_btn, PopupPanel *p_popup);

	void _emit_changed();
	void _on_value_changed(double p_val);
	void _on_toggled(bool p_pressed);
	void _on_color_changed(const Color &p_color);

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	Terrain3DToolSettings();

	void ensure_brushes_initialized();
	void update_visibility_for_tool(Terrain3DEditor::Tool p_tool, Terrain3DEditor::Operation p_op);

	void set_size(real_t p_size);
	real_t get_size() const;
	void set_strength(real_t p_strength);
	real_t get_strength() const;
	void set_height(real_t p_height);
	real_t get_height() const;
	void set_color(const Color &p_color);
	Color get_color() const;
	void set_roughness(real_t p_roughness);
	real_t get_roughness() const;
	bool is_show_brush_texture() const;
	bool is_align_to_view() const;

	void inverse_slope_range();

	void set_selected_texture_ids(const TypedArray<int> &p_ids);
	void set_selected_mesh_ids(const TypedArray<int> &p_ids);
	void set_gradient_points(const PackedVector3Array &p_points);
	void set_modifiers(bool p_shift, bool p_ctrl, bool p_alt);

	bool is_picking() const { return _picking_tool != Terrain3DEditor::TOOL_MAX; }
	Terrain3DEditor::Tool get_picking_tool() const { return _picking_tool; }
	void clear_picking();

	Ref<ImageTexture> get_current_brush_texture() const;
	Dictionary build_brush_data() const;
};
