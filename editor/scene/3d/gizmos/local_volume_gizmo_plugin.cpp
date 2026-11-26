/**************************************************************************/
/*  local_volume_gizmo_plugin.cpp                                         */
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

#include "local_volume_gizmo_plugin.h"

#include "editor/editor_node.h"
#include "editor/editor_string_names.h"
#include "editor/scene/3d/gizmos/gizmo_3d_helper.h"
#include "editor/settings/editor_settings.h"
#include "scene/3d/local_volume_3d.h"

LocalVolumeGizmoPlugin::LocalVolumeGizmoPlugin() {
	helper.instantiate();
	Color gizmo_color = Color(0.75f, 0.90f, 1.0f, 0.85f);
	create_material("shape_material", gizmo_color);
	create_icon_material("cloud_volume_icon", EditorNode::get_singleton()->get_editor_theme()->get_icon(SNAME("GizmoFogVolume"), EditorStringName(EditorIcons)));
	create_handle_material("handles");
}

bool LocalVolumeGizmoPlugin::has_gizmo(Node3D *p_spatial) {
	return (Object::cast_to<LocalVolume3D>(p_spatial) != nullptr);
}

String LocalVolumeGizmoPlugin::get_gizmo_name() const {
	return "LocalVolume3D";
}

int LocalVolumeGizmoPlugin::get_priority() const {
	return -1;
}

String LocalVolumeGizmoPlugin::get_handle_name(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return helper->box_get_handle_name(p_id);
}

Variant LocalVolumeGizmoPlugin::get_handle_value(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) const {
	return Vector3(p_gizmo->get_node_3d()->call("get_size"));
}

void LocalVolumeGizmoPlugin::begin_handle_action(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) {
	helper->initialize_handle_action(get_handle_value(p_gizmo, p_id, p_secondary), p_gizmo->get_node_3d()->get_global_transform());
}

void LocalVolumeGizmoPlugin::set_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, Camera3D *p_camera, const Point2 &p_point) {
	LocalVolume3D *cv = Object::cast_to<LocalVolume3D>(p_gizmo->get_node_3d());
	Vector3 size = cv->get_size();

	Vector3 sg[2];
	helper->get_segment(p_camera, p_point, sg);

	Vector3 position;
	helper->box_set_handle(sg, p_id, size, position);
	cv->set_size(size);
	cv->set_global_position(position);
}

void LocalVolumeGizmoPlugin::commit_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, const Variant &p_restore, bool p_cancel) {
	helper->box_commit_handle(TTR("Change LocalVolume3D Size"), p_cancel, p_gizmo->get_node_3d());
}

void LocalVolumeGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	LocalVolume3D *cv = Object::cast_to<LocalVolume3D>(p_gizmo->get_node_3d());
	p_gizmo->clear();

	const Ref<Material> material = get_material("shape_material", p_gizmo);
	Ref<Material> handles_material = get_material("handles");
	const Vector3 size = cv->get_size();
	const Vector3 half = size * 0.5f;

	Vector<Vector3> lines;
	const LocalVolume3D::Shape shape = cv->get_shape();

	if (shape == LocalVolume3D::SHAPE_BOX) {
		AABB aabb(-half, size);
		for (int i = 0; i < 12; i++) {
			Vector3 a, b;
			aabb.get_edge(i, a, b);
			lines.push_back(a);
			lines.push_back(b);
		}
	} else if (shape == LocalVolume3D::SHAPE_ELLIPSOID) {
		constexpr int SEGS = 32;
		for (int i = 0; i < SEGS; i++) {
			float a0 = (float(i) / SEGS) * Math::TAU;
			float a1 = (float(i + 1) / SEGS) * Math::TAU;
			float c0 = Math::cos(a0), s0 = Math::sin(a0);
			float c1 = Math::cos(a1), s1 = Math::sin(a1);
			// XZ ring
			lines.push_back(Vector3(c0 * half.x, 0.0f, s0 * half.z));
			lines.push_back(Vector3(c1 * half.x, 0.0f, s1 * half.z));
			// XY ring
			lines.push_back(Vector3(c0 * half.x, s0 * half.y, 0.0f));
			lines.push_back(Vector3(c1 * half.x, s1 * half.y, 0.0f));
			// YZ ring
			lines.push_back(Vector3(0.0f, s0 * half.y, c0 * half.z));
			lines.push_back(Vector3(0.0f, s1 * half.y, c1 * half.z));
		}
	} else { // SHAPE_CYLINDER
		constexpr int SEGS = 32;
		for (int i = 0; i < SEGS; i++) {
			float a0 = (float(i) / SEGS) * Math::TAU;
			float a1 = (float(i + 1) / SEGS) * Math::TAU;
			float c0 = Math::cos(a0), s0 = Math::sin(a0);
			float c1 = Math::cos(a1), s1 = Math::sin(a1);
			// Top ring
			lines.push_back(Vector3(c0 * half.x, half.y, s0 * half.z));
			lines.push_back(Vector3(c1 * half.x, half.y, s1 * half.z));
			// Bottom ring
			lines.push_back(Vector3(c0 * half.x, -half.y, s0 * half.z));
			lines.push_back(Vector3(c1 * half.x, -half.y, s1 * half.z));
		}
		// 4 vertical struts
		lines.push_back(Vector3(half.x, -half.y, 0.0f));
		lines.push_back(Vector3(half.x, half.y, 0.0f));
		lines.push_back(Vector3(-half.x, -half.y, 0.0f));
		lines.push_back(Vector3(-half.x, half.y, 0.0f));
		lines.push_back(Vector3(0.0f, -half.y, half.z));
		lines.push_back(Vector3(0.0f, half.y, half.z));
		lines.push_back(Vector3(0.0f, -half.y, -half.z));
		lines.push_back(Vector3(0.0f, half.y, -half.z));
	}

	Vector<Vector3> handles = helper->box_get_handles(size);
	p_gizmo->add_lines(lines, material);
	p_gizmo->add_collision_segments(lines);
	const Ref<Material> icon = get_material("cloud_volume_icon", p_gizmo);
	p_gizmo->add_unscaled_billboard(icon, 0.05);
	p_gizmo->add_handles(handles, handles_material);
}
