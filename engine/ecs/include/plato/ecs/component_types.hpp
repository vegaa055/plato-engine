// The components that worlds save and load.
//
// A world file names each component by its reflect type name ("plato.Transform"). To
// read and write one without knowing its C++ type, the world code needs a few
// operations per type; ComponentTypes keeps them:
//
//   ecs::ComponentTypes components(types);          // types: a reflect::TypeRegistry
//   components.add<ecs::Transform>();                // registered with reflect first
//   components.add<Velocity>();
//
// Only these components are saved. Others (derived state such as WorldTransform,
// handles to GPU resources) are left out, and must be rebuilt after a load.
#pragma once

#include <plato/core/result.hpp>
#include <plato/ecs/world.hpp>
#include <plato/reflect/registry.hpp>

#include <entt/core/type_info.hpp>

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace plato::ecs {

struct ComponentType {
    const reflect::TypeInfo* info = nullptr;
    /// EnTT's id for the type's storage: registry.storage(storage_id).
    entt::id_type storage_id = 0;
    bool (*has)(const Registry& registry, Entity entity) = nullptr;
    /// The entity's component, to edit in place (the inspector), or null if it has none.
    /// Always null for an empty (tag) type: there is nothing to edit.
    void* (*get)(Registry& registry, Entity entity) = nullptr;
    /// The entity's component as compact JSON (reflect::write_value).
    Result<std::string> (*write)(const reflect::TypeInfo& info, const Registry& registry,
                                 Entity entity) = nullptr;
    /// Reads a value written at schema `version` and adds it to the entity (replacing
    /// any). On failure the entity is unchanged.
    Result<> (*read)(const reflect::TypeInfo& info, Registry& registry, Entity entity,
                     std::string_view json, u32 version) = nullptr;
    void (*remove)(Registry& registry, Entity entity) = nullptr;
};

class ComponentTypes {
public:
    /// `types` must outlive this.
    explicit ComponentTypes(const reflect::TypeRegistry& types)
        : types_(&types) {}

    /// Adds a component type. Fails if T is not registered with reflect, or already here.
    template <class T>
    Result<> add();

    [[nodiscard]] const ComponentType* find(std::string_view name) const {
        const auto found = by_name_.find(name);
        return found != by_name_.end() ? found->second : nullptr;
    }
    /// In the order they were added (the order a saved entity lists them in is by name).
    [[nodiscard]] const std::vector<std::unique_ptr<ComponentType>>& all() const noexcept {
        return all_;
    }
    [[nodiscard]] const reflect::TypeRegistry& types() const noexcept { return *types_; }

private:
    const reflect::TypeRegistry* types_;
    std::vector<std::unique_ptr<ComponentType>> all_;
    std::map<std::string, const ComponentType*, std::less<>> by_name_;
};

template <class T>
Result<> ComponentTypes::add() {
    const reflect::TypeInfo* info = types_->find<T>();
    if (info == nullptr) {
        return fail(ErrorCode::NotFound, "ComponentTypes::add: register {} with reflect first",
                    glz::name_v<T>);
    }
    if (by_name_.contains(info->name)) {
        return fail(ErrorCode::AlreadyExists, "{} is already a saved component", info->name);
    }
    auto type = std::make_unique<ComponentType>();
    type->info = info;
    type->storage_id = entt::type_hash<T>::value();
    type->has = [](const Registry& registry, Entity entity) { return registry.all_of<T>(entity); };
    type->get = []([[maybe_unused]] Registry& registry, [[maybe_unused]] Entity entity) -> void* {
        if constexpr (std::is_empty_v<T>) {
            return nullptr;
        } else {
            return registry.try_get<T>(entity);
        }
    };
    type->write = [](const reflect::TypeInfo& self, [[maybe_unused]] const Registry& registry,
                     [[maybe_unused]] Entity entity) -> Result<std::string> {
        if constexpr (std::is_empty_v<T>) {
            return reflect::write_value(self, T{}); // EnTT stores no value for tags
        } else {
            return reflect::write_value(self, registry.get<T>(entity));
        }
    };
    type->read = [](const reflect::TypeInfo& self, Registry& registry, Entity entity,
                    std::string_view json, u32 version) -> Result<> {
        T value{};
        if (auto read = reflect::read_value(self, value, json, version); !read) {
            return read;
        }
        registry.emplace_or_replace<T>(entity, std::move(value));
        return {};
    };
    type->remove = [](Registry& registry, Entity entity) { registry.remove<T>(entity); };
    by_name_.emplace(info->name, type.get());
    all_.push_back(std::move(type));
    return {};
}

} // namespace plato::ecs
