#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <set>

namespace plato::ecs {

namespace {

// --- Checking definitions ------------------------------------------------------------

Result<> check_types(const TypeVersions& types) {
    for (const auto& [name, version] : types) {
        if (version == 0) {
            return fail(ErrorCode::InvalidData, "types: {} has version 0 (versions start at 1)",
                        name);
        }
    }
    return {};
}

Result<> check_entity(const EntityDef& def, const std::string& path) {
    if (def.prefab && !assets::valid_asset_name(*def.prefab)) {
        return fail(ErrorCode::InvalidData, "{}: invalid prefab name '{}'", path, *def.prefab);
    }
    if (def.children) {
        for (usize i = 0; i < def.children->size(); ++i) {
            const EntityDef& child = (*def.children)[i];
            if (auto checked = check_entity(
                    child, std::format("{}/{}", path, child.name.value_or(std::format("#{}", i))));
                !checked) {
                return checked;
            }
        }
    }
    return {};
}

std::string entity_path(const std::string& parent, const EntityDef& def, usize index) {
    const std::string own = def.name ? *def.name : std::format("#{}", index);
    return parent.empty() ? own : std::format("{}/{}", parent, own);
}

// --- Spawning ------------------------------------------------------------------------

class Spawner {
public:
    Spawner(World& world, const SpawnContext& context)
        : world_(world)
        , context_(context) {}

    Spawner(const Spawner&) = delete;
    Spawner& operator=(const Spawner&) = delete;

    /// Undoes everything created, unless finished.
    ~Spawner() {
        if (!finished_) {
            for (auto it = created_.rbegin(); it != created_.rend(); ++it) {
                world_.destroy(*it); // children first; already-gone entities are skipped
            }
        }
    }

    Result<Entity> spawn(const EntityDef& def, const TypeVersions& types, Entity parent,
                         const std::string& path, u32 depth) {
        const Entity entity = world_.create();
        created_.push_back(entity);
        if (parent != null_entity) {
            // Before the components: a Transform added under its parent is placed there.
            if (auto attached = set_parent(world_, entity, parent, Keep::Local); !attached) {
                return fail(attached.error().code, "{}: {}", path, attached.error().message);
            }
        }
        if (auto filled = fill(entity, def, types, path, depth); !filled) {
            return std::unexpected(std::move(filled.error()));
        }
        return entity;
    }

    void finish(std::span<const Entity> roots) {
        for (const Entity root : roots) {
            settle(world_, root);
        }
        finished_ = true;
    }

private:
    Result<> fill(Entity entity, const EntityDef& def, const TypeVersions& types,
                  const std::string& path, u32 depth) {
        if (def.prefab) {
            if (auto used = use_prefab(entity, *def.prefab, path, depth); !used) {
                return used;
            }
        }
        Registry& registry = world_.registry();
        for (const auto& [type_name, value] : def.components) {
            const ComponentType* type = context_.components->find(type_name);
            if (type == nullptr) {
                if (context_.skip_unknown && context_.skip_unknown(type_name)) {
                    continue;
                }
                return fail(ErrorCode::InvalidData, "{}: unknown component type '{}'", path,
                            type_name);
            }
            const auto written = types.find(type_name);
            const u32 version = written != types.end() ? written->second : type->info->version;
            if (auto read = type->read(*type->info, registry, entity, value.str, version); !read) {
                return fail(read.error().code, "{}: {}", path, read.error().message);
            }
        }
        if (def.name) {
            registry.emplace_or_replace<Name>(entity, Name{.value = *def.name});
        }
        if (def.children) {
            for (usize i = 0; i < def.children->size(); ++i) {
                const EntityDef& child = (*def.children)[i];
                if (auto spawned = spawn(child, types, entity, entity_path(path, child, i), depth);
                    !spawned) {
                    return std::unexpected(std::move(spawned.error()));
                }
            }
        }
        return {};
    }

    Result<> use_prefab(Entity entity, const std::string& name, const std::string& path,
                        u32 depth) {
        if (depth >= max_prefab_depth) {
            return fail(ErrorCode::InvalidData,
                        "{}: prefabs nested more than {} deep (does '{}' use itself?)", path,
                        max_prefab_depth, name);
        }
        if (context_.assets == nullptr) {
            return fail(ErrorCode::InvalidArgument,
                        "{}: uses the prefab '{}', but there is no asset registry", path, name);
        }
        auto prefab = context_.assets->load_now<PrefabDef>(name);
        if (!prefab) {
            return fail(prefab.error().code, "{}: {}", path, prefab.error().message);
        }
        const std::shared_ptr<const PrefabDef> data = prefab->pin();
        return fill(entity, data->root, data->types, std::format("{} ({})", path, name), depth + 1);
    }

