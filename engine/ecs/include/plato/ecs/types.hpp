// The ECS's serializable components, for plato::reflect.
#pragma once

#include <plato/core/result.hpp>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::ecs {

/// Registers plato.Transform (version 1: {position, rotation [w, x, y, z], scale}).
///
/// Hierarchy is not registered: its entity links mean nothing outside this World and
/// need remapping on load, which comes with world files (Phase 2.4). WorldTransform and
/// PreviousWorldTransform are derived, never saved.
Result<> register_types(reflect::TypeRegistry& types);

} // namespace plato::ecs
