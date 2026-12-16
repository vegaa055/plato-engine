#include <plato/reflect/registry.hpp>
#include <plato/ui/value_editor.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>

#include <imgui.h>

namespace plato::ui {

namespace {

using reflect::type_key;

/// Drag speed: about 1% of the value per pixel, so 0.5 and 5e6 both drag usefully.
template <class T>
f32 drag_speed(const T* values, int count) {
    f64 largest = 0.0;
    for (int i = 0; i < count; ++i) {
        largest = std::max(largest, std::abs(static_cast<f64>(values[i])));
    }
    return static_cast<f32>(std::max(largest * 0.01, 0.001));
}

/// ImGui's text fields write into a fixed buffer; this grows the string instead.
int resize_string(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<usize>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

bool edit_string(const char* label, std::string& text) {
    return ImGui::InputText(label, text.data(), text.capacity() + 1,
                            ImGuiInputTextFlags_CallbackResize, resize_string, &text);
}

[[nodiscard]] bool names_a_colour(std::string_view label) {
    std::string lower(label);
    std::ranges::transform(lower, lower.begin(),
                           [](char c) { return static_cast<char>(std::tolower(c)); });
    return lower.contains("color") || lower.contains("colour") || lower.contains("tint");
}

template <class T>
bool edit_scalars(const char* label, ImGuiDataType type, T* values, int count) {
    const f32 speed = drag_speed(values, count);
    if constexpr (std::is_floating_point_v<T>) {
        return ImGui::DragScalarN(label, type, values, count, speed, nullptr, nullptr, "%.6g");
    } else {
        return ImGui::DragScalarN(label, type, values, count, std::max(speed, 0.2F));
    }
}

template <class Quat>
bool edit_rotation(const char* label, Quat& rotation) {
    dvec3 angles = to_euler_degrees(dquat(rotation));
    if (!ImGui::DragScalarN(label, ImGuiDataType_Double, &angles.x, 3, 0.5F, nullptr, nullptr,
                            "%.2f deg")) {
        return false;
    }
    rotation = Quat(glm::normalize(from_euler_degrees(angles)));
    return true;
}

/// Widgets for the primitives TypeRegistry starts with. Returns nullopt for others.
std::optional<bool> edit_primitive(reflect::TypeKey key, const char* label, void* value) {
    if (key == type_key<bool>()) {
        return ImGui::Checkbox(label, static_cast<bool*>(value));
    }
    if (key == type_key<i32>()) {
        return edit_scalars(label, ImGuiDataType_S32, static_cast<i32*>(value), 1);
    }
    if (key == type_key<u32>()) {
        return edit_scalars(label, ImGuiDataType_U32, static_cast<u32*>(value), 1);
    }
    if (key == type_key<i64>()) {
        return edit_scalars(label, ImGuiDataType_S64, static_cast<i64*>(value), 1);
    }
    if (key == type_key<u64>()) {
        return edit_scalars(label, ImGuiDataType_U64, static_cast<u64*>(value), 1);
    }
    if (key == type_key<f32>()) {
        return edit_scalars(label, ImGuiDataType_Float, static_cast<f32*>(value), 1);
    }
    if (key == type_key<f64>()) {
        return edit_scalars(label, ImGuiDataType_Double, static_cast<f64*>(value), 1);
    }
    if (key == type_key<std::string>()) {
        return edit_string(label, *static_cast<std::string*>(value));
    }
    if (key == type_key<vec2>()) {
        return edit_scalars(label, ImGuiDataType_Float, &static_cast<vec2*>(value)->x, 2);
    }
    if (key == type_key<vec3>()) {
        auto& v = *static_cast<vec3*>(value);
        return names_a_colour(label) ? ImGui::ColorEdit3(label, &v.x, ImGuiColorEditFlags_Float)
                                     : edit_scalars(label, ImGuiDataType_Float, &v.x, 3);
    }
    if (key == type_key<vec4>()) {
        auto& v = *static_cast<vec4*>(value);
        return names_a_colour(label) ? ImGui::ColorEdit4(label, &v.x, ImGuiColorEditFlags_Float)
                                     : edit_scalars(label, ImGuiDataType_Float, &v.x, 4);
    }
    if (key == type_key<dvec2>()) {
        return edit_scalars(label, ImGuiDataType_Double, &static_cast<dvec2*>(value)->x, 2);
    }
    if (key == type_key<dvec3>()) {
        return edit_scalars(label, ImGuiDataType_Double, &static_cast<dvec3*>(value)->x, 3);
    }
    if (key == type_key<dvec4>()) {
        return edit_scalars(label, ImGuiDataType_Double, &static_cast<dvec4*>(value)->x, 4);
    }
    if (key == type_key<quat>()) {
        return edit_rotation(label, *static_cast<quat*>(value));
    }
    if (key == type_key<dquat>()) {
        return edit_rotation(label, *static_cast<dquat*>(value));
    }
    return std::nullopt;
}

} // namespace

bool edit_value(const reflect::TypeRegistry& types, const reflect::TypeInfo& type, void* object) {
    bool changed = false;
    for (usize i = 0; i < type.fields.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        changed =
            edit_field(types, type.fields[i].type, type.fields[i].name, type.field(object, i)) ||
            changed;
        ImGui::PopID();
    }
    return changed;
}

bool edit_field(const reflect::TypeRegistry& types, reflect::TypeKey key, std::string_view label,
                void* value) {
    const std::string name(label);
    if (const auto edited = edit_primitive(key, name.c_str(), value)) {
        return *edited;
    }
    const reflect::TypeInfo* info = types.find_key(key);
    if (info == nullptr || info->kind != reflect::TypeKind::Struct) {
        ImGui::TextDisabled("%s: no editor (edit as JSON)", name.c_str());
        return false;
    }
    if (!ImGui::TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_DefaultOpen, "%s (%s)", name.c_str(),
                           info->name.c_str())) {
        return false;
    }
    const bool changed = edit_value(types, *info, value);
    ImGui::TreePop();
    return changed;
}

bool fully_editable(const reflect::TypeRegistry& types, const reflect::TypeInfo& type) {
    return std::ranges::all_of(type.fields, [&](const reflect::FieldInfo& field) {
        const reflect::TypeInfo* info = types.find_key(field.type);
        return info != nullptr &&
               (info->kind == reflect::TypeKind::Primitive || fully_editable(types, *info));
    });
}

dvec3 to_euler_degrees(const dquat& rotation) {
    // glm's eulerAngles is (pitch about x, yaw about y, roll about z).
    const dvec3 pyr = glm::degrees(glm::eulerAngles(glm::normalize(rotation)));
    return {pyr.y, pyr.x, pyr.z};
}

dquat from_euler_degrees(const dvec3& yaw_pitch_roll) {
    return dquat(glm::radians(dvec3(yaw_pitch_roll.y, yaw_pitch_roll.x, yaw_pitch_roll.z)));
}

} // namespace plato::ui
