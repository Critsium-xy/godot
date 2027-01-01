#include "terrain_3d_editor_icons.h"

HashMap<String, Ref<ImageTexture>> &Terrain3DEditorIcons::_get_cache() {
	static HashMap<String, Ref<ImageTexture>> cache;
	return cache;
}

void Terrain3DEditorIcons::clear_cache() {
	_get_cache().clear();
}
