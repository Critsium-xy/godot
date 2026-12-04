/**************************************************************************/
/*  local_volume_3d.h                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "scene/3d/node_3d.h"
#include "scene/resources/material.h"
#include "servers/rendering/rendering_server_types.h"

class LocalVolume3D : public Node3D {
	GDCLASS(LocalVolume3D, Node3D);

public:
	enum Shape {
		SHAPE_BOX = 0,
		SHAPE_ELLIPSOID = 1,
		SHAPE_CYLINDER = 2,
	};

	enum BlendMode {
		BLEND_ADD = 0,
		BLEND_SUBTRACT = 1,
	};

	enum Preset {
		PRESET_CUSTOM = 0,
		PRESET_CLOUD = 1,
		PRESET_SMOKE = 2,
		PRESET_FIRE_SMOKE = 3,
		PRESET_TOXIC_MIST = 4,
		PRESET_STEAM = 5,
	};

private:
	RID volume_rid;
	RenderingServerTypes::LocalVolumeParams params;
	RenderingServerTypes::LocalVolumeParams saved_custom_params;
	bool has_saved_custom = false;
	Ref<Material> material;

	void _sync_params();
	void _sync_transform();
	void _sync_visibility();
	void _sync_scenario(bool p_entered);
	void _on_material_changed();

protected:
	void _notification(int p_what);
	void _validate_property(PropertyInfo &p_property) const;
	static void _bind_methods();

public:
	void set_preset(Preset p_preset);
	Preset get_preset() const;

	void set_material(const Ref<Material> &p_material);
	Ref<Material> get_material() const;

	void set_bake_resolution(int p_resolution);
	int get_bake_resolution() const;

	void set_shape(Shape p_shape);
	Shape get_shape() const;

	void set_blend_mode(BlendMode p_mode);
	BlendMode get_blend_mode() const;

	void set_size(const Vector3 &p_size);
	Vector3 get_size() const;

	void set_edge_fade(float p_fade);
	float get_edge_fade() const;

	void set_density(float p_density);
	float get_density() const;

	void set_coverage(float p_coverage);
	float get_coverage() const;

	void set_noise_scale(float p_scale);
	float get_noise_scale() const;

	void set_detail_erosion(float p_erosion);
	float get_detail_erosion() const;

	void set_albedo_color(const Color &p_color);
	Color get_albedo_color() const;

	void set_absorption(float p_absorption);
	float get_absorption() const;

	void set_anisotropy(float p_anisotropy);
	float get_anisotropy() const;

	void set_emission_color(const Color &p_color);
	Color get_emission_color() const;

	void set_emission_energy(float p_energy);
	float get_emission_energy() const;

	void set_emission_threshold(float p_threshold);
	float get_emission_threshold() const;

	void set_wind_direction(const Vector2 &p_dir);
	Vector2 get_wind_direction() const;

	void set_wind_speed(float p_speed);
	float get_wind_speed() const;

	void set_cast_shadow(bool p_enable);
	bool get_cast_shadow() const;

	void set_receive_shadow(bool p_enable);
	bool get_receive_shadow() const;

	void set_receive_gi(bool p_enable);
	bool get_receive_gi() const;

	void set_shadow_strength(float p_strength);
	float get_shadow_strength() const;

	void set_shadow_softness(float p_softness);
	float get_shadow_softness() const;

	PackedStringArray get_configuration_warnings() const override;

	LocalVolume3D();
	~LocalVolume3D();
};

VARIANT_ENUM_CAST(LocalVolume3D::Shape);
VARIANT_ENUM_CAST(LocalVolume3D::BlendMode);
VARIANT_ENUM_CAST(LocalVolume3D::Preset);
