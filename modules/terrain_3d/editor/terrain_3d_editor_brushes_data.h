#pragma once

#include <cstdint>

struct Terrain3DEmbeddedBrushEntry {
	const char *name;
	uint32_t offset;
	uint32_t compressed_size;
	uint32_t uncompressed_size;
};

static constexpr int TERRAIN3D_EMBEDDED_BRUSH_COUNT = 35;
extern const Terrain3DEmbeddedBrushEntry TERRAIN3D_EMBEDDED_BRUSHES[];
extern const uint8_t TERRAIN3D_EMBEDDED_BRUSH_BLOB[];
