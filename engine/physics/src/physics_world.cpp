// The world's rigid bodies in Jolt: one space per reference frame, kept in step with the
// entities (ADR 0026), with gravity (ADR 0027) and craft (ADR 0028). The only file that
// sees Jolt, apart from the job adapter.
#include <plato/assets/asset_registry.hpp>
#include <plato/core/log.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>

// clang-format off
#include <Jolt/Jolt.h> // first: the other Jolt headers need what it sets up
// clang-format on

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>

#include "craft_model.hpp"
#include "jolt_jobs.hpp"

namespace plato::physics {

namespace {

// --- Jolt's process-wide state ---------------------------------------------------------

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral" // Jolt's own printf format
#endif
void jolt_trace(const char* format, ...) {
    std::array<char, 1024> text{};
    va_list args;
    va_start(args, format);
    std::vsnprintf(text.data(), text.size(), format, args);
    va_end(args);
    PLATO_LOG_INFO("Jolt: {}", text.data());
}
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#ifdef JPH_ENABLE_ASSERTS
bool jolt_assert_failed(const char* expression, const char* message, const char* file,
                        JPH::uint line) {
    PLATO_LOG_ERROR("Jolt assert {} failed ({}:{}): {}", expression, file, line,
                    message != nullptr ? message : "");
    return true; // break
}
#endif

std::mutex runtime_mutex;
u32 runtime_users = 0;

/// Jolt's allocator, factory and types, set up while any PhysicsWorld lives.
struct JoltRuntime {
    JoltRuntime() {
        const std::scoped_lock lock(runtime_mutex);
        if (runtime_users++ == 0) {
            JPH::RegisterDefaultAllocator();
            JPH::Trace = jolt_trace;
            JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = jolt_assert_failed;)
            JPH::Factory::sInstance = new JPH::Factory();
            JPH::RegisterTypes();
        }
    }
    ~JoltRuntime() {
        const std::scoped_lock lock(runtime_mutex);
        if (--runtime_users == 0) {
            JPH::UnregisterTypes();
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }
    }
    JoltRuntime(const JoltRuntime&) = delete;
    JoltRuntime& operator=(const JoltRuntime&) = delete;
};

// --- Layers: what may touch what -------------------------------------------------------

namespace object_layers {
constexpr JPH::ObjectLayer still = 0; ///< static bodies
constexpr JPH::ObjectLayer moving = 1;
} // namespace object_layers

namespace broad_layers {
constexpr JPH::BroadPhaseLayer still(0);
constexpr JPH::BroadPhaseLayer moving(1);
constexpr JPH::uint count = 2;
} // namespace broad_layers

class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface {
public:
    JPH::uint GetNumBroadPhaseLayers() const override { return broad_layers::count; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
        return layer == object_layers::still ? broad_layers::still : broad_layers::moving;
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
        return layer == broad_layers::still ? "still" : "moving";
    }
#endif
};

class ObjectVsBroadPhase final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broad) const override {
        return layer == object_layers::moving || broad == broad_layers::moving;
    }
};

class ObjectPairs final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        return a == object_layers::moving || b == object_layers::moving;
    }
};

// --- Conversions -----------------------------------------------------------------------

JPH::RVec3 to_jolt_position(const dvec3& v) {
    return {v.x, v.y, v.z};
}

JPH::Vec3 to_jolt(const dvec3& v) {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}

JPH::Quat to_jolt(const dquat& q) {
    const dquat unit = glm::normalize(q);
    return {static_cast<float>(unit.x), static_cast<float>(unit.y), static_cast<float>(unit.z),
            static_cast<float>(unit.w)};
}

dvec3 from_jolt(JPH::RVec3Arg v) {
    return {v.GetX(), v.GetY(), v.GetZ()};
}

dvec3 from_jolt(JPH::Vec3Arg v) {
    return {static_cast<f64>(v.GetX()), static_cast<f64>(v.GetY()), static_cast<f64>(v.GetZ())};
}

dquat from_jolt(JPH::QuatArg q) {
    return glm::normalize(dquat(static_cast<f64>(q.GetW()), static_cast<f64>(q.GetX()),
                                static_cast<f64>(q.GetY()), static_cast<f64>(q.GetZ())));
}

dmat3 from_jolt(JPH::Mat44Arg m) {
    dmat3 result(0.0);
    for (int column = 0; column < 3; ++column) {
        const JPH::Vec4 c = m.GetColumn4(static_cast<JPH::uint>(column));
        result[column] = dvec3(static_cast<f64>(c.GetX()), static_cast<f64>(c.GetY()),
                               static_cast<f64>(c.GetZ()));
    }
    return result;
}

// --- Shapes ----------------------------------------------------------------------------

Result<JPH::Ref<JPH::ShapeSettings>> solid(const ColliderShape& shape, f64 body_density) {
    const auto f = [](f64 value) { return static_cast<float>(value); };
    JPH::Ref<JPH::ConvexShapeSettings> made;
    if (shape.kind == "sphere") {
        made = new JPH::SphereShapeSettings(f(shape.radius));
    } else if (shape.kind == "box") {
        const f64 smallest =
            std::min({shape.half_extents.x, shape.half_extents.y, shape.half_extents.z});
        made = new JPH::BoxShapeSettings(to_jolt(shape.half_extents),
                                         std::min(JPH::cDefaultConvexRadius, f(0.5 * smallest)));
    } else if (shape.kind == "capsule") {
        made = new JPH::CapsuleShapeSettings(f(shape.half_height), f(shape.radius));
    } else if (shape.kind == "cylinder") {
        made = new JPH::CylinderShapeSettings(
            f(shape.half_height), f(shape.radius),
            std::min(JPH::cDefaultConvexRadius,
                     f(0.5 * std::min(shape.half_height, shape.radius))));
    } else {
        return fail(ErrorCode::InvalidData, "unknown shape kind '{}'", shape.kind);
    }
    made->SetDensity(f(shape.density > 0.0 ? shape.density : body_density));
    return JPH::Ref<JPH::ShapeSettings>(made);
}

