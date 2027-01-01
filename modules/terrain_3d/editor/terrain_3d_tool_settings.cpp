#include "terrain_3d_tool_settings.h"

#include "core/object/callable_mp.h"
#include "editor/editor_string_names.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/separator.h"
#include "terrain_3d_editor_icons.h"

void Terrain3DToolSettings::_bind_methods() {
	ADD_SIGNAL(MethodInfo("settings_changed"));
}

void Terrain3DToolSettings::_emit_changed() {
	emit_signal("settings_changed");
}

void Terrain3DToolSettings::_on_value_changed(double p_val) {
	_emit_changed();
}

void Terrain3DToolSettings::_on_toggled(bool p_pressed) {
	_emit_changed();
}

void Terrain3DToolSettings::_on_color_changed(const Color &p_color) {
	_emit_changed();
}

void Terrain3DToolSettings::_notification(int p_what) {
	if (p_what == NOTIFICATION_ENTER_TREE || p_what == NOTIFICATION_THEME_CHANGED) {
		_update_picker_icons();
	}
}

Button *Terrain3DToolSettings::_create_picker_button(Terrain3DEditor::Tool p_tool, const String &p_tooltip) {
	Button *btn = memnew(Button);
	btn->set_toggle_mode(true);
	btn->set_flat(true);
	btn->set_focus_mode(FOCUS_NONE);
	btn->set_tooltip_text(p_tooltip);
	btn->set_custom_minimum_size(Size2(26, 26) * EDSCALE);
	btn->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_picker_toggled).bind(int(p_tool)));
	return btn;
}

void Terrain3DToolSettings::_update_picker_icons() {
	Ref<Texture2D> pick_icon = has_theme_icon(SNAME("ColorPick"), EditorStringName(EditorIcons))
			? get_theme_icon(SNAME("ColorPick"), EditorStringName(EditorIcons))
			: Ref<Texture2D>();
	Ref<Texture2D> checked_icon = Terrain3DEditorIcons::get_icon("picker_checked");
	auto apply_icon = [&](Button *p_btn, Terrain3DEditor::Tool p_tool) {
		if (!p_btn) {
			return;
		}
		bool active = (_picking_tool == p_tool);
		p_btn->set_button_icon((active && checked_icon.is_valid()) ? checked_icon : pick_icon);
	};
	apply_icon(_height_picker_btn, Terrain3DEditor::HEIGHT);
	apply_icon(_color_picker_btn, Terrain3DEditor::COLOR);
	apply_icon(_roughness_picker_btn, Terrain3DEditor::ROUGHNESS);
	apply_icon(_texture_picker_btn, Terrain3DEditor::TEXTURE);
}

void Terrain3DToolSettings::_on_picker_toggled(bool p_pressed, int p_tool) {
	Terrain3DEditor::Tool tool = static_cast<Terrain3DEditor::Tool>(p_tool);
	if (p_pressed) {
		_picking_tool = tool;
		Button *btns[4] = { _height_picker_btn, _color_picker_btn, _roughness_picker_btn, _texture_picker_btn };
		Terrain3DEditor::Tool tools[4] = { Terrain3DEditor::HEIGHT, Terrain3DEditor::COLOR, Terrain3DEditor::ROUGHNESS, Terrain3DEditor::TEXTURE };
		for (int i = 0; i < 4; i++) {
			if (btns[i] && tools[i] != tool && btns[i]->is_pressed()) {
				btns[i]->set_pressed_no_signal(false);
			}
		}
	} else if (_picking_tool == tool) {
		_picking_tool = Terrain3DEditor::TOOL_MAX;
	}
	_update_picker_icons();
}

void Terrain3DToolSettings::clear_picking() {
	if (_picking_tool == Terrain3DEditor::TOOL_MAX) {
		return;
	}
	_picking_tool = Terrain3DEditor::TOOL_MAX;
	Button *btns[4] = { _height_picker_btn, _color_picker_btn, _roughness_picker_btn, _texture_picker_btn };
	for (int i = 0; i < 4; i++) {
		if (btns[i] && btns[i]->is_pressed()) {
			btns[i]->set_pressed_no_signal(false);
		}
	}
	_update_picker_icons();
}

