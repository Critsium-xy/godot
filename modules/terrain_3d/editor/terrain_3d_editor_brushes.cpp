#include "terrain_3d_editor_brushes.h"

#include "core/io/compression.h"
#include "core/math/math_funcs.h"

#include "terrain_3d_editor_brushes_data.h"

#include <cmath>

Ref<Image> Terrain3DEditorBrushes::_create_fallback_circle(int p_size) {
	Ref<Image> img = Image::create_empty(p_size, p_size, false, Image::FORMAT_RF);
	const float half = float(p_size) * 0.5f;
	for (int y = 0; y < p_size; y++) {
		const float ny = (float(y) + 0.5f - half) / half;
		for (int x = 0; x < p_size; x++) {
			const float nx = (float(x) + 0.5f - half) / half;
			const float r = std::sqrt(nx * nx + ny * ny);
			float t = CLAMP(1.0f - r, 0.0f, 1.0f);
			float val = t * t * (3.0f - 2.0f * t);
			img->set_pixel(x, y, Color(val, val, val, 1.0f));
		}
	}
	return img;
}

void Terrain3DEditorBrushes::initialize() {
	if (!_presets.is_empty()) {
		return;
	}

	_presets.resize(TERRAIN3D_EMBEDDED_BRUSH_COUNT);
	Vector<uint8_t> raw_buf;

	for (int i = 0; i < TERRAIN3D_EMBEDDED_BRUSH_COUNT; i++) {
		const Terrain3DEmbeddedBrushEntry &entry = TERRAIN3D_EMBEDDED_BRUSHES[i];
		Terrain3DBrushPreset &preset = _presets.write[i];
		preset.name = String::utf8(entry.name);

		raw_buf.resize(entry.uncompressed_size);
		int64_t dec_len = Compression::decompress(
				raw_buf.ptrw(),
				entry.uncompressed_size,
				TERRAIN3D_EMBEDDED_BRUSH_BLOB + entry.offset,
				entry.compressed_size,
				Compression::MODE_DEFLATE);

		Ref<Image> img;
		img.instantiate();
		Error err = ERR_CANT_OPEN;
		if (dec_len == int64_t(entry.uncompressed_size)) {
			err = img->load_exr_from_buffer(raw_buf);
		}
		if (err != OK || img->is_empty()) {
			img = _create_fallback_circle(128);
		}
		if (img->get_format() != Image::FORMAT_RF) {
			img->convert(Image::FORMAT_RF);
		}

		preset.image = img;

		// Build compact 48x48 icon thumbnail up front; full-resolution decal texture is created lazily on first use.
		Ref<Image> thumb_src = img->duplicate();
		thumb_src->resize(48, 48, Image::INTERPOLATE_BILINEAR);
		Ref<Image> icon_img = Image::create_empty(48, 48, false, Image::FORMAT_RGBA8);
		for (int y = 0; y < 48; y++) {
			for (int x = 0; x < 48; x++) {
				float v = CLAMP(thumb_src->get_pixel(x, y).r, 0.0f, 1.0f);
				icon_img->set_pixel(x, y, Color(v, v, v, v));
			}
		}
		preset.icon_texture = ImageTexture::create_from_image(icon_img);
	}
}

void Terrain3DEditorBrushes::_ensure_decal_texture(int p_index) const {
	Terrain3DBrushPreset &preset = _presets.write[p_index];
	if (preset.texture.is_valid() || preset.image.is_null()) {
		return;
	}
	const int w = preset.image->get_width();
	const int h = preset.image->get_height();
	Ref<Image> decal_img = Image::create_empty(w, h, false, Image::FORMAT_RGBA8);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			float v = CLAMP(preset.image->get_pixel(x, y).r, 0.0f, 1.0f);
			decal_img->set_pixel(x, y, Color(v, v, v, v));
		}
	}
	preset.texture = ImageTexture::create_from_image(decal_img);
}

const Terrain3DBrushPreset &Terrain3DEditorBrushes::get_preset(int p_index) const {
	int idx = CLAMP(p_index, 0, _presets.size() - 1);
	return _presets[idx];
}

Ref<ImageTexture> Terrain3DEditorBrushes::get_preset_texture(int p_index) const {
	if (_presets.is_empty()) {
		return Ref<ImageTexture>();
	}
	int idx = CLAMP(p_index, 0, _presets.size() - 1);
	_ensure_decal_texture(idx);
	return _presets[idx].texture;
}
