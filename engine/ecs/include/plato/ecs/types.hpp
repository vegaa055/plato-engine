// The ECS's serializable components, for plato::reflect.
#pragma once

#include <plato/core/result.hpp>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::ecs {

/// Registers, all at version 1:
///   plato.Transform  {position, rotation [w, x, y, z], scale}
///   plato.World      a world file (world_file.hpp)
///   plato.Prefab     a prefab (world_file.hpp)
///   plato.Key        {value}: a name other data refers to an entity by (key.hpp)
///
/// Hierarchy is not registered: its entity links mean nothing outside this World, so
/// world files express it by nesting. WorldTransform and PreviousWorldTransform are
/// derived, never saved.
Result<> register_types(reflect::TypeRegistry& types);

} // namespace plato::ecs