void Terrain3DToolSettings::_popup_above_button(Button *p_btn, PopupPanel *p_popup) {
	if (!p_btn || !p_popup) {
		return;
	}
	p_popup->reset_size();
	Size2 pop_size = p_popup->get_contents_minimum_size() + Size2(20, 20) * EDSCALE;
	Rect2 btn_rect = p_btn->get_screen_rect();
	Vector2 pos(btn_rect.position.x, btn_rect.position.y - pop_size.y - 4 * EDSCALE);
	if (pos.y < 0) {
		pos.y = btn_rect.position.y + btn_rect.size.y + 4 * EDSCALE;
	}
	p_popup->popup(Rect2i(pos, pop_size));
}

void Terrain3DToolSettings::_on_brush_button_pressed() {
	ensure_brushes_initialized();
	_popup_above_button(_brush_button, _brush_popup);
}

void Terrain3DToolSettings::_on_brush_selected(int p_index) {
	ensure_brushes_initialized();
	_selected_brush_index = CLAMP(p_index, 0, _brushes.get_count() - 1);
	const Terrain3DBrushPreset &p = _brushes.get_preset(_selected_brush_index);
	_brush_button->set_button_icon(p.icon_texture);
	_brush_button->set_tooltip_text("Brush: " + p.name + " (click to change)");
	_brush_popup->hide();
	_emit_changed();
}

void Terrain3DToolSettings::_on_submenu_pressed(Button *p_btn, PopupPanel *p_popup) {
	_popup_above_button(p_btn, p_popup);
}

VBoxContainer *Terrain3DToolSettings::_create_submenu(const String &p_title, Button *&r_btn, PopupPanel *&r_popup) {
	r_btn = memnew(Button);
	r_btn->set_text(p_title);
	r_btn->set_v_size_flags(Control::SIZE_SHRINK_CENTER);
	add_child(r_btn);

	r_popup = memnew(PopupPanel);
	r_btn->add_child(r_popup);

	VBoxContainer *vb = memnew(VBoxContainer);
	vb->add_theme_constant_override("separation", Math::round(6 * EDSCALE));
	r_popup->add_child(vb);

	r_btn->connect("pressed", callable_mp(this, &Terrain3DToolSettings::_on_submenu_pressed).bind(r_btn, r_popup));
	return vb;
}