bool placed(const ColliderShape& shape) {
    return shape.position != dvec3(0.0) || shape.rotation != dquat(1.0, 0.0, 0.0, 0.0);
}

/// The body's shape: its collider at its density, scaled as its transform is.
Result<JPH::RefConst<JPH::Shape>> make_shape(const ColliderDef& collider, f64 density,
                                             const dvec3& scale) {
    JPH::Ref<JPH::ShapeSettings> settings;
    if (collider.shapes.size() == 1 && !placed(collider.shapes.front())) {
        auto one = solid(collider.shapes.front(), density);
        if (!one) {
            return std::unexpected(std::move(one.error()));
        }
        settings = *one;
    } else if (collider.shapes.size() == 1) {
        auto one = solid(collider.shapes.front(), density);
        if (!one) {
            return std::unexpected(std::move(one.error()));
        }
        settings = new JPH::RotatedTranslatedShapeSettings(
            to_jolt(collider.shapes.front().position), to_jolt(collider.shapes.front().rotation),
            one->GetPtr());
    } else {
        auto* compound = new JPH::StaticCompoundShapeSettings();
        settings = compound;
        for (const ColliderShape& shape : collider.shapes) {
            auto each = solid(shape, density);
            if (!each) {
                return std::unexpected(std::move(each.error()));
            }
            compound->AddShape(to_jolt(shape.position), to_jolt(shape.rotation), each->GetPtr());
        }
    }
    JPH::ShapeSettings::ShapeResult result = settings->Create();
    if (result.HasError()) {
        return fail(ErrorCode::InvalidData, "Jolt refused the collider: {}",
                    result.GetError().c_str());
    }
    JPH::RefConst<JPH::Shape> shape = result.Get();
    if (scale != dvec3(1.0)) {
        const JPH::Vec3 valid = shape->MakeScaleValid(to_jolt(scale));
        shape = new JPH::ScaledShape(shape, valid);
    }
    return shape;
}

JPH::EMotionType motion_of(const RigidBodyDef& def) {
    if (def.motion == "static") {
        return JPH::EMotionType::Static;
    }
    return def.motion == "kinematic" ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic;
}

std::string describe(const ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* name = registry.try_get<ecs::Name>(entity)) {
        return std::format("'{}'", name->value);
    }
    return std::format("entity {}", static_cast<u32>(entity));
}

// --- Gravity in a space (ADR 0027) ------------------------------------------------------

/// A source whose pull is felt in full: one in the space's bubble.
struct NearSource {
    dvec3 position{0.0}; ///< in the space's frame
    f64 gm = 0.0;
    f64 radius = 0.0; ///< within it, the pull of a uniform sphere
};

/// What moves a space's bodies besides contacts, for one tick: its bubble's sources in
/// full, the tides of everything else, and its frame's turning.
struct Pull {
    std::vector<NearSource> near;
    dmat3 tide{0.0}; ///< 1/s^2: the acceleration of the far sources at x is tide * x
    dvec3 spin{0.0}; ///< rad/s: the frame's turning, in its own axes
    bool any = false;

    /// The change in velocity over a step of `h` for a body at `x` moving at `v`.
    /// Everything but the Coriolis term is taken at x; the Coriolis term at the
    /// step's mean velocity, (v + v') / 2, so it only turns the velocity, as it does,
    /// and never grows it (a Cayley step: explicit, it would spiral outwards).
    [[nodiscard]] dvec3 kick(const dvec3& x, const dvec3& v, f64 h) const {
        const dvec3 y = v + h * at(x) - h * glm::cross(spin, v);
        const dvec3 k = h * spin; // solves v' + k x v' = y
        return (y - glm::cross(k, y) + glm::dot(k, y) * k) / (1.0 + glm::dot(k, k)) - v;
    }

    /// The acceleration at `x` without the Coriolis term.
    [[nodiscard]] dvec3 at(const dvec3& x) const {
        dvec3 a = tide * x - glm::cross(spin, glm::cross(spin, x));
        for (const NearSource& source : near) {
            const dvec3 d = source.position - x;
            const f64 r2 = glm::dot(d, d);
            if (r2 < source.radius * source.radius) {
                a += source.gm / (source.radius * source.radius * source.radius) * d;
            } else if (r2 > 0.0) {
                a += source.gm / (r2 * std::sqrt(r2)) * d;
            }
        }
        return a;
    }
};

/// The tidal tensor of a point mass `gm` at `r` from the origin: the pull at x, less the
/// pull at the origin, is tensor * x to first order in x.
dmat3 tidal_tensor(const dvec3& r, f64 gm) {
    const f64 r2 = glm::dot(r, r);
    const dvec3 u = r / std::sqrt(r2);
    const f64 k = gm / (r2 * std::sqrt(r2));
    dmat3 t(0.0);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            t[i][j] = k * (3.0 * u[i] * u[j] - (i == j ? 1.0 : 0.0));
        }
    }
    return t;
}

/// One reference frame's bodies.
struct Space {
    std::unique_ptr<JPH::PhysicsSystem> system;
    u32 bodies = 0;
    Pull pull; ///< this tick's
};

/// What a craft is made of, found by check_craft().
struct CraftParts {
    const CraftDef* def = nullptr;
    std::vector<const ThrusterDef*> kinds; ///< one per thruster
    const FlightAssistDef* assist = nullptr;
};

