#include <plato/assets/asset_registry.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/ui/inspector.hpp>
#include <plato/ui/value_editor.hpp>

#include <algorithm>
#include <cctype>
#include <format>
#include <vector>

#include <imgui.h>

namespace plato::ui {

namespace {

int resize_string(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<usize>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

bool input_text(const char* label, std::string& text, ImGuiInputTextFlags flags = 0) {
    return ImGui::InputText(label, text.data(), text.capacity() + 1,
                            flags | ImGuiInputTextFlags_CallbackResize, resize_string, &text);
}

bool input_multiline(const char* label, std::string& text, const ImVec2& size) {
    return ImGui::InputTextMultiline(label, text.data(), text.capacity() + 1, size,
                                     ImGuiInputTextFlags_CallbackResize, resize_string, &text);
}

[[nodiscard]] bool contains_ignoring_case(std::string_view text, std::string_view part) {
    return std::ranges::search(
               text, part,
               [](char a, char b) {
                   return std::tolower(static_cast<unsigned char>(a)) ==
                          std::tolower(static_cast<unsigned char>(b));
               }).begin() != text.end() ||
           part.empty();
}

void* imgui_id(ecs::Entity entity) {
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(entt::to_integral(entity)) + 1);
}

void error_text(const std::string& message) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0F, 0.45F, 0.4F, 1.0F));
    ImGui::TextWrapped("%s", message.c_str());
    ImGui::PopStyleColor();
}

} // namespace

struct Inspector::State {
    ecs::Entity selected = ecs::null_entity;
    std::string filter;

    // The component being edited as JSON, if any, and the latest component error.
    entt::id_type json_component = 0;
    std::string json_text;
    entt::id_type error_component = 0;
    std::string component_error;
    std::string new_name; ///< for an entity without a Name

    // Definitions: the asset shown and the copy being edited.
    AssetId asset;
    std::shared_ptr<void> copy;
    AssetId copy_of;
    u32 copy_version = 0;
    bool dirty = false;
    bool applying = false; ///< an Apply is waiting for the registry's next update()
    std::string asset_message;
    bool asset_message_is_error = false;
    std::optional<InspectorTab> show_tab;

    void select(ecs::Entity entity) {
        if (entity != selected) {
            selected = entity;
            json_component = 0;
            error_component = 0;
            new_name.clear();
        }
    }

    // --- Entities --------------------------------------------------------------------

    void entities_tab(const InspectorContext& context) {
        ecs::World& world = *context.world;
        ecs::Registry& registry = world.registry();
        input_text("filter", filter);
        ImGui::SameLine();
        ImGui::TextDisabled("%zu entities", world.size());

        const f32 list_width = ImGui::GetContentRegionAvail().x * 0.4F;
        if (ImGui::BeginChild("entity list", ImVec2(list_width, 0.0F),
                              ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
            entity_list(registry);
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("entity", ImVec2(0.0F, 0.0F), ImGuiChildFlags_Borders)) {
            if (selected == ecs::null_entity) {
                ImGui::TextDisabled("Select an entity");
            } else {
                entity_details(context);
            }
        }
        ImGui::EndChild();
    }

    void entity_list(const ecs::Registry& registry) {
        std::vector<ecs::Entity> shown;
        if (const auto* entities = registry.storage<ecs::Entity>()) {
            for (const auto [entity] : entities->each()) {
                const bool root = ecs::parent_of(registry, entity) == ecs::null_entity;
                if (filter.empty()
                        ? root
                        : contains_ignoring_case(entity_label(registry, entity), filter)) {
                    shown.push_back(entity);
                }
            }
        }
        std::ranges::sort(shown, {}, [](ecs::Entity e) { return entt::to_integral(e); });
        for (const ecs::Entity entity : shown) {
            entity_node(registry, entity, filter.empty());
        }
    }

    void entity_node(const ecs::Registry& registry, ecs::Entity entity, bool with_children) {
        const auto* node = registry.try_get<ecs::Hierarchy>(entity);
        const bool leaf =
            !with_children || node == nullptr || node->first_child == ecs::null_entity;
        ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (leaf) {
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        }
        if (entity == selected) {
            flags |= ImGuiTreeNodeFlags_Selected;
        }
        const std::string label = entity_label(registry, entity);
        const bool open = ImGui::TreeNodeEx(imgui_id(entity), flags, "%s", label.c_str());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            select(entity);
        }
        if (open && !leaf) {
            for (ecs::Entity child = node->first_child; child != ecs::null_entity;
                 child = registry.get<ecs::Hierarchy>(child).next_sibling) {
                entity_node(registry, child, true);
            }
            ImGui::TreePop();
        }
    }

