#pragma once

#include "core/templates/hash_map.h"
#include "scene/gui/box_container.h"
#include "scene/gui/button.h"

#include "terrain_3d.h"
#include "terrain_3d_editor.h"

class Terrain3DToolbar : public VBoxContainer {
	GDCLASS(Terrain3DToolbar, VBoxContainer);

private:
	struct ToolDef {
		String id;
		String tooltip;
		String icon_name;
		Terrain3DEditor::Tool tool;
		Terrain3DEditor::Operation op;
	};

	Ref<ButtonGroup> _button_group;
	HashMap<String, Button *> _buttons;
	HashMap<String, ToolDef> _defs;

	void _add_tool_button(const String &p_id, const String &p_tooltip, const String &p_icon, Terrain3DEditor::Tool p_tool, Terrain3DEditor::Operation p_op);
	void _add_separator();
	void _on_button_pressed(const String &p_id);

protected:
	static void _bind_methods();

public:
	Terrain3DToolbar();

	void select_tool(const String &p_id);
	Button *get_tool_button(const String &p_id) const;
};
