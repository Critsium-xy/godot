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
#include "scene/3d/local_volume_3d.h"

LocalVolumeGizmoPlugin::LocalVolumeGizmoPlugin() {
	helper.instantiate();
	create_material("shape_material", Color(0.75f, 0.90f, 1.0f, 0.85f));
	create_icon_material("local_volume_icon", EditorNode::get_singleton()->get_editor_theme()->get_icon(SNAME("GizmoFogVolume"), EditorStringName(EditorIcons)));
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
	LocalVolume3D *lv = Object::cast_to<LocalVolume3D>(p_gizmo->get_node_3d());
	return lv ? lv->get_size() : Vector3();
}

void LocalVolumeGizmoPlugin::begin_handle_action(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary) {
	helper->initialize_handle_action(get_handle_value(p_gizmo, p_id, p_secondary), p_gizmo->get_node_3d()->get_global_transform());
}

void LocalVolumeGizmoPlugin::set_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, Camera3D *p_camera, const Point2 &p_point) {
	LocalVolume3D *lv = Object::cast_to<LocalVolume3D>(p_gizmo->get_node_3d());
	Vector3 size = lv->get_size();

	Vector3 sg[2];
	helper->get_segment(p_camera, p_point, sg);

	Vector3 position;
	helper->box_set_handle(sg, p_id, size, position);
	lv->set_size(size);
	lv->set_global_position(position);
}

void LocalVolumeGizmoPlugin::commit_handle(const EditorNode3DGizmo *p_gizmo, int p_id, bool p_secondary, const Variant &p_restore, bool p_cancel) {
	helper->box_commit_handle(TTR("Change LocalVolume3D Size"), p_cancel, p_gizmo->get_node_3d());
}

void LocalVolumeGizmoPlugin::redraw(EditorNode3DGizmo *p_gizmo) {
	LocalVolume3D *lv = Object::cast_to<LocalVolume3D>(p_gizmo->get_node_3d());
	p_gizmo->clear();

	const Ref<Material> material = get_material("shape_material", p_gizmo);
	Ref<Material> handles_material = get_material("handles");
	const Vector3 size = lv->get_size();
	const Vector3 half = size * 0.5f;

	Vector<Vector3> lines;
	const LocalVolume3D::Shape shape = lv->get_shape();

	auto push_ring = [&](const Vector3 &p_center, const Vector3 &p_axis_a, const Vector3 &p_axis_b) {
		constexpr int SEGS = 32;
		for (int i = 0; i < SEGS; i++) {
			float a0 = (float(i) / SEGS) * Math::TAU;
			float a1 = (float(i + 1) / SEGS) * Math::TAU;
			lines.push_back(p_center + p_axis_a * Math::cos(a0) + p_axis_b * Math::sin(a0));
			lines.push_back(p_center + p_axis_a * Math::cos(a1) + p_axis_b * Math::sin(a1));
		}
	};

	if (shape == LocalVolume3D::SHAPE_BOX) {
		AABB aabb(-half, size);
		for (int i = 0; i < 12; i++) {
			Vector3 a, b;
			aabb.get_edge(i, a, b);
			lines.push_back(a);
			lines.push_back(b);
		}
	} else if (shape == LocalVolume3D::SHAPE_ELLIPSOID) {
		push_ring(Vector3(), Vector3(half.x, 0.0f, 0.0f), Vector3(0.0f, 0.0f, half.z));
		push_ring(Vector3(), Vector3(half.x, 0.0f, 0.0f), Vector3(0.0f, half.y, 0.0f));
		push_ring(Vector3(), Vector3(0.0f, 0.0f, half.z), Vector3(0.0f, half.y, 0.0f));
	} else { // SHAPE_CYLINDER
		push_ring(Vector3(0.0f, half.y, 0.0f), Vector3(half.x, 0.0f, 0.0f), Vector3(0.0f, 0.0f, half.z));
		push_ring(Vector3(0.0f, -half.y, 0.0f), Vector3(half.x, 0.0f, 0.0f), Vector3(0.0f, 0.0f, half.z));
		const Vector3 struts[4] = {
			Vector3(half.x, 0.0f, 0.0f),
			Vector3(-half.x, 0.0f, 0.0f),
			Vector3(0.0f, 0.0f, half.z),
			Vector3(0.0f, 0.0f, -half.z),
		};
		for (const Vector3 &s : struts) {
			lines.push_back(s + Vector3(0.0f, -half.y, 0.0f));
			lines.push_back(s + Vector3(0.0f, half.y, 0.0f));
		}
	}

	Vector<Vector3> handles = helper->box_get_handles(size);
	p_gizmo->add_lines(lines, material);
	p_gizmo->add_collision_segments(lines);
	const Ref<Material> icon = get_material("local_volume_icon", p_gizmo);
	p_gizmo->add_unscaled_billboard(icon, 0.05);
	p_gizmo->add_handles(handles, handles_material);
}