    void entity_details(const InspectorContext& context) {
        ecs::World& world = *context.world;
        ecs::Registry& registry = world.registry();
        const ecs::Entity entity = selected;
        ImGui::Text("Entity #%u (version %u)", entt::to_entity(entity),
                    static_cast<u32>(entt::to_version(entity)));

        // The name is the file's "name", not a saved component: edited here.
        if (auto* name = registry.try_get<ecs::Name>(entity)) {
            if (input_text("name", name->value, ImGuiInputTextFlags_EnterReturnsTrue) &&
                name->value.empty()) {
                registry.remove<ecs::Name>(entity);
            }
        } else if (input_text("name", new_name, ImGuiInputTextFlags_EnterReturnsTrue) &&
                   !new_name.empty()) {
            registry.emplace<ecs::Name>(entity, ecs::Name{.value = new_name});
            new_name.clear();
        }

        if (const ecs::Entity parent = ecs::parent_of(registry, entity);
            parent != ecs::null_entity) {
            const std::string label = std::format("parent: {}", entity_label(registry, parent));
            if (ImGui::SmallButton(label.c_str())) {
                select(parent);
                return;
            }
            ImGui::SameLine();
        }
        if (ImGui::SmallButton("destroy")) {
            world.destroy(entity); // its children too
            select(ecs::null_entity);
            return;
        }
        ImGui::Separator();

        for (const auto& type : context.components->all()) {
            if (type->has(registry, entity)) {
                component(context, *type);
                if (!registry.valid(entity)) {
                    return;
                }
            }
        }
        add_component_combo(context);
        runtime_components(context);
    }

    void component(const InspectorContext& context, const ecs::ComponentType& type) {
        ecs::World& world = *context.world;
        ecs::Registry& registry = world.registry();
        const ecs::Entity entity = selected;
        const reflect::TypeInfo& info = *type.info;
        ImGui::PushID(info.name.c_str());
        bool keep = true;
        if (ImGui::CollapsingHeader(info.name.c_str(), &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
            if (json_component == type.storage_id) {
                component_json(world, type);
            } else if (void* value = type.get(registry, entity)) {
                auto before = type.write(info, registry, entity);
                if (edit_value(context.components->types(), info, value) && before) {
                    set_component_result(type, finish_component_edit(world, type, entity, *before));
                }
                if (ImGui::SmallButton("edit as JSON")) {
                    if (auto text = type.write(info, registry, entity)) {
                        json_component = type.storage_id;
                        json_text = std::move(*text);
                    }
                }
                if (!fully_editable(context.components->types(), info)) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(some fields only as JSON)");
                }
            } else {
                ImGui::TextDisabled("a tag: no values");
            }
            if (error_component == type.storage_id && !component_error.empty()) {
                error_text(component_error);
            }
        }
        if (!keep) {
            type.remove(registry, entity);
            if (registry.all_of<ecs::Transform>(entity)) {
                ecs::settle(world, entity);
            }
        }
        ImGui::PopID();
    }