/// A craft as physics keeps it (ADR 0028).
struct CraftLink {
    // From its definitions and its plato.CraftControls, this tick.
    f64 dry_mass = 0.0;
    f64 capacity = 0.0;
    ReactionWheels wheels;
    std::optional<FlightAssistDef> assist;
    detail::CraftModel model;
    std::optional<CraftControls> controls; ///< none: it fires nothing
    // How the body's mass was spread when it was made, at base_mass.
    f64 base_mass = 0.0;
    JPH::Vec3 base_inverse_inertia = JPH::Vec3::sZero();
    JPH::Quat inertia_rotation = JPH::Quat::sIdentity();
    dmat3 base_inertia{0.0}; ///< kg m^2, in the craft's axes
    f64 applied_mass = 0.0;  ///< what Jolt has now
    // What it holds, and what was last written to its plato.Craft.
    f64 fuel = 0.0;
    dvec3 wheel_momentum{0.0};
    f64 written_fuel = 0.0;
    dvec3 written_momentum{0.0};
    detail::PidState rotation;
    detail::PidState translation;
    CraftStatus status;

    /// Its mass, fuel and delta-v as they are now.
    void refresh_status() {
        status.mass = dry_mass + fuel;
        status.fuel = fuel;
        status.delta_v = model.exhaust_velocity() * std::log(status.mass / dry_mass);
        status.wheel_momentum = wheel_momentum;
        status.throttles.resize(model.thrusters().size(), 0.0);
        status.thrusts.resize(status.throttles.size());
        for (usize i = 0; i < status.thrusts.size(); ++i) {
            status.thrusts[i] = status.throttles[i] * model.thrusters()[i].thrust;
        }
    }
};

/// A simulated body, and what was last written to its entity: anything else there now
/// was changed from outside, and goes to Jolt.
struct Link {
    ecs::Entity space = ecs::null_entity;
    JPH::BodyID body;
    bool dynamic = false;
    bool moves = false; ///< dynamic or kinematic
    f64 mass = 0.0;     ///< kg, if dynamic
    dvec3 gravity{0.0}; ///< the latest step's acceleration from Pull
    u32 def_version = 0;
    u32 collider_version = 0;
    dvec3 scale{1.0};
    dvec3 position{0.0};
    dquat rotation{1.0, 0.0, 0.0, 0.0};
    dvec3 velocity{0.0};
    dvec3 angular_velocity{0.0};
    std::optional<CraftLink> craft; ///< if it is a craft
};

} // namespace

struct PhysicsWorld::Impl {
    JoltRuntime runtime; // first in, last out: everything below may hold Jolt objects
    PhysicsDesc desc;
    BroadPhaseLayers broad_phase_layers;
    ObjectVsBroadPhase object_vs_broad_phase;
    ObjectPairs object_pairs;
    JPH::TempAllocatorImplWithMallocFallback temp{16u * 1024u * 1024u}; // per step
    JPH::JobSystemSingleThreaded single_thread{JPH::cMaxPhysicsJobs};
    std::unique_ptr<JoltJobs> jolt_jobs;

    std::map<ecs::Entity, Space> spaces; ///< by frame; null: the world's
    std::map<ecs::Entity, Link> links;   ///< by entity: ordered, so the same every run
    std::map<ecs::Entity, std::string> refusals;
    std::map<std::string, assets::AssetHandle<ColliderDef>> colliders;
    std::map<std::string, assets::AssetHandle<ThrusterDef>> thruster_defs;
    std::map<std::string, assets::AssetHandle<FlightAssistDef>> assist_defs;
    u32 last_steps = 0;
    sim::Frames frames; ///< as they are this tick (sync_in)

    explicit Impl(const PhysicsDesc& d)
        : desc(d) {}

