#pragma once

#include "editor/plugins/editor_plugin.h"
#include "scene/gui/box_container.h"
#include "scene/gui/label.h"

#include "terrain_3d.h"
#include "terrain_3d_asset_dock.h"
#include "terrain_3d_editor.h"
#include "terrain_3d_tool_settings.h"
#include "terrain_3d_toolbar.h"
#include "terrain_3d_tools_dialogs.h"

class Terrain3DEditorPlugin : public EditorPlugin {
	GDCLASS(Terrain3DEditorPlugin, EditorPlugin);

private:
	Terrain3DEditor *_editor = nullptr;
	ObjectID _terrain_id;

	Terrain3D *_get_terrain() const;
	static bool _is_related_object(Object *p_object);

	Terrain3DToolsMenu *_tools_menu = nullptr;
	HBoxContainer *_bottom_bar = nullptr;
	Terrain3DToolSettings *_tool_settings = nullptr;
	Label *_live_info_label = nullptr;
	Terrain3DToolbar *_toolbar = nullptr;
	Terrain3DAssetDock *_asset_dock = nullptr;

	bool _dock_added = false;
	bool _visible = false;

	Terrain3DEditor::Tool _base_tool = Terrain3DEditor::SCULPT;
	Terrain3DEditor::Operation _base_op = Terrain3DEditor::ADD;

	Vector3 _mouse_global_pos = Vector3(0, 0, 0);
	real_t _camera_yaw = 0.0f;
	real_t _decal_rotation = 0.0f;
	bool _has_decal_rotation_override = false;
	bool _has_mouse_hit = false;
	PackedVector3Array _gradient_points;

	void _on_tool_changed(int p_tool, int p_op);
	void _on_settings_changed();
	void _on_assets_selected(bool p_is_mesh, const TypedArray<int> &p_ids);
	void _on_asset_dock_tab_changed(int p_tab_mode);
	void _apply_effective_operation(bool p_shift, bool p_ctrl, bool p_alt);
	void _push_brush_data();
	void _update_decal_preview(bool p_show);
	bool _handle_hotkey(const Ref<InputEventKey> &p_key);
	void _handle_eyedropper(const Vector3 &p_hit_pos);
	void _handle_eyedropper_for_tool(Terrain3DEditor::Tool p_tool, const Vector3 &p_hit_pos);
	void _invoke_callable(uint64_t p_terrain_id, const Callable &p_callable);

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	Terrain3DEditorPlugin();
	~Terrain3DEditorPlugin();

	virtual String get_plugin_name() const override { return "Terrain3D"; }
	virtual bool has_main_screen() const override { return false; }
	virtual bool handles(Object *p_object) const override;
	virtual void edit(Object *p_object) override;
	virtual void make_visible(bool p_visible) override;
	virtual EditorPlugin::AfterGUIInput forward_3d_gui_input(Camera3D *p_camera, const Ref<InputEvent> &p_event) override;

	// Undo/Redo bridge methods called by Terrain3DEditor::_store_undo()
	void create_undo_action(const String &p_name);
	void add_undo_method(const Callable &p_callable);
	void add_do_method(const Callable &p_callable);
	void commit_action(bool p_execute = false);
	void set_decal_rotation(real_t p_rotation);
};
