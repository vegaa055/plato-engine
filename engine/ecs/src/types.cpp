#include <plato/ecs/key.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>

namespace plato::ecs {

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added : {types.add<Transform>("plato.Transform"), types.add<WorldDef>("plato.World"),
                       types.add<PrefabDef>("plato.Prefab"), types.add<Key>("plato.Key")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

} // namespace plato::ecs