    ~Impl() {
        for (auto& [entity, link] : links) {
            remove_body(link);
        }
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    JPH::JobSystem& jolt_jobs_for(JobSystem* jobs) {
        if (jobs == nullptr) {
            return single_thread;
        }
        if (jolt_jobs == nullptr || &jolt_jobs->jobs() != jobs) {
            jolt_jobs =
                std::make_unique<JoltJobs>(*jobs, JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers);
        }
        return *jolt_jobs;
    }

    Space& space_for(ecs::Entity frame) {
        Space& space = spaces[frame];
        if (space.system == nullptr) {
            space.system = std::make_unique<JPH::PhysicsSystem>();
            space.system->Init(desc.max_bodies, 0, desc.max_bodies, desc.max_contacts,
                               broad_phase_layers, object_vs_broad_phase, object_pairs);
            space.system->SetGravity(JPH::Vec3::sZero()); // gravity is sim's (Phase 5.2)
        }
        return space;
    }

    void remove_body(Link& link) {
        if (link.body.IsInvalid()) {
            return;
        }
        const auto found = spaces.find(link.space);
        if (found != spaces.end()) {
            JPH::BodyInterface& bodies = found->second.system->GetBodyInterface();
            bodies.RemoveBody(link.body);
            bodies.DestroyBody(link.body);
            --found->second.bodies;
        }
        link.body = {};
    }

    void refuse(const ecs::Registry& registry, ecs::Entity entity, std::string reason) {
        auto& kept = refusals[entity];
        if (kept != reason) {
            PLATO_LOG_WARN("Rigid bodies: {} is not simulated: {}", describe(registry, entity),
                           reason);
            kept = std::move(reason);
        }
        if (const auto link = links.find(entity); link != links.end()) {
            remove_body(link->second);
            links.erase(link);
        }
    }

    /// Why a body cannot be simulated; empty if it can. Resolves its definitions.
    std::string check(ecs::Registry& registry, ecs::Entity entity, RigidBody& body,
                      const ColliderDef*& collider, u32& collider_version) {
        if (registry.any_of<sim::GravityAffected, sim::Coast, sim::Orbit>(entity)) {
            return "it is also moved by gravity, a coast or an orbit (plato.GravityAffected, "
                   "plato.Coast, plato.Orbit): one mover at a time";
        }
        if (registry.all_of<sim::GravitySource>(entity)) {
            return "it is also a gravity source (plato.GravitySource): rigid bodies do not "
                   "pull yet";
        }
        const ecs::Entity parent = ecs::parent_of(registry, entity);
        if (parent != ecs::null_entity && !registry.all_of<sim::ReferenceFrame>(parent)) {
            return std::format("its parent {} is not a reference frame: a rigid body moves in "
                               "its frame's space, as a child of the frame",
                               describe(registry, parent));
        }
        if (const ecs::Entity carrier = carried_by(parent); carrier != ecs::null_entity) {
            return std::format("its frame is carried round by {}, which turns: a space must "
                               "fall freely, or sit at a turning frame's origin",
                               describe(registry, carrier));
        }
        if (desc.assets == nullptr) {
            return "physics has no asset registry to find its definition in";
        }
        if (auto resolved = body.def.resolve_now(*desc.assets); !resolved) {
            return std::format("its definition '{}': {}", body.def.name, resolved.error().message);
        }
        if (auto valid = body.def->validate(); !valid) {
            return std::format("its definition '{}': {}", body.def.name, valid.error().message);
        }
        const std::string& name = body.def->collider.name;
        auto& handle = colliders[name];
        if (!handle.ready()) {
            auto loaded = desc.assets->load_now<ColliderDef>(name);
            if (!loaded) {
                colliders.erase(name);
                return std::format("its collider '{}': {}", name, loaded.error().message);
            }
            handle = std::move(*loaded);
        }
        if (auto valid = handle->validate(); !valid) {
            return std::format("its collider '{}': {}", name, valid.error().message);
        }
        collider = handle.get();
        collider_version = handle.version();
        return {};
    }

    /// A definition, loaded once and checked each time.
    template <class T>
    Result<const T*> definition(std::map<std::string, assets::AssetHandle<T>>& kept,
                                const std::string& name) {
        auto& handle = kept[name];
        if (!handle.ready()) {
            auto loaded = desc.assets->template load_now<T>(name);
            if (!loaded) {
                kept.erase(name);
                return std::unexpected(std::move(loaded.error()));
            }
            handle = std::move(*loaded);
        }
        if (auto valid = handle->validate(); !valid) {
            return std::unexpected(std::move(valid.error()));
        }
        return handle.get();
    }

    /// Why a body's plato.Craft cannot be flown; empty if it can, or it has none.
    std::string check_craft(ecs::Registry& registry, ecs::Entity entity, const RigidBody& body,
                            CraftParts& parts) {
        auto* craft = registry.try_get<Craft>(entity);
        if (craft == nullptr) {
            return {};
        }
        if (body.def->motion != "dynamic") {
            return std::format("it is a craft (plato.Craft), so it must be dynamic, not {}",
                               body.def->motion);
        }
        if (auto resolved = craft->def.resolve_now(*desc.assets); !resolved) {
            return std::format("its craft definition '{}': {}", craft->def.name,
                               resolved.error().message);
        }
        if (auto valid = craft->def->validate(); !valid) {
            return std::format("its craft definition '{}': {}", craft->def.name,
                               valid.error().message);
        }
        parts.def = craft->def.handle.get();
        for (usize i = 0; i < parts.def->thrusters.size(); ++i) {
            const std::string& name = parts.def->thrusters[i].def.name;
            const auto kind = definition(thruster_defs, name);
            if (!kind) {
                return std::format("its craft definition '{}': thrusters[{}] '{}': {}",
                                   craft->def.name, i, name, kind.error().message);
            }
            parts.kinds.push_back(*kind);
        }
        if (const std::string& name = parts.def->assist.name; !name.empty()) {
            const auto assist = definition(assist_defs, name);
            if (!assist) {
                return std::format("its flight assist '{}': {}", name, assist.error().message);
            }
            parts.assist = *assist;
        }
        return {};
    }

    /// Gives a craft's body `mass`, its inertia in proportion.
    static void set_mass(JPH::PhysicsSystem& system, Link& link, f64 mass) {
        CraftLink& craft = *link.craft;
        if (mass == craft.applied_mass) {
            return;
        }
        const JPH::BodyLockWrite lock(system.GetBodyLockInterface(), link.body);
        if (!lock.Succeeded()) {
            return;
        }
        JPH::MotionProperties& motion = *lock.GetBody().GetMotionProperties();
        motion.SetInverseMass(static_cast<float>(1.0 / mass));
        motion.SetInverseInertia(craft.base_inverse_inertia *
                                     static_cast<float>(craft.base_mass / mass),
                                 craft.inertia_rotation);
        craft.applied_mass = mass;
        link.mass = mass;
    }

    /// Brings a body's craft up to date with its plato.Craft and definitions, or takes it
    /// away if it has no plato.Craft now.
    void update_craft(ecs::Registry& registry, ecs::Entity entity, Link& link,
                      const CraftParts& parts) {
        JPH::PhysicsSystem& system = *spaces.at(link.space).system;
        auto* craft = registry.try_get<Craft>(entity);
        if (craft == nullptr) {
            if (link.craft) {
                set_mass(system, link, link.craft->base_mass);
                link.craft.reset();
            }
            return;
        }
        const CraftDef& def = *parts.def;
        const auto filled = [&](f64 fuel) { return fuel < 0.0 ? def.fuel : fuel; };
        dvec3 center_of_mass(0.0);
        {
            const JPH::BodyLockRead lock(system.GetBodyLockInterface(), link.body);
            if (!lock.Succeeded()) {
                return;
            }
            const JPH::Body& body = lock.GetBody();
            center_of_mass = from_jolt(body.GetShape()->GetCenterOfMass());
            if (!link.craft) {
                const JPH::MotionProperties& motion = *body.GetMotionProperties();
                CraftLink made;
                made.base_mass = 1.0 / static_cast<f64>(motion.GetInverseMass());
                made.base_inverse_inertia = motion.GetInverseInertiaDiagonal();
                made.inertia_rotation = motion.GetInertiaRotation();
                made.base_inertia = glm::inverse(from_jolt(motion.GetLocalSpaceInverseInertia()));
                made.applied_mass = made.base_mass;
                made.fuel = filled(craft->fuel);
                made.wheel_momentum = craft->wheel_momentum;
                link.craft = std::move(made);
            }
        }
        CraftLink& c = *link.craft;
        if (craft->fuel != c.written_fuel) { // refuelled from outside
            c.fuel = filled(craft->fuel);
        }
        if (craft->wheel_momentum != c.written_momentum) {
            c.wheel_momentum = craft->wheel_momentum;
        }
        c.fuel = std::min(c.fuel, def.fuel); // a smaller tank, after a reload
        c.dry_mass = def.dry_mass;
        c.capacity = def.fuel;
        c.wheels = def.wheels;
        c.assist = parts.assist != nullptr ? std::optional(*parts.assist) : std::nullopt;
        c.model = detail::CraftModel(def, parts.kinds, registry.get<ecs::Transform>(entity).scale,
                                     center_of_mass);
        const auto* controls = registry.try_get<CraftControls>(entity);
        c.controls = controls != nullptr ? std::optional(*controls) : std::nullopt;
        craft->fuel = c.written_fuel = c.fuel;
        craft->wheel_momentum = c.written_momentum = c.wheel_momentum;
        set_mass(system, link, c.dry_mass + c.fuel);
        c.refresh_status();
    }

    std::string create(ecs::Registry& registry, ecs::Entity entity, const RigidBody& body,
                       const ColliderDef& collider, u32 collider_version) {
        const RigidBodyDef& def = *body.def;
        const ecs::Transform& transform = registry.get<ecs::Transform>(entity);
        auto shape = make_shape(collider, def.density, transform.scale);
        if (!shape) {
            return std::format("its collider '{}': {}", def.collider.name, shape.error().message);
        }
        const JPH::EMotionType motion = motion_of(def);
        JPH::BodyCreationSettings settings(
            shape->GetPtr(), to_jolt_position(transform.position), to_jolt(transform.rotation),
            motion,
            motion == JPH::EMotionType::Static ? object_layers::still : object_layers::moving);
        const auto f = [](f64 value) { return static_cast<float>(value); };
        settings.mFriction = f(def.friction);
        settings.mRestitution = f(def.restitution);
        settings.mLinearDamping = f(def.linear_damping);
        settings.mAngularDamping = f(def.angular_damping);
        settings.mMaxLinearVelocity = f(def.max_speed);
        settings.mMaxAngularVelocity = f(def.max_spin);
        settings.mApplyGyroscopicForce = def.gyroscopic;
        settings.mAllowSleeping = def.can_sleep;
        settings.mMotionQuality = def.quality == "continuous" ? JPH::EMotionQuality::LinearCast
                                                              : JPH::EMotionQuality::Discrete;
        if (def.mass > 0.0 && motion == JPH::EMotionType::Dynamic) {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = f(def.mass);
        }
        if (motion != JPH::EMotionType::Static) {
            settings.mLinearVelocity = to_jolt(body.velocity);
            settings.mAngularVelocity = to_jolt(body.angular_velocity);
        }
        const ecs::Entity frame = ecs::parent_of(registry, entity);
        Space& space = space_for(frame);
        JPH::BodyInterface& bodies = space.system->GetBodyInterface();
        JPH::Body* made = bodies.CreateBody(settings);
        if (made == nullptr) {
            return std::format("its space is full ({} bodies)", desc.max_bodies);
        }
        bodies.AddBody(made->GetID(), motion == JPH::EMotionType::Static
                                          ? JPH::EActivation::DontActivate
                                          : JPH::EActivation::Activate);
        ++space.bodies;
        links[entity] = Link{
            .space = frame,
            .body = made->GetID(),
            .dynamic = motion == JPH::EMotionType::Dynamic,
            .moves = motion != JPH::EMotionType::Static,
            .mass = motion == JPH::EMotionType::Dynamic
                        ? 1.0 / static_cast<f64>(made->GetMotionProperties()->GetInverseMass())
                        : 0.0,
            .def_version = body.def.handle.version(),
            .collider_version = collider_version,
            .scale = transform.scale,
            .position = transform.position,
            .rotation = transform.rotation,
            .velocity = body.velocity,
            .angular_velocity = body.angular_velocity,
            .craft = std::nullopt,
        };
        refusals.erase(entity);
        return {};
    }

    /// The frame whose origin a space's falls with: its own, or the frame it sits at the
    /// origin of (a body's turning surface sits at the body's), as far up as that goes.
    /// The root for the world's space.
    [[nodiscard]] sim::FrameId bubble_of(ecs::Entity frame) const {
        const sim::FrameTree& tree = frames.tree();
        sim::FrameId id = frames.id(frame);
        while (id != sim::root_frame) {
            const sim::Motion& motion = tree.motion(id);
            if (motion.position != dvec3(0.0) || motion.velocity != dvec3(0.0)) {
                break;
            }
            id = tree.parent(id);
        }
        return id;
    }

    /// The turning frame that carries `frame`'s bubble round, if one does: then the space
    /// is not falling freely. null_entity if none.
    [[nodiscard]] ecs::Entity carried_by(ecs::Entity frame) const {
        const sim::FrameTree& tree = frames.tree();
        const sim::FrameId bubble = bubble_of(frame);
        if (bubble == sim::root_frame) {
            return ecs::null_entity;
        }
        for (sim::FrameId up = tree.parent(bubble); up != sim::root_frame; up = tree.parent(up)) {
            if (tree.motion(up).angular_velocity != dvec3(0.0)) {
                return frames.entity(up);
            }
        }
        return ecs::null_entity;
    }

    /// Each space's Pull for this tick: its bubble's sources in full, every other source's
    /// tide at its origin, and its frame's turning (ADR 0027).
    void prepare_gravity(const ecs::Registry& registry) {
        const sim::FrameTree& tree = frames.tree();
        // The sources in a fixed order, so the sums are the same every run.
        std::vector<ecs::Entity> sources;
        for (const ecs::Entity entity : registry.view<sim::GravitySource>()) {
            if (registry.get<sim::GravitySource>(entity).gm > 0.0 &&
                !registry.all_of<RigidBody>(entity)) {
                sources.push_back(entity);
            }
        }
        std::sort(sources.begin(), sources.end());
        for (auto& [frame, space] : spaces) {
            space.pull = {};
            if (space.bodies == 0 || (frame != ecs::null_entity && !registry.valid(frame))) {
                continue;
            }
            const sim::FrameId bubble = bubble_of(frame);
            const ecs::Entity bubble_entity = frames.entity(bubble);
            Pull& pull = space.pull;
            for (const ecs::Entity entity : sources) {
                const sim::GravitySource& source = registry.get<sim::GravitySource>(entity);
                const ecs::Entity in = ecs::frame_of(registry, entity);
                const dvec3 position = frames.point(
                    ecs::compute_world_transform(registry, entity).position, in, frame);
                bool inside = bubble == sim::root_frame;
                for (ecs::Entity up = entity; !inside && up != ecs::null_entity;
                     up = ecs::frame_of(registry, up)) {
                    inside = up == bubble_entity;
                }
                if (inside) {
                    pull.near.push_back(
                        {.position = position, .gm = source.gm, .radius = source.radius});
                } else if (position != dvec3(0.0)) {
                    pull.tide += tidal_tensor(position, source.gm);
                }
            }
            const sim::Motion turning = tree.relative(frames.id(frame), sim::root_frame);
            pull.spin = glm::conjugate(turning.orientation) * turning.angular_velocity;
            pull.any = !pull.near.empty() || pull.tide != dmat3(0.0) || pull.spin != dvec3(0.0);
        }
    }

    /// Each craft's thrusters and wheels, for the next step of `h`: what its controls ask
    /// for, through assist if it is on, met by the wheels and then the thrusters. Its
    /// mass for the step is the mean of its mass before and after (ADR 0028).
    void apply_craft(f64 h) {
        for (auto& [entity, link] : links) {
            if (!link.craft || !link.craft->controls) {
                continue;
            }
            CraftLink& c = *link.craft;
            const CraftControls& controls = *c.controls;
            JPH::PhysicsSystem& system = *spaces.at(link.space).system;
            JPH::BodyInterface& bodies = system.GetBodyInterface();
            const dvec3 translate = glm::clamp(controls.translate, dvec3(-1.0), dvec3(1.0));
            const dvec3 rotate = glm::clamp(controls.rotate, dvec3(-1.0), dvec3(1.0));
            if (translate == dvec3(0.0) && rotate == dvec3(0.0) && !bodies.IsActive(link.body)) {
                c.status.force = c.status.torque = dvec3(0.0); // asleep: left asleep
                c.status.wanted_force = c.status.wanted_torque = dvec3(0.0);
                std::fill(c.status.throttles.begin(), c.status.throttles.end(), 0.0);
                continue;
            }
            const dquat rotation = from_jolt(bodies.GetRotation(link.body));
            const dquat to_craft = glm::conjugate(rotation);
            const dvec3 v = to_craft * from_jolt(bodies.GetLinearVelocity(link.body));
            const dvec3 w = to_craft * from_jolt(bodies.GetAngularVelocity(link.body));
            const f64 mass = c.dry_mass + c.fuel;
            const dmat3 inertia = c.base_inertia * (mass / c.base_mass);

            dvec3 torque(0.0);
            if (c.assist && controls.assist_rotation) {
                const dvec3 alpha = detail::control(c.assist->rotation, c.rotation,
                                                    rotate * c.assist->max_rate, w, h);
                torque = inertia * alpha + glm::cross(w, inertia * w); // Euler's equations
            } else {
                c.rotation = {};
                torque = rotate * (c.model.most_torque(rotate) + c.wheels.torque);
            }
            dvec3 force(0.0);
            if (c.assist && controls.assist_translation) {
                const dvec3 a = detail::control(c.assist->translation, c.translation,
                                                translate * c.assist->max_speed, v, h);
                force = mass * (a - to_craft * link.gravity); // and hold against gravity
            } else {
                c.translation = {};
                force = translate * c.model.most_force(translate);
            }

            const dvec3 wheels = detail::wheel_torque(c.wheels, c.wheel_momentum, torque, h);
            detail::Allocation thrust;
            if (c.fuel > 0.0) {
                thrust = c.model.allocate(force, torque - wheels);
                if (thrust.flow * h > c.fuel) {
                    thrust.scale(c.fuel / (thrust.flow * h)); // runs dry part way through
                }
            } else {
                thrust.throttles.assign(c.model.thrusters().size(), 0.0);
            }
            set_mass(system, link, mass - 0.5 * thrust.flow * h);
            // The wheels' momentum turns with the craft, and what they hold after the step
            // is turned by the craft's rotation over it: Jolt turns a body exactly by its
            // spin at the end of a step. The craft takes, as torque, the change in the
            // wheels' momentum that brings, so that the two together keep their total.
            // That spin depends on the torque: a few rounds settle it.
            const dvec3 held = c.wheel_momentum - wheels * h;
            const dmat3 inverse_inertia = glm::inverse(inertia);
            const dvec3 free = thrust.torque - glm::cross(w, inertia * w);
            dvec3 from_wheels = wheels - glm::cross(w, held);
            for (int round = 0; round < 3; ++round) {
                const dvec3 next = w + h * inverse_inertia * (free + from_wheels);
                const f64 angle = glm::length(next) * h;
                const dvec3 turned =
                    angle > 0.0 ? glm::angleAxis(angle, next / glm::length(next)) * held : held;
                from_wheels = (c.wheel_momentum - turned) / h;
            }
            const dvec3 total = thrust.torque + from_wheels;
            if (thrust.force != dvec3(0.0) || total != dvec3(0.0)) {
                bodies.AddForceAndTorque(link.body, to_jolt(rotation * thrust.force),
                                         to_jolt(rotation * total), JPH::EActivation::Activate);
            }
            c.fuel = std::max(0.0, c.fuel - thrust.flow * h);
            c.wheel_momentum = held;
            c.status.force = thrust.force;
            c.status.torque = total;
            c.status.wanted_force = force;
            c.status.wanted_torque = torque;
            c.status.throttles = std::move(thrust.throttles);
            c.refresh_status();
        }
    }

    /// Gravity and the frame's turning, as forces on the awake dynamic bodies, for the
    /// next step of `h`. Sleeping bodies are left asleep.
    void apply_gravity(f64 h) {
        for (auto& [entity, link] : links) {
            if (!link.dynamic) {
                continue;
            }
            const Space& space = spaces.at(link.space);
            if (!space.pull.any) {
                continue;
            }
            JPH::BodyInterface& bodies = space.system->GetBodyInterface();
            if (!bodies.IsActive(link.body)) {
                continue;
            }
            const dvec3 x = from_jolt(bodies.GetCenterOfMassPosition(link.body));
            const dvec3 v = from_jolt(bodies.GetLinearVelocity(link.body));
            link.gravity = space.pull.kick(x, v, h) / h;
            bodies.AddForce(link.body, to_jolt(link.mass * link.gravity),
                            JPH::EActivation::DontActivate);
        }
    }

    /// Brings Jolt up to date with the entities.
    void sync_in(ecs::World& world) {
        ecs::Registry& registry = world.registry();
        frames = sim::Frames::now(registry);
        // Bodies whose entity, or its plato.RigidBody, is gone.
        for (auto it = links.begin(); it != links.end();) {
            if (!registry.valid(it->first) ||
                !registry.all_of<RigidBody, ecs::Transform>(it->first)) {
                remove_body(it->second);
                it = links.erase(it);
            } else {
                ++it;
            }
        }
        std::erase_if(refusals, [&](const auto& each) {
            return !registry.valid(each.first) || !registry.all_of<RigidBody>(each.first);
        });

        std::vector<ecs::Entity> entities;
        for (const ecs::Entity entity : registry.view<RigidBody, ecs::Transform>()) {
            entities.push_back(entity);
        }
        std::sort(entities.begin(), entities.end()); // made in the same order, every run
        for (const ecs::Entity entity : entities) {
            RigidBody& body = registry.get<RigidBody>(entity);
            const ColliderDef* collider = nullptr;
            u32 collider_version = 0;
            if (std::string reason = check(registry, entity, body, collider, collider_version);
                !reason.empty()) {
                refuse(registry, entity, std::move(reason));
                continue;
            }
            CraftParts parts;
            if (std::string reason = check_craft(registry, entity, body, parts); !reason.empty()) {
                refuse(registry, entity, std::move(reason));
                continue;
            }
            const ecs::Transform& transform = registry.get<ecs::Transform>(entity);
            auto found = links.find(entity);
            if (found != links.end()) {
                const Link& link = found->second;
                if (link.space != ecs::parent_of(registry, entity) ||
                    link.def_version != body.def.handle.version() ||
                    link.collider_version != collider_version || link.scale != transform.scale) {
                    remove_body(found->second); // made again, as it is now
                    links.erase(found);
                    found = links.end();
                }
            }
            if (found == links.end()) {
                if (std::string reason =
                        create(registry, entity, body, *collider, collider_version);
                    !reason.empty()) {
                    refuse(registry, entity, std::move(reason));
                    continue;
                }
                found = links.find(entity);
            }
            Link& link = found->second;
            JPH::BodyInterface& bodies = spaces.at(link.space).system->GetBodyInterface();
            if (transform.position != link.position || transform.rotation != link.rotation) {
                bodies.SetPositionAndRotation(
                    link.body, to_jolt_position(transform.position), to_jolt(transform.rotation),
                    link.moves ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
                link.position = transform.position;
                link.rotation = transform.rotation;
            }
            if (link.moves && (body.velocity != link.velocity ||
                               body.angular_velocity != link.angular_velocity)) {
                bodies.SetLinearAndAngularVelocity(link.body, to_jolt(body.velocity),
                                                   to_jolt(body.angular_velocity));
                bodies.ActivateBody(link.body);
                link.velocity = body.velocity;
                link.angular_velocity = body.angular_velocity;
            }
            update_craft(registry, entity, link, parts);
        }
    }

    /// Writes Jolt's positions and velocities back to the entities.
    void sync_out(ecs::World& world) {
        ecs::Registry& registry = world.registry();
        for (auto& [entity, link] : links) {
            if (!link.moves) {
                continue;
            }
            const JPH::BodyInterface& bodies = spaces.at(link.space).system->GetBodyInterface();
            JPH::RVec3 position;
            JPH::Quat rotation;
            bodies.GetPositionAndRotation(link.body, position, rotation);
            link.position = from_jolt(position);
            link.rotation = from_jolt(rotation);
            link.velocity = from_jolt(bodies.GetLinearVelocity(link.body));
            link.angular_velocity = from_jolt(bodies.GetAngularVelocity(link.body));
            ecs::Transform& transform = registry.get<ecs::Transform>(entity);
            transform.position = link.position;
            transform.rotation = link.rotation;
            RigidBody& body = registry.get<RigidBody>(entity);
            body.velocity = link.velocity;
            body.angular_velocity = link.angular_velocity;
            if (link.craft) {
                if (auto* craft = registry.try_get<Craft>(entity)) {
                    craft->fuel = link.craft->written_fuel = link.craft->fuel;
                    craft->wheel_momentum = link.craft->written_momentum =
                        link.craft->wheel_momentum;
                }
            }
        }
    }

    u32 awake() const {
        u32 count = 0;
        for (const auto& [frame, space] : spaces) {
            count += space.system->GetNumActiveBodies(JPH::EBodyType::RigidBody);
        }
        return count;
    }
};

PhysicsWorld::PhysicsWorld(const PhysicsDesc& desc)
    : impl_(std::make_unique<Impl>(desc)) {}

PhysicsWorld::~PhysicsWorld() = default;
PhysicsWorld::PhysicsWorld(PhysicsWorld&&) noexcept = default;
PhysicsWorld& PhysicsWorld::operator=(PhysicsWorld&&) noexcept = default;

void PhysicsWorld::step(ecs::World& world, f64 dt, f64 normal_dt, JobSystem* jobs) {
    Impl& impl = *impl_;
    impl.sync_in(world);
    // A long tick is taken in normal steps, never larger ones (ADR 0024).
    const bool split = normal_dt > 0.0 && dt > normal_dt;
    const u32 steps = split ? static_cast<u32>(std::max(1.0, std::round(dt / normal_dt))) : 1;
    const f64 step = split ? normal_dt : dt;
    impl.last_steps = 0;
    if (dt > 0.0) {
        impl.prepare_gravity(world.registry());
        JPH::JobSystem& jolt_jobs = impl.jolt_jobs_for(jobs);
        for (u32 i = 0; i < steps; ++i) {
            impl.apply_craft(step);
            impl.apply_gravity(step);
            for (auto& [frame, space] : impl.spaces) {
                if (space.bodies == 0) {
                    continue;
                }
                const JPH::EPhysicsUpdateError error =
                    space.system->Update(static_cast<float>(step), 1, &impl.temp, &jolt_jobs);
                if (error != JPH::EPhysicsUpdateError::None) {
                    PLATO_LOG_ERROR("Rigid bodies: a step ran out of room (Jolt error {:#x}): "
                                    "raise PhysicsDesc's limits",
                                    static_cast<u32>(error));
                }
            }
        }
        impl.last_steps = steps;
    }
    impl.sync_out(world);
}

void PhysicsWorld::sync(ecs::World& world) {
    impl_->sync_in(world);
}

PhysicsStats PhysicsWorld::stats() const {
    u32 bodies = 0;
    for (const auto& [frame, space] : impl_->spaces) {
        bodies += space.bodies;
    }
    u32 spaces = 0;
    for (const auto& [frame, space] : impl_->spaces) {
        spaces += space.bodies > 0 ? 1 : 0;
    }
    return {
        .spaces = spaces, .bodies = bodies, .awake = impl_->awake(), .steps = impl_->last_steps};
}

std::optional<MassProperties> PhysicsWorld::mass_of(ecs::Entity entity) const {
    const auto found = impl_->links.find(entity);
    if (found == impl_->links.end()) {
        return std::nullopt;
    }
    const Link& link = found->second;
    const JPH::PhysicsSystem& system = *impl_->spaces.at(link.space).system;
    const JPH::BodyLockRead lock(system.GetBodyLockInterface(), link.body);
    if (!lock.Succeeded()) {
        return std::nullopt;
    }
    const JPH::Body& body = lock.GetBody();
    MassProperties result;
    result.center_of_mass = from_jolt(body.GetCenterOfMassPosition());
    if (body.IsDynamic()) {
        const f64 inverse_mass = static_cast<f64>(body.GetMotionProperties()->GetInverseMass());
        result.mass = inverse_mass > 0.0 ? 1.0 / inverse_mass : 0.0;
        result.inertia = glm::inverse(from_jolt(body.GetInverseInertia()));
    }
    return result;
}

BodyTotals PhysicsWorld::totals(ecs::Entity frame) const {
    BodyTotals totals;
    for (const auto& [entity, link] : impl_->links) {
        if (link.space != frame || !link.dynamic) {
            continue;
        }
        const auto mass = mass_of(entity);
        if (!mass || mass->mass <= 0.0) {
            continue;
        }
        const dvec3 v = link.velocity;
        const dvec3 w = link.angular_velocity;
        const dvec3 spin = mass->inertia * w;
        totals.momentum += mass->mass * v;
        totals.angular_momentum += mass->mass * glm::cross(mass->center_of_mass, v) + spin;
        totals.kinetic_energy += 0.5 * mass->mass * glm::dot(v, v) + 0.5 * glm::dot(w, spin);
        ++totals.bodies;
    }
    return totals;
}

std::string PhysicsWorld::refusal(ecs::Entity entity) const {
    const auto found = impl_->refusals.find(entity);
    return found != impl_->refusals.end() ? found->second : std::string();
}

std::optional<dvec3> PhysicsWorld::gravity_of(ecs::Entity entity) const {
    const auto found = impl_->links.find(entity);
    if (found == impl_->links.end() || !found->second.dynamic) {
        return std::nullopt;
    }
    return found->second.gravity;
}

std::optional<CraftStatus> PhysicsWorld::craft_of(ecs::Entity entity) const {
    const auto found = impl_->links.find(entity);
    if (found == impl_->links.end() || !found->second.craft) {
        return std::nullopt;
    }
    return found->second.craft->status;
}

sim::WarpLimit PhysicsWorld::warp_limit(f64 normal_dt) const {
    const u32 awake = impl_->awake();
    if (awake == 0) {
        return {};
    }
    const f64 steps = std::max(
        1.0, std::floor(static_cast<f64>(impl_->desc.work_per_tick) / static_cast<f64>(awake)));
    return {.longest_tick = steps * normal_dt, .what = "rigid bodies"};
}

} // namespace plato::physics
