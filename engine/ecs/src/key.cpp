#include <plato/ecs/key.hpp>

#include <algorithm>

namespace plato::ecs {

KeyLookup find_key(const Registry& registry, std::string_view key) {
    KeyLookup found;
    for (auto [entity, each] : registry.view<Key>().each()) {
        if (each.value != key) {
            continue;
        }
        if (found.entity == null_entity) {
            found.entity = entity;
        } else {
            found.duplicate = true;
            found.entity = std::min(found.entity, entity);
        }
    }
    return found;
}

} // namespace plato::ecs