Terrain3DToolSettings::Terrain3DToolSettings() {
	set_name("Terrain3DToolSettings");
	add_theme_constant_override("separation", Math::round(6 * EDSCALE));

	_selected_texture_ids.push_back(0);
	_selected_mesh_ids.push_back(0);

	// Brush selector button + 7-column grid popup (lazily populated on first terrain edit)
	_brush_button = memnew(Button);
	_brush_button->set_custom_minimum_size(Size2(32, 32) * EDSCALE);
	_brush_button->set_expand_icon(true);
	_brush_button->set_icon_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	_brush_button->set_tooltip_text("Select Brush");
	_brush_button->connect("pressed", callable_mp(this, &Terrain3DToolSettings::_on_brush_button_pressed));
	add_child(_brush_button);

	_brush_popup = memnew(PopupPanel);
	_brush_button->add_child(_brush_popup);

	_brush_grid = memnew(GridContainer);
	_brush_grid->set_columns(7);
	_brush_grid->add_theme_constant_override("h_separation", Math::round(4 * EDSCALE));
	_brush_grid->add_theme_constant_override("v_separation", Math::round(4 * EDSCALE));
	_brush_popup->add_child(_brush_grid);

	_instructions_label = memnew(Label);
	_instructions_label->set_text("Click the terrain to add a region. CTRL+Click to remove. Or select another tool on the left.");
	_instructions_label->hide();
	add_child(_instructions_label);

	auto make_spin = [&](Control *p_parent, const String &p_label, double p_min, double p_max, double p_step, double p_val, const String &p_suffix, bool p_allow_greater, bool p_allow_lesser, HBoxContainer *&r_box, SpinBox *&r_spin) {
		r_box = memnew(HBoxContainer);
		r_box->add_theme_constant_override("separation", Math::round(3 * EDSCALE));
		Label *lbl = memnew(Label);
		lbl->set_text(p_label);
		r_box->add_child(lbl);

		r_spin = memnew(SpinBox);
		r_spin->set_min(p_min);
		r_spin->set_max(p_max);
		r_spin->set_step(p_step);
		r_spin->set_allow_greater(p_allow_greater);
		r_spin->set_allow_lesser(p_allow_lesser);
		r_spin->set_value(p_val);
		if (!p_suffix.is_empty()) {
			r_spin->set_suffix(p_suffix);
		}
		r_spin->set_custom_minimum_size(Size2(72, 0) * EDSCALE);
		r_spin->connect("value_changed", callable_mp(this, &Terrain3DToolSettings::_on_value_changed));
		r_box->add_child(r_spin);
		p_parent->add_child(r_box);
	};

	make_spin(this, "Size", 0.1, 200.0, 1.0, 20.0, "m", true, false, _size_box, _size_spin);
	make_spin(this, "Strength", 1.0, 100.0, 1.0, 33.0, "%", true, false, _strength_box, _strength_spin);
	make_spin(this, "Height", -500.0, 500.0, 0.1, 20.0, "m", true, true, _height_box, _height_spin);
	_height_picker_btn = _create_picker_button(Terrain3DEditor::HEIGHT, "Pick Height from terrain (Alt+Click to pick, Ctrl+Click to pick & brush)");
	_height_box->add_child(_height_picker_btn);

	// Color picker
	_color_box = memnew(HBoxContainer);
	Label *col_lbl = memnew(Label);
	col_lbl->set_text("Color");
	_color_box->add_child(col_lbl);
	_color_picker = memnew(ColorPickerButton);
	_color_picker->set_pick_color(Color(1.0f, 1.0f, 1.0f, 1.0f));
	_color_picker->set_edit_alpha(false);
	_color_picker->set_custom_minimum_size(Size2(42, 0) * EDSCALE);
	_color_picker->connect("color_changed", callable_mp(this, &Terrain3DToolSettings::_on_color_changed));
	_color_box->add_child(_color_picker);
	_color_picker_btn = _create_picker_button(Terrain3DEditor::COLOR, "Pick Color from terrain (or Alt+Click)");
	_color_box->add_child(_color_picker_btn);
	add_child(_color_box);

	make_spin(this, "Roughness", -100.0, 100.0, 1.0, -50.0, "%", false, false, _roughness_box, _roughness_spin);
	_roughness_picker_btn = _create_picker_button(Terrain3DEditor::ROUGHNESS, "Pick Roughness from terrain (or Alt+Click)");
	_roughness_box->add_child(_roughness_picker_btn);

	// Texture painting controls
	_enable_texture_cb = memnew(CheckBox);
	_enable_texture_cb->set_text("Texture");
	_enable_texture_cb->set_pressed(true);
	_enable_texture_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
	add_child(_enable_texture_cb);
	_texture_picker_btn = _create_picker_button(Terrain3DEditor::TEXTURE, "Pick Texture from terrain (or Alt+Click)");
	add_child(_texture_picker_btn);

	_texture_filter_cb = memnew(CheckBox);
	_texture_filter_cb->set_text("Filter");
	_texture_filter_cb->set_pressed(false);
	_texture_filter_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
	add_child(_texture_filter_cb);

	make_spin(this, "Margin", -50.0, 50.0, 1.0, 0.0, "", true, true, _margin_box, _margin_spin);

	// Slope filter
	_slope_box = memnew(HBoxContainer);
	Label *slope_lbl = memnew(Label);
	slope_lbl->set_text("Slope");
	_slope_box->add_child(slope_lbl);
	_slope_min_spin = memnew(SpinBox);
	_slope_min_spin->set_min(0.0);
	_slope_min_spin->set_max(90.0);
	_slope_min_spin->set_step(1.0);
	_slope_min_spin->set_value(0.0);
	_slope_min_spin->set_suffix(U"\u00B0");
	_slope_min_spin->set_custom_minimum_size(Size2(58, 0) * EDSCALE);
	_slope_min_spin->connect("value_changed", callable_mp(this, &Terrain3DToolSettings::_on_value_changed));
	_slope_box->add_child(_slope_min_spin);
	_slope_max_spin = memnew(SpinBox);
	_slope_max_spin->set_min(0.0);
	_slope_max_spin->set_max(90.0);
	_slope_max_spin->set_step(1.0);
	_slope_max_spin->set_value(90.0);
	_slope_max_spin->set_suffix(U"\u00B0");
	_slope_max_spin->set_custom_minimum_size(Size2(58, 0) * EDSCALE);
	_slope_max_spin->connect("value_changed", callable_mp(this, &Terrain3DToolSettings::_on_value_changed));
	_slope_box->add_child(_slope_max_spin);
	add_child(_slope_box);

	// Texture angle
	_angle_box = memnew(HBoxContainer);
	_enable_angle_cb = memnew(CheckBox);
	_enable_angle_cb->set_text("Angle");
	_enable_angle_cb->set_pressed(true);
	_enable_angle_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
	_angle_box->add_child(_enable_angle_cb);
	_angle_spin = memnew(SpinBox);
	_angle_spin->set_min(0.0);
	_angle_spin->set_max(337.5);
	_angle_spin->set_step(22.5);
	_angle_spin->set_value(0.0);
	_angle_spin->set_custom_minimum_size(Size2(64, 0) * EDSCALE);
	_angle_spin->connect("value_changed", callable_mp(this, &Terrain3DToolSettings::_on_value_changed));
	_angle_box->add_child(_angle_spin);
	_dynamic_angle_cb = memnew(CheckBox);
	_dynamic_angle_cb->set_text("Dyn");
	_dynamic_angle_cb->set_tooltip_text("Dynamic Angle (follow brush stroke)");
	_dynamic_angle_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
	_angle_box->add_child(_dynamic_angle_cb);
	add_child(_angle_box);

	// Texture scale
	_scale_box = memnew(HBoxContainer);
	_enable_scale_cb = memnew(CheckBox);
	_enable_scale_cb->set_text("Scale");
	_enable_scale_cb->set_pressed(true);
	_enable_scale_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
	_scale_box->add_child(_enable_scale_cb);
	_scale_spin = memnew(SpinBox);
	_scale_spin->set_min(-60.0);
	_scale_spin->set_max(80.0);
	_scale_spin->set_step(20.0);
	_scale_spin->set_value(0.0);
	_scale_spin->set_suffix("%");
	_scale_spin->set_custom_minimum_size(Size2(64, 0) * EDSCALE);
	_scale_spin->connect("value_changed", callable_mp(this, &Terrain3DToolSettings::_on_value_changed));
	_scale_box->add_child(_scale_spin);
	add_child(_scale_box);

	// Instancer submenus (matching upstream tool_settings.gd)
	HBoxContainer *dummy_box = nullptr;
	{
		VBoxContainer *vb = _create_submenu("Height", _inst_height_btn, _inst_height_popup);
		make_spin(vb, "Height Offset", -10.0, 10.0, 0.05, 0.0, "m", true, true, dummy_box, _inst_height_offset_spin);
		make_spin(vb, U"Random Height \u00B1", 0.0, 10.0, 0.05, 0.0, "m", true, true, dummy_box, _inst_random_height_spin);
	}
	{
		VBoxContainer *vb = _create_submenu("Scale", _inst_scale_btn, _inst_scale_popup);
		make_spin(vb, "Fixed Scale", 1.0, 1000.0, 1.0, 100.0, "%", true, true, dummy_box, _inst_fixed_scale_spin);
		make_spin(vb, U"Random Scale \u00B1", 0.0, 99.0, 1.0, 20.0, "%", true, true, dummy_box, _inst_random_scale_spin);
	}
	{
		VBoxContainer *vb = _create_submenu("Rotation", _inst_rot_btn, _inst_rot_popup);
		make_spin(vb, "Fixed Spin (Y)", 0.0, 360.0, 1.0, 0.0, U"\u00B0", false, false, dummy_box, _inst_fixed_spin_spin);
		make_spin(vb, "Random Spin", 0.0, 360.0, 1.0, 360.0, U"\u00B0", false, false, dummy_box, _inst_random_spin_spin);
		make_spin(vb, "Fixed Tilt", -85.0, 85.0, 1.0, 0.0, U"\u00B0", true, true, dummy_box, _inst_fixed_tilt_spin);
		make_spin(vb, U"Random Tilt \u00B1", 0.0, 85.0, 1.0, 10.0, U"\u00B0", true, true, dummy_box, _inst_random_tilt_spin);
		_inst_align_normal_cb = memnew(CheckBox);
		_inst_align_normal_cb->set_text("Align to Normal");
		_inst_align_normal_cb->set_pressed(false);
		_inst_align_normal_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
		vb->add_child(_inst_align_normal_cb);
	}
	{
		VBoxContainer *vb = _create_submenu("Color", _inst_color_btn, _inst_color_popup);
		HBoxContainer *cbox = memnew(HBoxContainer);
		Label *cl = memnew(Label);
		cl->set_text("Vertex Color");
		cbox->add_child(cl);
		_inst_vertex_color_picker = memnew(ColorPickerButton);
		_inst_vertex_color_picker->set_pick_color(Color(1, 1, 1, 1));
		_inst_vertex_color_picker->set_custom_minimum_size(Size2(48, 0) * EDSCALE);
		_inst_vertex_color_picker->connect("color_changed", callable_mp(this, &Terrain3DToolSettings::_on_color_changed));
		cbox->add_child(_inst_vertex_color_picker);
		vb->add_child(cbox);
		make_spin(vb, U"Random Hue \u00B1", 0.0, 360.0, 1.0, 0.0, U"\u00B0", false, false, dummy_box, _inst_random_hue_spin);
		make_spin(vb, "Random Darken", 0.0, 100.0, 1.0, 50.0, "%", false, false, dummy_box, _inst_random_darken_spin);
	}
	{
		VBoxContainer *vb = _create_submenu("Collision", _inst_col_btn, _inst_col_popup);
		_inst_on_collision_cb = memnew(CheckBox);
		_inst_on_collision_cb->set_text("On Collision");
		_inst_on_collision_cb->set_pressed(true);
		_inst_on_collision_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
		vb->add_child(_inst_on_collision_cb);
		make_spin(vb, "Raycast Height", 0.0, 200.0, 0.25, 10.0, "m", true, false, dummy_box, _inst_raycast_height_spin);
	}

	// Advanced settings popup menu
	{
		VBoxContainer *vb = _create_submenu("Advanced", _advanced_btn, _advanced_popup);
		_auto_regions_cb = memnew(CheckBox);
		_auto_regions_cb->set_text("Add regions while sculpting");
		_auto_regions_cb->set_pressed(true);
		_auto_regions_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
		vb->add_child(_auto_regions_cb);

		vb->add_child(memnew(HSeparator));

		_show_brush_texture_cb = memnew(CheckBox);
		_show_brush_texture_cb->set_text("Show Brush Texture");
		_show_brush_texture_cb->set_pressed(true);
		_show_brush_texture_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
		vb->add_child(_show_brush_texture_cb);

		_align_to_view_cb = memnew(CheckBox);
		_align_to_view_cb->set_text("Align to View");
		_align_to_view_cb->set_pressed(true);
		_align_to_view_cb->connect("toggled", callable_mp(this, &Terrain3DToolSettings::_on_toggled));
		vb->add_child(_align_to_view_cb);

		make_spin(vb, "Brush Spin Speed", 0.0, 100.0, 1.0, 50.0, "%", false, false, dummy_box, _brush_spin_speed_spin);
		make_spin(vb, "Gamma", 0.1, 2.0, 0.01, 1.0, "", false, false, dummy_box, _gamma_spin);
	}

	update_visibility_for_tool(Terrain3DEditor::SCULPT, Terrain3DEditor::ADD);
}

