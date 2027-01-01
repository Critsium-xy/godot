#include "terrain_3d_toolbar.h"

#include "core/object/callable_mp.h"
#include "editor/themes/editor_scale.h"
#include "scene/gui/separator.h"

#include "terrain_3d_editor_icons.h"

void Terrain3DToolbar::_bind_methods() {
	ADD_SIGNAL(MethodInfo("tool_changed", PropertyInfo(Variant::INT, "tool"), PropertyInfo(Variant::INT, "operation")));
}

void Terrain3DToolbar::_add_tool_button(const String &p_id, const String &p_tooltip, const String &p_icon, Terrain3DEditor::Tool p_tool, Terrain3DEditor::Operation p_op) {
	Button *btn = memnew(Button);
	btn->set_name(p_id);
	btn->set_toggle_mode(true);
	btn->set_button_group(_button_group);
	btn->set_flat(true);
	btn->set_tooltip_text(p_tooltip);
	btn->set_custom_minimum_size(Size2(32, 32) * EDSCALE);
	btn->set_icon_alignment(HORIZONTAL_ALIGNMENT_CENTER);
	btn->set_expand_icon(true);

	Ref<ImageTexture> icon = Terrain3DEditorIcons::get_icon(p_icon);
	if (icon.is_valid()) {
		btn->set_button_icon(icon);
	} else {
		btn->set_text(p_id.left(2));
	}

	btn->connect("pressed", callable_mp(this, &Terrain3DToolbar::_on_button_pressed).bind(p_id));
	add_child(btn);

	_buttons[p_id] = btn;
	_defs[p_id] = { p_id, p_tooltip, p_icon, p_tool, p_op };
}

void Terrain3DToolbar::_add_separator() {
	HSeparator *sep = memnew(HSeparator);
	add_child(sep);
}

void Terrain3DToolbar::_on_button_pressed(const String &p_id) {
	if (!_defs.has(p_id)) {
		return;
	}
	const ToolDef &def = _defs[p_id];
	emit_signal("tool_changed", int(def.tool), int(def.op));
}

Terrain3DToolbar::Terrain3DToolbar() {
	set_name("Terrain3DToolbar");
	_button_group.instantiate();

	// Region tools
	_add_tool_button("AddRegion", "Add Region (E)\nCtrl: Remove Region", "region_add", Terrain3DEditor::REGION, Terrain3DEditor::ADD);
	_add_tool_button("RemoveRegion", "Remove Region\nCtrl: Add Region", "region_remove", Terrain3DEditor::REGION, Terrain3DEditor::SUBTRACT);
	_add_separator();

	// Sculpting tools
	_add_tool_button("Raise", "Raise / Sculpt (R)\nCtrl: Lower | Shift: Smooth", "height_add", Terrain3DEditor::SCULPT, Terrain3DEditor::ADD);
	_add_tool_button("Lower", "Lower / Sculpt\nCtrl: Raise | Shift: Smooth", "height_sub", Terrain3DEditor::SCULPT, Terrain3DEditor::SUBTRACT);
	_add_tool_button("Smooth", "Smooth Height", "height_smooth", Terrain3DEditor::SCULPT, Terrain3DEditor::AVERAGE);
	_add_tool_button("Height", "Set Height (H)\nCtrl+Click: Pick Height & Brush | Alt+Click: Pick Height", "height_flat", Terrain3DEditor::HEIGHT, Terrain3DEditor::ADD);
	_add_tool_button("Slope", "Slope / Gradient (S)\nClick two points to create slope", "height_slope", Terrain3DEditor::HEIGHT, Terrain3DEditor::GRADIENT);
	_add_separator();

	// Texture & Surface tools
	_add_tool_button("PaintTexture", "Paint Base Texture (B)\nAlt: Pick Texture", "texture_paint", Terrain3DEditor::TEXTURE, Terrain3DEditor::REPLACE);
	_add_tool_button("SprayTexture", "Spray Overlay Texture (V)\nCtrl: Erase Overlay", "texture_spray", Terrain3DEditor::TEXTURE, Terrain3DEditor::ADD);
	_add_tool_button("PaintAutoshader", "Paint Auto Shader (A)\nCtrl: Disable Auto Shader", "autoshader", Terrain3DEditor::AUTOSHADER, Terrain3DEditor::ADD);
	_add_tool_button("PaintColor", "Paint Color (C)\nCtrl: Erase | Alt: Pick Color", "color_paint", Terrain3DEditor::COLOR, Terrain3DEditor::ADD);
	_add_tool_button("PaintWetness", "Paint Roughness / Wetness (W)\nCtrl: Dry | Alt: Pick", "wetness", Terrain3DEditor::ROUGHNESS, Terrain3DEditor::ADD);
	_add_separator();

	// Utility & Instancer tools
	_add_tool_button("AddHoles", "Cut Holes (X)\nCtrl: Fill Holes", "holes", Terrain3DEditor::HOLES, Terrain3DEditor::ADD);
	_add_tool_button("PaintNavigableArea", "Paint Navigation Area (N)\nCtrl: Remove", "navigation", Terrain3DEditor::NAVIGATION, Terrain3DEditor::ADD);
	_add_tool_button("InstanceMeshes", "Instance Meshes (I)\nCtrl: Remove Instances", "multimesh", Terrain3DEditor::INSTANCER, Terrain3DEditor::ADD);
}

void Terrain3DToolbar::select_tool(const String &p_id) {
	if (_buttons.has(p_id)) {
		_buttons[p_id]->set_pressed(true);
		_on_button_pressed(p_id);
	}
}

Button *Terrain3DToolbar::get_tool_button(const String &p_id) const {
	if (_buttons.has(p_id)) {
		return _buttons[p_id];
	}
	return nullptr;
}
