#include <plato/astro/ephemeris.hpp>
#include <plato/astro/ephemeris_components.hpp>
#include <plato/astro/time_scales.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/orbit.hpp>
#include <plato/sim/rails.hpp>

#include <format>
#include <utility>
#include <vector>

namespace plato::astro {
namespace {

constexpr std::string_view barycentre = "solar system barycenter";

std::string describe(const ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* name = registry.try_get<ecs::Name>(entity)) {
        return std::format("'{}'", name->value);
    }
    return std::format("entity {}", static_cast<u32>(entity));
}

/// What the ephemeris says of one entity.
struct Placement {
    ecs::Entity entity = ecs::null_entity;
    sim::StateVector state;
    std::optional<Spin> spin;
    std::optional<dquat> facing;
    std::optional<sim::OrbitalElements> elements; ///< if it has a plato.Orbit
};

Result<Placement> placement_of(const ecs::Registry& registry, ecs::Entity entity,
                               const Ephemeris& ephemeris, f64 tdb) {
    const auto& from = registry.get<InitialEphemeris>(entity);
    if (!registry.all_of<ecs::Transform>(entity)) {
        return fail(ErrorCode::InvalidData, "it needs a plato.Transform");
    }
    const std::string_view origin =
        from.relative_to.empty() ? barycentre : std::string_view(from.relative_to);
    const auto state = ephemeris.state(from.body, origin, tdb);
    if (!state) {
        return std::unexpected(state.error());
    }
    Placement placement{
        .entity = entity, .state = *state, .spin = {}, .facing = {}, .elements = {}};
    if (from.spin) {
        const auto spin = ephemeris.spin(from.body, tdb);
        if (!spin) {
            return std::unexpected(spin.error());
        }
        placement.spin = *spin;
    }
    if (!from.facing.empty()) {
        const auto there = ephemeris.state(from.facing, from.body, tdb);
        if (!there) {
            return std::unexpected(there.error());
        }
        const dvec3 across = glm::cross(there->position, dvec3(0.0, 1.0, 0.0));
        if (!(glm::length(across) > 0.0)) {
            return fail(ErrorCode::InvalidData, "facing: '{}' is not beside '{}'", from.facing,
                        from.body);
        }
        const dvec3 x = glm::normalize(there->position);
        const dvec3 z = glm::normalize(across);
        placement.facing = glm::normalize(glm::quat_cast(dmat3(x, glm::cross(z, x), z)));
    }
    if (registry.all_of<sim::Orbit>(entity) &&
        !registry.any_of<sim::GravityAffected, sim::Coast>(entity)) {
        const f64 gm = sim::orbit_gm(registry, entity);
        if (!(gm > 0.0)) {
            return fail(ErrorCode::InvalidData, "its plato.Orbit has no gm to go round");
        }
        const auto elements = sim::elements_of(*state, gm);
        if (!elements) {
            return std::unexpected(elements.error());
        }
        placement.elements = *elements;
    }
    return placement;
}

void place(ecs::World& world, const Placement& placement, f64 time) {
    ecs::Registry& registry = world.registry();
    const ecs::Entity entity = placement.entity;
    auto* frame = registry.try_get<sim::ReferenceFrame>(entity);
    if (auto* affected = registry.try_get<sim::GravityAffected>(entity)) {
        affected->velocity = placement.state.velocity;
    } else if (auto* coast = registry.try_get<sim::Coast>(entity)) {
        coast->velocity = placement.state.velocity;
    } else if (placement.elements) {
        auto& orbit = registry.get<sim::Orbit>(entity);
        orbit.elements = *placement.elements;
        orbit.epoch = time;
    } else if (frame != nullptr) {
        frame->velocity = placement.state.velocity;
    }
    ecs::Transform local = registry.get<ecs::Transform>(entity);
    local.position = placement.state.position;
    if (placement.spin) {
        local.rotation = placement.spin->orientation;
        if (frame != nullptr) {
            frame->angular_velocity = placement.spin->angular_velocity;
        }
    }
    if (placement.facing) {
        local.rotation = *placement.facing;
    }
    registry.remove<InitialEphemeris>(entity);
    ecs::teleport(world, entity, local); // no streak from where the file had it
}

} // namespace

Result<> Epoch::validate() const {
    if (auto date = parse_utc(utc); !date) {
        return fail(date.error().code, "utc: {}", date.error().message);
    }
    return {};
}

Result<> InitialEphemeris::validate() const {
    if (body.empty()) {
        return fail(ErrorCode::InvalidData, "body must name one of the ephemeris's");
    }
    if (spin && !facing.empty()) {
        return fail(ErrorCode::InvalidData, "spin or facing, not both");
    }
    return {};
}

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<Epoch>("plato.Epoch"), types.add<InitialEphemeris>("plato.InitialEphemeris")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_components(ecs::ComponentTypes& components) {
    return components.add<Epoch>().and_then(
        [&components] { return components.add<InitialEphemeris>(); });
}

Result<std::optional<f64>> epoch_of(const ecs::World& world) {
    const auto epochs = world.registry().view<Epoch>();
    if (epochs.size() > 1) {
        return fail(ErrorCode::InvalidData, "a world has one plato.Epoch, not {}", epochs.size());
    }
    if (epochs.empty()) {
        return std::nullopt;
    }
    const auto date = parse_utc(epochs.get<Epoch>(epochs.front()).utc);
    if (!date) {
        return std::unexpected(date.error());
    }
    return tdb_of(*date);
}

Result<> apply_initial_ephemerides(ecs::World& world, f64 time,
                                   const std::filesystem::path& kernels, std::optional<f64> date) {
    ecs::Registry& registry = world.registry();
    const auto wanted = registry.view<InitialEphemeris>();
    if (wanted.empty()) {
        return {};
    }
    const auto epoch = epoch_of(world);
    if (!epoch) {
        return std::unexpected(epoch.error());
    }
    if (!*epoch) {
        return fail(ErrorCode::InvalidData,
                    "bodies placed from the ephemeris need a date: a plato.Epoch");
    }
    const auto ephemeris = Ephemeris::open(kernels);
    if (!ephemeris) {
        return std::unexpected(ephemeris.error());
    }
    const f64 at = date.value_or(**epoch + time);
    std::vector<Placement> placements;
    for (const ecs::Entity entity : wanted) {
        auto placement = placement_of(registry, entity, *ephemeris, at);
        if (!placement) {
            return fail(placement.error().code, "{}: plato.InitialEphemeris: {}",
                        describe(registry, entity), placement.error().message);
        }
        placements.push_back(std::move(*placement));
    }
    if (date) {
        for (auto [entity, changed] : registry.view<Epoch>().each()) {
            changed.utc = format_utc(utc_of(at - time), 3);
        }
    }
    for (const Placement& placement : placements) {
        place(world, placement, time);
    }
    return {};
}

} // namespace plato::astro