void Terrain3DToolSettings::ensure_brushes_initialized() {
	if (_brushes_populated) {
		return;
	}
	_brushes_populated = true;
	_brushes.initialize();
	if (_brushes.get_count() > 0) {
		_selected_brush_index = CLAMP(_selected_brush_index, 0, _brushes.get_count() - 1);
		const Terrain3DBrushPreset &p0 = _brushes.get_preset(_selected_brush_index);
		_brush_button->set_button_icon(p0.icon_texture);
		_brush_button->set_tooltip_text("Brush: " + p0.name + " (click to change)");
	}
	for (int i = 0; i < _brushes.get_count(); i++) {
		const Terrain3DBrushPreset &p = _brushes.get_preset(i);
		Button *b = memnew(Button);
		b->set_custom_minimum_size(Size2(48, 48) * EDSCALE);
		b->set_expand_icon(true);
		b->set_icon_alignment(HORIZONTAL_ALIGNMENT_CENTER);
		b->set_button_icon(p.icon_texture);
		b->set_tooltip_text(p.name);
		b->connect("pressed", callable_mp(this, &Terrain3DToolSettings::_on_brush_selected).bind(i));
		_brush_grid->add_child(b);
	}
}

void Terrain3DToolSettings::update_visibility_for_tool(Terrain3DEditor::Tool p_tool, Terrain3DEditor::Operation p_op) {
	const bool is_region = (p_tool == Terrain3DEditor::REGION);
	const bool is_sculpt = (p_tool == Terrain3DEditor::SCULPT);
	const bool is_height = (p_tool == Terrain3DEditor::HEIGHT);
	const bool is_texture = (p_tool == Terrain3DEditor::TEXTURE);
	const bool is_color = (p_tool == Terrain3DEditor::COLOR);
	const bool is_roughness = (p_tool == Terrain3DEditor::ROUGHNESS);
	const bool is_instancer = (p_tool == Terrain3DEditor::INSTANCER);
	const bool is_autoshader = (p_tool == Terrain3DEditor::AUTOSHADER);

	_instructions_label->set_visible(is_region);
	_brush_button->set_visible(!is_region && !is_instancer);
	_size_box->set_visible(!is_region);
	_strength_box->set_visible(!is_region && p_tool != Terrain3DEditor::HOLES && p_tool != Terrain3DEditor::NAVIGATION && !is_autoshader);
	_height_box->set_visible(is_height && p_op != Terrain3DEditor::GRADIENT);
	_color_box->set_visible(is_color);
	_roughness_box->set_visible(is_roughness);

	_enable_texture_cb->set_visible(is_texture);
	_texture_picker_btn->set_visible(is_texture);
	_texture_filter_cb->set_visible(is_texture || is_color || is_roughness || is_autoshader || is_instancer);
	_margin_box->set_visible(is_texture || is_color || is_roughness);
	_slope_box->set_visible(is_texture || is_color || is_roughness || is_instancer || is_autoshader);
	_angle_box->set_visible(is_texture);
	_scale_box->set_visible(is_texture);

	_inst_height_btn->set_visible(is_instancer);
	_inst_scale_btn->set_visible(is_instancer);
	_inst_rot_btn->set_visible(is_instancer);
	_inst_color_btn->set_visible(is_instancer);
	_inst_col_btn->set_visible(is_instancer);

	_advanced_btn->set_visible(!is_region);
}

