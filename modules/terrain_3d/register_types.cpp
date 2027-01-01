#include "register_types.h"

#include "core/object/class_db.h"

#include "terrain_3d.h"
#include "terrain_3d_asset_resource.h"
#include "terrain_3d_assets.h"
#include "terrain_3d_collision.h"
#include "terrain_3d_data.h"
#include "terrain_3d_editor.h"
#include "terrain_3d_instancer.h"
#include "terrain_3d_material.h"
#include "terrain_3d_mesh_asset.h"
#include "terrain_3d_region.h"
#include "terrain_3d_texture_asset.h"
#include "terrain_3d_util.h"

#ifdef TOOLS_ENABLED
#include "editor/plugins/editor_plugin.h"
#include "editor/terrain_3d_editor_icons.h"
#include "editor/terrain_3d_editor_plugin.h"
#endif

void initialize_terrain_3d_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		GDREGISTER_CLASS(Terrain3D);
		GDREGISTER_ABSTRACT_CLASS(Terrain3DAssetResource);
		GDREGISTER_CLASS(Terrain3DAssets);
		GDREGISTER_CLASS(Terrain3DData);
		GDREGISTER_CLASS(Terrain3DEditor);
		GDREGISTER_CLASS(Terrain3DCollision);
		GDREGISTER_CLASS(Terrain3DInstancer);
		GDREGISTER_CLASS(Terrain3DMaterial);
		GDREGISTER_CLASS(Terrain3DMeshAsset);
		GDREGISTER_CLASS(Terrain3DRegion);
		GDREGISTER_CLASS(Terrain3DTextureAsset);
		GDREGISTER_CLASS(Terrain3DUtil);
	}
#ifdef TOOLS_ENABLED
	if (p_level == MODULE_INITIALIZATION_LEVEL_EDITOR) {
		EditorPlugins::add_by_type<Terrain3DEditorPlugin>();
	}
#endif
}

void uninitialize_terrain_3d_module(ModuleInitializationLevel p_level) {
#ifdef TOOLS_ENABLED
	if (p_level == MODULE_INITIALIZATION_LEVEL_EDITOR) {
		Terrain3DEditorIcons::clear_cache();
	}
#endif
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
}
