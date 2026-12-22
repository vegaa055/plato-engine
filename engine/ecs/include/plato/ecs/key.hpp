// Keys: names that other data can refer to an entity by (ADR 0031).
//
// An entity's Name is for people and need not be unique. A plato.Key is an identity: a
// world file, a save or a joint names an entity by it, and it is saved with the entity.
// Keys should be unique in a world; find_key() reports a second entity with the same key.
//
//   { "name": "station", "components": { "plato.Key": { "value": "station" }, ... } }
#pragma once

#include <plato/ecs/world.hpp>

#include <string>
#include <string_view>

namespace plato::ecs {

/// plato.Key: the name other data refers to this entity by.
struct Key {
    std::string value;
};

/// What find_key() found.
struct KeyLookup {
    Entity entity = null_entity; ///< null: no entity has the key
    bool duplicate = false;      ///< more than one has it (entity: the lowest)
};

/// The entity with `key`: a scan of every plato.Key.
[[nodiscard]] KeyLookup find_key(const Registry& registry, std::string_view key);

} // namespace plato::ecs