void Terrain3DToolSettings::set_size(real_t p_size) {
	_size_spin->set_value(CLAMP(p_size, 0.1, 4096.0));
}

real_t Terrain3DToolSettings::get_size() const {
	return real_t(_size_spin->get_value());
}

void Terrain3DToolSettings::set_strength(real_t p_strength) {
	_strength_spin->set_value(CLAMP(p_strength, 1.0, 1000.0));
}

real_t Terrain3DToolSettings::get_strength() const {
	return real_t(_strength_spin->get_value());
}

void Terrain3DToolSettings::set_height(real_t p_height) {
	_height_spin->set_value(p_height);
}

real_t Terrain3DToolSettings::get_height() const {
	return real_t(_height_spin->get_value());
}

void Terrain3DToolSettings::set_color(const Color &p_color) {
	_color_picker->set_pick_color(p_color);
}

Color Terrain3DToolSettings::get_color() const {
	return _color_picker->get_pick_color();
}

void Terrain3DToolSettings::set_roughness(real_t p_roughness) {
	_roughness_spin->set_value(CLAMP(p_roughness, -100.0, 100.0));
}

real_t Terrain3DToolSettings::get_roughness() const {
	return real_t(_roughness_spin->get_value());
}

bool Terrain3DToolSettings::is_show_brush_texture() const {
	return _show_brush_texture_cb && _show_brush_texture_cb->is_pressed();
}

