#pragma once

#include "editor/docks/editor_dock.h"
#include "scene/gui/button.h"
#include "scene/gui/item_list.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/slider.h"

#include "terrain_3d.h"

class Terrain3DAssetDock : public EditorDock {
	GDCLASS(Terrain3DAssetDock, EditorDock);

public:
	enum TabMode {
		TAB_TEXTURES = 0,
		TAB_MESHES = 1,
	};

private:
	struct MeshPreviewCacheEntry {
		ObjectID mesh_id;
		ObjectID mat_override_id;
		Ref<Texture2D> preview;
	};

	ObjectID _terrain_id;
	ObjectID _connected_assets_id;
	TabMode _tab_mode = TAB_TEXTURES;
	bool _suppress_refresh = false;
	int _tile_size = 72;
	HashSet<int> _saved_texture_selection;
	HashSet<int> _saved_mesh_selection;
	HashMap<int, MeshPreviewCacheEntry> _mesh_preview_cache;

	Button *_textures_tab_btn = nullptr;
	Button *_meshes_tab_btn = nullptr;
	LineEdit *_search_box = nullptr;
	HSlider *_size_slider = nullptr;
	Button *_add_btn = nullptr;
	Button *_remove_btn = nullptr;
	Button *_inspect_btn = nullptr;
	ItemList *_item_list = nullptr;

	Terrain3D *_get_terrain() const;
	void _disconnect_assets_signals();
	void _connect_assets_signals(Terrain3D *p_terrain);
	void _on_terrain_assets_changed();
	void _on_meshes_changed();

	void _on_tab_selected(int p_tab);
	void _on_search_changed(const String &p_text);
	void _on_tile_size_changed(double p_value);
	void _on_item_selected(int p_index, bool p_selected);
	void _on_item_activated(int p_index);
	void _on_add_pressed();
	void _on_remove_pressed();
	void _on_inspect_pressed();
	void _on_preview_loaded(const String &p_path, const Ref<Texture2D> &p_preview, const Ref<Texture2D> &p_small_preview, int p_item_idx, int p_asset_id, uint64_t p_mesh_id, uint64_t p_mat_override_id);

	void _update_tile_metrics();
	void _update_tab_labels(int p_selected_count);
	void _emit_selection();

protected:
	static void _bind_methods();

public:
	Terrain3DAssetDock();

	virtual bool can_drop_data(const Point2 &p_point, const Variant &p_data) const override;
	virtual void drop_data(const Point2 &p_point, const Variant &p_data) override;

	void set_terrain(Terrain3D *p_terrain);
	void set_tab_mode(TabMode p_mode, bool p_emit_tab_signal = false);
	TabMode get_tab_mode() const { return _tab_mode; }
	void select_asset_id(TabMode p_mode, int p_asset_id);
	void refresh();
};