    void component_json(ecs::World& world, const ecs::ComponentType& type) {
        const f32 lines = static_cast<f32>(std::ranges::count(json_text, '\n') + 3);
        input_multiline("##json", json_text,
                        ImVec2(-1.0F, std::min(lines, 16.0F) * ImGui::GetTextLineHeight()));
        if (ImGui::SmallButton("apply")) {
            ecs::Registry& registry = world.registry();
            auto read = type.read(*type.info, registry, selected, json_text, type.info->version);
            if (read && registry.all_of<ecs::Transform>(selected)) {
                ecs::settle(world, selected);
            }
            set_component_result(type, std::move(read));
            if (error_component == 0) {
                json_component = 0;
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("cancel")) {
            json_component = 0;
        }
    }

    void set_component_result(const ecs::ComponentType& type, const Result<>& result) {
        if (result) {
            if (error_component == type.storage_id) {
                error_component = 0;
                component_error.clear();
            }
        } else {
            error_component = type.storage_id;
            component_error = result.error().message;
        }
    }

    void add_component_combo(const InspectorContext& context) {
        ecs::Registry& registry = context.world->registry();
        if (!ImGui::BeginCombo("##add", "add a component...")) {
            return;
        }
        for (const auto& type : context.components->all()) {
            if (!type->has(registry, selected) && ImGui::Selectable(type->info->name.c_str())) {
                set_component_result(*type, add_default_component(*context.world, *type, selected));
            }
        }
        ImGui::EndCombo();
    }

    void runtime_components(const InspectorContext& context) const {
        const ecs::Registry& registry = context.world->registry();
        std::vector<std::string_view> names;
        for (const auto [id, storage] : registry.storage()) {
            if (!storage.contains(selected) || id == entt::type_hash<ecs::Name>::value()) {
                continue;
            }
            const bool saved =
                std::ranges::any_of(context.components->all(),
                                    [id](const auto& type) { return type->storage_id == id; });
            if (!saved) {
                names.push_back(storage.info().name());
            }
        }
        if (names.empty()) {
            return;
        }
        std::ranges::sort(names);
        ImGui::Spacing();
        ImGui::TextDisabled("Also (derived at run time, not saved):");
        for (const std::string_view name : names) {
            ImGui::BulletText("%.*s", static_cast<int>(name.size()), name.data());
        }
    }

    // --- Definitions -----------------------------------------------------------------

    void definitions_tab(const InspectorContext& context) {
        assets::AssetRegistry& registry = *context.assets;
        const std::vector<assets::LoadedAsset> loaded = registry.loaded();
        const f32 list_width = ImGui::GetContentRegionAvail().x * 0.4F;
        if (ImGui::BeginChild("asset list", ImVec2(list_width, 0.0F),
                              ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX)) {
            for (const assets::LoadedAsset& item : loaded) {
                if (ImGui::Selectable(item.info->name.c_str(), item.info->id == asset)) {
                    if (item.info->id != asset) {
                        asset = item.info->id;
                        drop_copy();
                    }
                }
                ImGui::SetItemTooltip("%s, version %u", item.info->type.c_str(), item.version);
            }
        }
        ImGui::EndChild();
        ImGui::SameLine();
        if (ImGui::BeginChild("asset", ImVec2(0.0F, 0.0F), ImGuiChildFlags_Borders)) {
            const auto found = std::ranges::find(
                loaded, asset, [](const assets::LoadedAsset& item) { return item.info->id; });
            if (found == loaded.end()) {
                ImGui::TextDisabled("Select a definition");
            } else {
                definition(context, *found);
            }
        }
        ImGui::EndChild();
    }

    void drop_copy() {
        copy.reset();
        dirty = false;
        applying = false;
        asset_message.clear();
    }

    void definition(const InspectorContext& context, const assets::LoadedAsset& item) {
        assets::AssetRegistry& registry = *context.assets;
        const reflect::TypeInfo& type = *item.type;
        ImGui::Text("%s", item.info->name.c_str());
        ImGui::TextDisabled("%s, version %u", type.type_tag().c_str(), item.version);
        ImGui::TextDisabled("%s", item.info->path.filename().string().c_str());
        if (item.error) {
            error_text(std::format("Latest load failed: {}", item.error->message));
        }
        if (applying && item.version != copy_version) {
            drop_copy(); // the applied copy is live: edit a fresh one
        }
        // Not being edited: follow the asset (a hot reload, an Apply) with a new copy.
        if (!applying && item.data != nullptr &&
            (copy == nullptr || copy_of != item.info->id ||
             (!dirty && item.version != copy_version))) {
            auto copied = registry.copy(item.info->id);
            if (!copied) {
                error_text(copied.error().message);
                return;
            }
            copy = std::move(*copied);
            copy_of = item.info->id;
            copy_version = item.version;
        }
        if (applying || copy == nullptr) {
            ImGui::TextDisabled("Applying...");
            return;
        }
        if (dirty && item.version != copy_version) {
            error_text("The asset changed since these edits began. Revert to see it.");
        }
        ImGui::Separator();

        dirty = edit_value(context.components->types(), type, copy.get()) || dirty;
        Result<> valid;
        if (type.validate != nullptr) {
            valid = type.validate(type, copy.get());
            if (!valid) {
                error_text(valid.error().message);
            }
        }
        ImGui::Separator();
        ImGui::BeginDisabled(!dirty || !valid);
        if (ImGui::Button("apply")) {
            apply(registry, item);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Every user of the asset sees these values from the next frame");
        ImGui::SameLine();
        ImGui::BeginDisabled(!valid);
        if (ImGui::Button("save")) {
            if (auto saved = registry.save(item.info->id, copy.get()); !saved) {
                set_asset_message(saved.error().message, true);
            } else {
                set_asset_message(std::format("Saved to {}", item.info->path.filename().string()),
                                  false);
                if (dirty) {
                    apply(registry, item);
                }
            }
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Apply, and write the values to the asset's file");
        ImGui::SameLine();
        ImGui::BeginDisabled(!dirty);
        if (ImGui::Button("revert")) {
            drop_copy();
        }
        ImGui::EndDisabled();
        if (!asset_message.empty()) {
            if (asset_message_is_error) {
                error_text(asset_message);
            } else {
                ImGui::TextDisabled("%s", asset_message.c_str());
            }
        }
    }

    void apply(assets::AssetRegistry& registry, const assets::LoadedAsset& item) {
        if (auto replaced = registry.replace(item.info->id, std::move(copy)); !replaced) {
            set_asset_message(replaced.error().message, true);
            return;
        }
        copy.reset(); // the registry owns it now: never change it again
        dirty = false;
        applying = true;
        copy_version = item.version;
    }

    void set_asset_message(std::string message, bool is_error) {
        asset_message = std::move(message);
        asset_message_is_error = is_error;
    }
};

Inspector::Inspector()
    : state_(std::make_unique<State>()) {}
Inspector::~Inspector() = default;
Inspector::Inspector(Inspector&&) noexcept = default;
Inspector& Inspector::operator=(Inspector&&) noexcept = default;

ecs::Entity Inspector::selected() const noexcept {
    return state_->selected;
}

void Inspector::select(ecs::Entity entity) noexcept {
    state_->select(entity);
}

void Inspector::select_asset(AssetId id) noexcept {
    if (id != state_->asset) {
        state_->asset = id;
        state_->drop_copy();
    }
}

void Inspector::show_tab(InspectorTab tab) noexcept {
    state_->show_tab = tab;
}

void Inspector::draw(const InspectorContext& context, bool* open) {
    PLATO_ASSERT(context.world != nullptr && context.components != nullptr,
                 "the inspector needs a world and its component types");
    if (state_->selected != ecs::null_entity &&
        !context.world->registry().valid(state_->selected)) {
        state_->select(ecs::null_entity); // destroyed since the last frame
    }
    const f32 scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowSize(ImVec2(620.0F * scale, 480.0F * scale), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Inspector", open)) {
        ImGui::End();
        return;
    }
    const auto flags = [this](InspectorTab tab) {
        return state_->show_tab == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
    };
    if (ImGui::BeginTabBar("inspector tabs")) {
        if (ImGui::BeginTabItem("Entities", nullptr, flags(InspectorTab::Entities))) {
            state_->entities_tab(context);
            ImGui::EndTabItem();
        }
        if (context.assets != nullptr &&
            ImGui::BeginTabItem("Definitions", nullptr, flags(InspectorTab::Definitions))) {
            state_->definitions_tab(context);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    state_->show_tab.reset();
    ImGui::End();
}

Result<> finish_component_edit(ecs::World& world, const ecs::ComponentType& type,
                               ecs::Entity entity, std::string_view before) {
    ecs::Registry& registry = world.registry();
    Result<> result;
    if (const void* value = type.get(registry, entity);
        value != nullptr && type.info->validate != nullptr) {
        result = type.info->validate(*type.info, value);
        if (!result) {
            static_cast<void>(type.read(*type.info, registry, entity, before, type.info->version));
        }
    }
    if (registry.all_of<ecs::Transform>(entity)) {
        ecs::settle(world, entity); // shown where it now is, not streaking there
    }
    return result;
}

Result<> add_default_component(ecs::World& world, const ecs::ComponentType& type,
                               ecs::Entity entity) {
    ecs::Registry& registry = world.registry();
    auto added = type.read(*type.info, registry, entity, "{}", type.info->version);
    if (added && registry.all_of<ecs::Transform>(entity)) {
        ecs::settle(world, entity);
    }
    return added;
}

std::string entity_label(const ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* name = registry.try_get<ecs::Name>(entity);
        name != nullptr && !name->value.empty()) {
        return name->value;
    }
    return std::format("#{}", entt::to_entity(entity));
}

} // namespace plato::ui
