#pragma once

#include "core/io/image.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "scene/resources/image_texture.h"

struct Terrain3DBrushPreset {
	String name;
	Ref<Image> image;
	Ref<ImageTexture> texture;
	Ref<ImageTexture> icon_texture;
};

class Terrain3DEditorBrushes {
private:
	mutable Vector<Terrain3DBrushPreset> _presets;

	static Ref<Image> _create_fallback_circle(int p_size = 128);
	void _ensure_decal_texture(int p_index) const;

public:
	void initialize();
	bool is_initialized() const { return !_presets.is_empty(); }
	int get_count() const { return _presets.size(); }
	const Terrain3DBrushPreset &get_preset(int p_index) const;
	Ref<ImageTexture> get_preset_texture(int p_index) const;
};