bool Terrain3DToolSettings::is_align_to_view() const {
	return _align_to_view_cb && _align_to_view_cb->is_pressed();
}

void Terrain3DToolSettings::inverse_slope_range() {
	double mn = _slope_min_spin->get_value();
	double mx = _slope_max_spin->get_value();
	if (mn > 0.0) {
		_slope_min_spin->set_value(0.0);
		_slope_max_spin->set_value(mn);
	} else if (mx < 90.0) {
		_slope_min_spin->set_value(mx);
		_slope_max_spin->set_value(90.0);
	}
}

void Terrain3DToolSettings::set_selected_texture_ids(const TypedArray<int> &p_ids) {
	_selected_texture_ids = p_ids;
	if (_selected_texture_ids.is_empty()) {
		_selected_texture_ids.push_back(0);
	}
	_emit_changed();
}

void Terrain3DToolSettings::set_selected_mesh_ids(const TypedArray<int> &p_ids) {
	_selected_mesh_ids = p_ids;
	if (_selected_mesh_ids.is_empty()) {
		_selected_mesh_ids.push_back(0);
	}
	_emit_changed();
}

void Terrain3DToolSettings::set_gradient_points(const PackedVector3Array &p_points) {
	_gradient_points = p_points;
	_emit_changed();
}

