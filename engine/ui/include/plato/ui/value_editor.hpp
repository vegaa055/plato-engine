// ImGui widgets generated from reflection: edit any registered type's fields without
// writing a line of UI for it.
//
//   const reflect::TypeInfo* info = types.find<ShipDef>();
//   if (ui::edit_value(types, *info, &ship_def)) { ...it changed this frame... }
//
// Each field gets a widget by its type:
//   bool                          a checkbox
//   integers, f32, f64            a drag field (speed scaled to the value's size)
//   std::string                   a text field
//   vectors                       a drag field per component; a vec3/vec4 whose name
//                                 contains "color", "colour" or "tint" gets a colour picker
//   quaternions                   yaw/pitch/roll in degrees (normalized on the way back)
//   registered structs            a tree node with their own fields
// A field of a type reflect does not know (an AssetRef, an enum, a container) shows its
// name and "no editor": edit the whole value as JSON instead (the inspector offers it).
//
// Widgets write straight into the object as they change. Callers that must keep a
// value valid check it afterwards (TypeInfo::validate) and restore it if needed.
#pragma once

#include <plato/core/math.hpp>
#include <plato/reflect/type_info.hpp>

#include <string_view>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::ui {

/// Widgets for every field of `object`, an instance of `type`. Returns whether any
/// field changed this frame.
bool edit_value(const reflect::TypeRegistry& types, const reflect::TypeInfo& type, void* object);

/// A widget for one value of type `key`, labelled `label`. Registered structs open as a
/// tree. Returns whether it changed; draws "no editor" and returns false for a type
/// reflect does not know.
bool edit_field(const reflect::TypeRegistry& types, reflect::TypeKey key, std::string_view label,
                void* value);

/// Whether edit_field has a widget for every field of `type`, recursively. When not,
/// some fields can only be changed as JSON.
[[nodiscard]] bool fully_editable(const reflect::TypeRegistry& types,
                                  const reflect::TypeInfo& type);

/// A rotation as yaw (about +y), pitch (about +x) and roll (about +z), in degrees: how
/// the editor shows quaternions. from_euler_degrees(to_euler_degrees(q)) is q, up to
/// sign and rounding, away from pitch = +-90 degrees.
[[nodiscard]] dvec3 to_euler_degrees(const dquat& rotation);
[[nodiscard]] dquat from_euler_degrees(const dvec3& yaw_pitch_roll);

} // namespace plato::ui