    World& world_;
    const SpawnContext& context_;
    std::vector<Entity> created_;
    bool finished_ = false;
};

Result<> check_context(const SpawnContext& context) {
    if (context.components == nullptr) {
        return fail(ErrorCode::InvalidArgument, "spawning needs the component types");
    }
    return {};
}

// --- Saving --------------------------------------------------------------------------

class Saver {
public:
    Saver(const Registry& registry, const ComponentTypes& components)
        : registry_(registry)
        , components_(components) {}

    Result<EntityDef> save(Entity entity) {
        EntityDef def;
        if (const auto* name = registry_.try_get<Name>(entity)) {
            def.name = name->value;
        }
        for (const auto& type : components_.all()) {
            if (!type->has(registry_, entity)) {
                continue;
            }
            auto json = type->write(*type->info, registry_, entity);
            if (!json) {
                return std::unexpected(std::move(json.error()));
            }
            def.components.emplace(type->info->name, glz::raw_json(std::move(*json)));
            used_.insert(type->info);
        }
        const auto* node = registry_.try_get<Hierarchy>(entity);
        for (Entity child = node != nullptr ? node->first_child : null_entity; child != null_entity;
             child = registry_.get<Hierarchy>(child).next_sibling) {
            auto saved = save(child);
            if (!saved) {
                return saved;
            }
            if (!def.children) {
                def.children.emplace();
            }
            def.children->push_back(std::move(*saved));
        }
        return def;
    }

    [[nodiscard]] TypeVersions versions() const {
        TypeVersions types;
        for (const reflect::TypeInfo* info : used_) {
            types.emplace(info->name, info->version);
        }
        return types;
    }

private:
    const Registry& registry_;
    const ComponentTypes& components_;
    std::set<const reflect::TypeInfo*> used_;
};

} // namespace

Result<> WorldDef::validate() const {
    if (!(time >= 0.0) || !std::isfinite(time)) {
        return fail(ErrorCode::InvalidData, "time must be 0 or more seconds, not {}", time);
    }
    if (auto checked = check_types(types); !checked) {
        return checked;
    }
    for (usize i = 0; i < entities.size(); ++i) {
        if (auto checked = check_entity(entities[i], entity_path({}, entities[i], i)); !checked) {
            return checked;
        }
    }
    return {};
}

Result<> PrefabDef::validate() const {
    if (auto checked = check_types(types); !checked) {
        return checked;
    }
    return check_entity(root, root.name.value_or("root"));
}

Result<std::vector<Entity>> spawn_world(World& world, const WorldDef& def,
                                        const SpawnContext& context) {
    if (auto checked = check_context(context); !checked) {
        return std::unexpected(std::move(checked.error()));
    }
    Spawner spawner(world, context);
    std::vector<Entity> roots;
    roots.reserve(def.entities.size());
    for (usize i = 0; i < def.entities.size(); ++i) {
        const EntityDef& entity = def.entities[i];
        auto spawned = spawner.spawn(entity, def.types, null_entity, entity_path({}, entity, i), 0);
        if (!spawned) {
            return std::unexpected(std::move(spawned.error()));
        }
        roots.push_back(*spawned);
    }
    spawner.finish(roots);
    return roots;
}

Result<Entity> spawn_prefab(World& world, const PrefabDef& prefab, const SpawnContext& context,
                            Entity parent) {
    if (auto checked = check_context(context); !checked) {
        return std::unexpected(std::move(checked.error()));
    }
    if (parent != null_entity && !world.alive(parent)) {
        return fail(ErrorCode::InvalidArgument, "spawn_prefab: the parent is not alive");
    }
    Spawner spawner(world, context);
    auto root =
        spawner.spawn(prefab.root, prefab.types, parent, prefab.root.name.value_or("root"), 1);
    if (!root) {
        return root;
    }
    spawner.finish(std::span(&*root, 1));
    return root;
}

Result<WorldDef> save_world(const World& world, const ComponentTypes& components) {
    const Registry& registry = world.registry();
    std::vector<Entity> roots;
    if (const auto* entities = registry.storage<Entity>()) {
        for (const auto [entity] : entities->each()) {
            const auto* node = registry.try_get<Hierarchy>(entity);
            if (node == nullptr || node->parent == null_entity) {
                roots.push_back(entity);
            }
        }
    }
    // Entity order: a world loaded into an empty registry gets its entities in file
    // order, so saving it again writes them in the same order.
    std::ranges::sort(roots, {}, [](Entity entity) { return entt::to_entity(entity); });

    Saver saver(registry, components);
    WorldDef def;
    def.entities.reserve(roots.size());
    for (const Entity root : roots) {
        auto saved = saver.save(root);
        if (!saved) {
            return std::unexpected(std::move(saved.error()));
        }
        def.entities.push_back(std::move(*saved));
    }
    def.types = saver.versions();
    return def;
}

} // namespace plato::ecs
