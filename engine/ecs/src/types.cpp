#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/reflect/registry.hpp>

namespace plato::ecs {

Result<> register_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<Transform>("plato.Transform"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::ecs