void Terrain3DToolSettings::set_modifiers(bool p_shift, bool p_ctrl, bool p_alt) {
	if (_modifier_shift == p_shift && _modifier_ctrl == p_ctrl && _modifier_alt == p_alt) {
		return;
	}
	_modifier_shift = p_shift;
	_modifier_ctrl = p_ctrl;
	_modifier_alt = p_alt;
	_emit_changed();
}

Ref<ImageTexture> Terrain3DToolSettings::get_current_brush_texture() const {
	if (!_brushes.is_initialized()) {
		const_cast<Terrain3DToolSettings *>(this)->ensure_brushes_initialized();
	}
	return _brushes.get_preset_texture(_selected_brush_index);
}

Dictionary Terrain3DToolSettings::build_brush_data() const {
	if (!_brushes.is_initialized()) {
		const_cast<Terrain3DToolSettings *>(this)->ensure_brushes_initialized();
	}
	const Terrain3DBrushPreset &preset = _brushes.get_preset(_selected_brush_index);
	Ref<ImageTexture> brush_tex = _brushes.get_preset_texture(_selected_brush_index);
	Array brush_pair;
	brush_pair.push_back(preset.image);
	brush_pair.push_back(brush_tex);

	Dictionary d;
	// Required by Terrain3DEditor::set_brush_data(): "brush" = [Image, Texture2D]
	d["brush"] = brush_pair;
	d["size"] = real_t(_size_spin->get_value());
	// set_brush_data() scales strength and roughness by 0.01 internally, so pass raw percentages
	d["strength"] = real_t(_strength_spin->get_value());
	d["height"] = real_t(_height_spin->get_value());
	d["color"] = _color_picker->get_pick_color();
	d["roughness"] = real_t(_roughness_spin->get_value());
	d["enable_texture"] = _enable_texture_cb->is_pressed();
	d["texture_filter"] = _texture_filter_cb->is_pressed();
	d["margin"] = int(_margin_spin->get_value());
	d["enable_angle"] = _enable_angle_cb->is_pressed();
	d["angle"] = real_t(_angle_spin->get_value());
	d["dynamic_angle"] = _dynamic_angle_cb->is_pressed();
	d["enable_scale"] = _enable_scale_cb->is_pressed();
	d["scale"] = real_t(_scale_spin->get_value());
	d["slope"] = Vector2(real_t(_slope_min_spin->get_value()), real_t(_slope_max_spin->get_value()));
	d["auto_regions"] = _auto_regions_cb->is_pressed();
	d["align_to_view"] = _align_to_view_cb->is_pressed();
	d["show_brush_texture"] = _show_brush_texture_cb->is_pressed();
	d["brush_spin_speed"] = real_t(_brush_spin_speed_spin->get_value()) * 0.01f;
	d["gamma"] = real_t(_gamma_spin->get_value());

	// Instancer parameters
	d["height_offset"] = real_t(_inst_height_offset_spin->get_value());
	d["random_height"] = real_t(_inst_random_height_spin->get_value());
	d["fixed_scale"] = real_t(_inst_fixed_scale_spin->get_value());
	d["random_scale"] = real_t(_inst_random_scale_spin->get_value());
	d["fixed_spin"] = real_t(_inst_fixed_spin_spin->get_value());
	d["random_spin"] = real_t(_inst_random_spin_spin->get_value());
	d["fixed_tilt"] = real_t(_inst_fixed_tilt_spin->get_value());
	d["random_tilt"] = real_t(_inst_random_tilt_spin->get_value());
	d["align_to_normal"] = _inst_align_normal_cb->is_pressed();
	d["vertex_color"] = _inst_vertex_color_picker->get_pick_color();
	d["random_hue"] = real_t(_inst_random_hue_spin->get_value());
	d["random_darken"] = real_t(_inst_random_darken_spin->get_value());
	d["on_collision"] = _inst_on_collision_cb->is_pressed();
	d["raycast_height"] = real_t(_inst_raycast_height_spin->get_value());

	d["texture_asset_ids"] = _selected_texture_ids;
	d["mesh_asset_ids"] = _selected_mesh_ids;
	d["gradient_points"] = _gradient_points;
	d["modifier_shift"] = _modifier_shift;
	d["modifier_ctrl"] = _modifier_ctrl;
	d["modifier_alt"] = _modifier_alt;
	return d;
}
