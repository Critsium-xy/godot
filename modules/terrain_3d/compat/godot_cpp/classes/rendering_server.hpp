#pragma once

#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_enums.h"

// Godot's rendering_server.h defines `#define RS RenderingServer`, while Terrain3D defines
// `#define RS RenderingServer::get_singleton()` in constants.h. Restore Terrain3D's definition.
#ifdef RS
#undef RS
#endif
#define RS RenderingServer::get_singleton()
