// The world's rigid bodies in Jolt: one space per reference frame, kept in step with the
// entities (ADR 0026), with gravity (ADR 0027) and craft (ADR 0028). The only file that
// sees Jolt, apart from the job adapter and the ground's shapes.
#include <plato/assets/asset_registry.hpp>
#include <plato/core/log.hpp>
#include <plato/core/time.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/key.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/physics/joints.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>
#include <plato/terrain/patch.hpp>
#include <plato/terrain/surface_library.hpp>
#include <plato/voxel/boxes.hpp>

// clang-format off
#include <Jolt/Jolt.h> // first: the other Jolt headers need what it sets up
// clang-format on

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/MotionProperties.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MutableCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_map>

#include "craft_model.hpp"
#include "ground_shape.hpp"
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

// --- Voxel shapes (ADR 0029) -------------------------------------------------------------

/// A chunk's solid voxels as one shape, and where its origin goes in the body's axes.
struct ChunkShape {
    JPH::RefConst<JPH::Shape> shape;
    JPH::Vec3 position;
};

/// The chunk's boxes (voxel::solid_boxes), each voxel `unit` metres along each axis, at
/// `density`. Nullopt if it has no solid voxel.
Result<std::optional<ChunkShape>> chunk_shape(const voxel::Chunk& chunk, ivec3 coords,
                                              const dvec3& unit, f64 density) {
    const std::vector<voxel::VoxelBox> boxes = voxel::solid_boxes(chunk);
    if (boxes.empty()) {
        return std::nullopt;
    }
    const auto box_shape = [&](const voxel::VoxelBox& box) {
        const dvec3 half = 0.5 * dvec3(box.size) * unit;
        const f64 smallest = std::min({half.x, half.y, half.z});
        auto* made =
            new JPH::BoxShapeSettings(to_jolt(half), std::min(JPH::cDefaultConvexRadius,
                                                              static_cast<float>(0.25 * smallest)));
        made->SetDensity(static_cast<float>(density));
        return made;
    };
    const auto middle = [&](const voxel::VoxelBox& box) {
        return (dvec3(box.min) + 0.5 * dvec3(box.size)) * unit;
    };
    const dvec3 corner = dvec3(voxel::chunk_origin(coords)) * unit;
    JPH::Ref<JPH::ShapeSettings> settings;
    dvec3 position = corner;
    if (boxes.size() == 1) {
        settings = box_shape(boxes.front());
        position += middle(boxes.front());
    } else {
        auto* compound = new JPH::StaticCompoundShapeSettings();
        settings = compound;
        for (const voxel::VoxelBox& box : boxes) {
            compound->AddShape(to_jolt(middle(box)), JPH::Quat::sIdentity(), box_shape(box));
        }
    }
    JPH::ShapeSettings::ShapeResult result = settings->Create();
    if (result.HasError()) {
        return fail(ErrorCode::InvalidData, "Jolt refused chunk ({}, {}, {}): {}", coords.x,
                    coords.y, coords.z, result.GetError().c_str());
    }
    return ChunkShape{.shape = result.Get(), .position = to_jolt(position)};
}

bool chunk_less(const ivec3& a, const ivec3& b) {
    return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
}

/// The chunks of `volume`, in coordinate order: the same order on every platform.
std::vector<ivec3> sorted_chunks(const voxel::VoxelVolume& volume) {
    std::vector<ivec3> chunks;
    chunks.reserve(volume.chunk_count());
    for (const auto& [chunk, entry] : volume.chunks()) {
        chunks.push_back(chunk);
    }
    std::sort(chunks.begin(), chunks.end(), chunk_less);
    return chunks;
}

// --- Impacts (ADR 0029) ------------------------------------------------------------------

/// The pairs of joined bodies that do not collide (ADR 0031). Each body's collision group
/// is its entity; Jolt asks this from its worker threads, and it is changed only between
/// steps.
class JoinedPairs final : public JPH::GroupFilter {
public:
    bool CanCollide(const JPH::CollisionGroup& one, const JPH::CollisionGroup& two) const override {
        return !pairs_.contains(ordered(one.GetGroupID(), two.GetGroupID()));
    }
    void add(u32 a, u32 b) { ++pairs_[ordered(a, b)]; }
    void remove(u32 a, u32 b) {
        const auto found = pairs_.find(ordered(a, b));
        if (found != pairs_.end() && --found->second == 0) {
            pairs_.erase(found);
        }
    }

private:
    static std::pair<u32, u32> ordered(u32 a, u32 b) { return {std::min(a, b), std::max(a, b)}; }
    std::map<std::pair<u32, u32>, u32> pairs_; ///< how many joints keep each pair apart
};

u32 group_of(ecs::Entity entity) {
    return entt::to_integral(entity);
}

u64 entity_data(ecs::Entity entity) {
    return static_cast<u64>(entt::to_integral(entity));
}

/// Set in the user data of a body that is a patch of ground (ADR 0039); the rest is the
/// ground's entity, so impacts name it.
constexpr u64 ground_bit = u64{1} << 32U;

ecs::Entity entity_of(const JPH::Body& body) {
    return static_cast<ecs::Entity>(static_cast<entt::id_type>(body.GetUserData()));
}

/// Collects the pairs of bodies that begin to touch during a step. Jolt calls it from its
/// worker threads.
class ImpactListener final : public JPH::ContactListener {
public:
    /// Nothing touches the rim of a patch of ground: its neighbour is there for that.
    JPH::ValidateResult OnContactValidate(const JPH::Body& one, const JPH::Body& two,
                                          JPH::RVec3Arg /*base*/,
                                          const JPH::CollideShapeResult& hit) override {
        const bool first = (one.GetUserData() & ground_bit) != 0;
        if (!first && (two.GetUserData() & ground_bit) == 0) {
            return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
        }
        const bool rim = first ? detail::on_rim(*one.GetShape(), hit.mSubShapeID1)
                               : detail::on_rim(*two.GetShape(), hit.mSubShapeID2);
        return rim ? JPH::ValidateResult::RejectContact : JPH::ValidateResult::AcceptContact;
    }

    void OnContactAdded(const JPH::Body& one, const JPH::Body& two,
                        const JPH::ContactManifold& manifold,
                        JPH::ContactSettings& /*settings*/) override {
        const Impact impact = measure(one, two, manifold);
        const std::lock_guard lock(mutex_);
        found_.push_back(impact);
    }

    /// The step's impacts in `frame`'s space: one per pair of bodies (its hardest), in
    /// entity order. Jolt reports a pair once for each part of their shapes that touches.
    void take(ecs::Entity frame, std::vector<Impact>& out) {
        const std::lock_guard lock(mutex_);
        const auto key = [](const Impact& i) {
            return std::pair(entt::to_integral(i.a), entt::to_integral(i.b));
        };
        // Hardest first within a pair; ties broken by place, so that the threads' order
        // does not matter.
        std::sort(found_.begin(), found_.end(), [&](const Impact& x, const Impact& y) {
            if (key(x) != key(y)) {
                return key(x) < key(y);
            }
            if (x.energy != y.energy) {
                return x.energy > y.energy;
            }
            if (x.speed != y.speed) {
                return x.speed > y.speed;
            }
            return std::tie(x.point.x, x.point.y, x.point.z) <
                   std::tie(y.point.x, y.point.y, y.point.z);
        });
        for (usize i = 0; i < found_.size(); ++i) {
            if (i == 0 || key(found_[i]) != key(found_[i - 1])) {
                Impact impact = found_[i];
                impact.frame = frame;
                out.push_back(impact);
            }
        }
        found_.clear();
    }

private:
    static Impact measure(const JPH::Body& one, const JPH::Body& two,
                          const JPH::ContactManifold& manifold) {
        JPH::Vec3 sum = JPH::Vec3::sZero();
        const JPH::uint count = manifold.mRelativeContactPointsOn1.size();
        for (JPH::uint i = 0; i < count; ++i) {
            sum += manifold.mRelativeContactPointsOn1[i] + manifold.mRelativeContactPointsOn2[i];
        }
        const JPH::RVec3 point =
            manifold.mBaseOffset +
            JPH::RVec3(count > 0 ? sum / (2.0F * static_cast<float>(count)) : sum);
        const JPH::Vec3 normal = manifold.mWorldSpaceNormal; // from one towards two
        const f64 closing = -static_cast<f64>(
            (two.GetPointVelocity(point) - one.GetPointVelocity(point)).Dot(normal));
        // How much the pair resists a push along the normal at the point: 1 / that is
        // their effective mass there.
        f64 give = 0.0;
        for (const JPH::Body* body : {&one, &two}) {
            if (!body->IsDynamic()) {
                continue;
            }
            const JPH::Vec3 r(point - body->GetCenterOfMassPosition());
            const JPH::Vec3 turn = r.Cross(normal);
            give += static_cast<f64>(body->GetMotionProperties()->GetInverseMass()) +
                    static_cast<f64>(turn.Dot(body->GetInverseInertia().Multiply3x3(turn)));
        }
        Impact impact{.a = entity_of(one),
                      .b = entity_of(two),
                      .frame = ecs::null_entity,
                      .point = from_jolt(point),
                      .normal = from_jolt(normal),
                      .speed = std::max(0.0, closing),
                      .energy = 0.0};
        if (give > 0.0) {
            impact.energy = 0.5 * impact.speed * impact.speed / give;
        }
        if (entt::to_integral(impact.b) < entt::to_integral(impact.a)) {
            std::swap(impact.a, impact.b);
            impact.normal = -impact.normal;
        }
        return impact;
    }

    std::mutex mutex_;
    std::vector<Impact> found_;
};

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
    // What is fixed to it (ADR 0031), as it was at the start of the tick.
    f64 carried_mass = 0.0;
    dmat3 carried_inertia{0.0}; ///< kg m^2, about the craft's centre of mass, in its axes

    /// Its mass, fuel and delta-v as they are now.
    void refresh_status() {
        status.mass = dry_mass + fuel;
        status.fuel = fuel;
        status.carried = carried_mass;
        status.delta_v = model.exhaust_velocity() *
                         std::log((status.mass + carried_mass) / (dry_mass + carried_mass));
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
/// The chunk a voxel body's shape was last built from.
struct VoxelPart {
    u64 revision = 0;
};

/// A voxel body's shape, and what it was built from (ADR 0029).
struct VoxelLink {
    std::shared_ptr<const voxel::VoxelVolume> volume;
    u64 revision = 0; ///< the volume's, when last brought up to date
    JPH::Ref<JPH::MutableCompoundShape> shape;
    std::vector<ivec3> order; ///< the chunk each part of the shape is, by its index
    std::unordered_map<ivec3, VoxelPart, voxel::ChunkHash> parts; ///< every chunk built
    dvec3 unit{1.0};      ///< one voxel, m along each axis (voxel size and scale)
    f64 density = 1000.0; ///< kg/m^3
};

/// What a body has of the ground near it (ADR 0039).
struct GroundLink {
    ecs::Entity ground = ecs::null_entity; ///< whose patches these are; null: none
    std::vector<u64> patches;              ///< packed keys
    /// While its centre of mass stays within `free` metres of the way from `from` to
    /// `from + ahead`, those will do. Negative: look now.
    dvec3 from{0.0};
    dvec3 ahead{0.0};
    f64 free = -1.0;

    /// How far a place is from that way, m.
    [[nodiscard]] f64 outside(const dvec3& x) const {
        const dvec3 d = x - from;
        const f64 length2 = glm::dot(ahead, ahead);
        const f64 t = length2 > 0.0 ? std::clamp(glm::dot(d, ahead) / length2, 0.0, 1.0) : 0.0;
        return glm::length(d - t * ahead);
    }
};

struct Link {
    ecs::Entity space = ecs::null_entity;
    JPH::BodyID body;
    bool dynamic = false;
    bool moves = false;      ///< dynamic or kinematic
    bool continuous = false; ///< swept through its steps, by its definition
    bool swept = false;      ///< and as it is now: near the ground too (ADR 0039)
    f64 mass = 0.0;          ///< kg, if dynamic
    dvec3 gravity{0.0};      ///< the latest step's acceleration from Pull
    u32 def_version = 0;
    u32 collider_version = 0;
    dvec3 scale{1.0};
    dvec3 position{0.0};
    dquat rotation{1.0, 0.0, 0.0, 0.0};
    dvec3 velocity{0.0};
    dvec3 angular_velocity{0.0};
    std::optional<CraftLink> craft;  ///< if it is a craft
    std::optional<VoxelLink> voxels; ///< if it is a voxel body
    GroundLink ground;
};

/// One patch of ground: a static body, there while bodies need it.
struct GroundPatch {
    terrain::PatchKey key;
    JPH::BodyID body; ///< invalid: not made yet
    u32 users = 0;    ///< bodies whose GroundLink has it
};

/// A plato.GroundCollider as physics keeps it (ADR 0039).
struct Ground {
    std::string name; ///< of its terrain
    u32 version = 0;  ///< of its definition
    std::shared_ptr<const terrain::Surface> surface;
    u32 level = 0; ///< its patches'
    ecs::Entity space = ecs::null_entity;
    dvec3 position{0.0}; ///< the planet's centre and axes, in the space
    dquat rotation{1.0, 0.0, 0.0, 0.0};
    f64 friction = 0.8;
    f64 restitution = 0.0;
    std::map<u64, GroundPatch> patches; ///< by packed key: made in the same order, every run

    /// m from the centre: nothing is higher.
    [[nodiscard]] f64 top() const { return surface->def().radius + surface->highest(); }

    /// A place over (or under) the ground, in the space.
    struct Over {
        dvec3 up{0.0, 1.0, 0.0};
        f64 altitude = 0.0;
    };
    [[nodiscard]] Over over(const dvec3& place) const {
        const dvec3 out = place - position;
        const f64 distance = glm::length(out);
        const dvec3 up = distance > 0.0 ? out / distance : dvec3(0.0, 1.0, 0.0);
        return {.up = up,
                .altitude = distance - surface->def().radius -
                            surface->height(glm::conjugate(rotation) * up)};
    }
};

/// A joint as physics keeps it (ADR 0031).
struct JointLink {
    ecs::Entity space = ecs::null_entity;
    ecs::Entity a = ecs::null_entity;
    ecs::Entity b = ecs::null_entity; ///< null: the frame
    JPH::BodyID body_a;
    JPH::BodyID body_b; ///< invalid: the frame
    JPH::Ref<JPH::TwoBodyConstraint> constraint;
    Joint made_from;    ///< the plato.Joint it was made from: made again if that changes
    bool apart = false; ///< its bodies are kept from colliding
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
    ImpactListener impact_listener; // before the spaces, which call it
    std::vector<Impact> impacts;    ///< the latest tick's

    std::map<ecs::Entity, Space> spaces;     ///< by frame; null: the world's
    std::map<ecs::Entity, Link> links;       ///< by entity: ordered, so the same every run
    std::map<ecs::Entity, JointLink> joints; ///< by joint entity
    std::map<ecs::Entity, std::string> joint_refusals;
    std::set<ecs::Entity> joints_waiting;
    std::vector<JointBroken> broken; ///< the latest tick's
    JPH::Ref<JoinedPairs> joined_pairs = new JoinedPairs;
    std::map<ecs::Entity, std::string> refusals;
    std::set<ecs::Entity> waiting; ///< refused for something expected (quietly)
    std::map<std::string, assets::AssetHandle<ColliderDef>> colliders;
    std::map<std::string, assets::AssetHandle<ThrusterDef>> thruster_defs;
    std::map<std::string, assets::AssetHandle<FlightAssistDef>> assist_defs;
    /// Voxel bodies found to have no solid voxel, and the volume's revision then: not
    /// built again until it changes.
    std::map<ecs::Entity, std::pair<const voxel::VoxelVolume*, u64>> empty_voxels;
    std::map<ecs::Entity, Ground> grounds; ///< by entity
    std::map<ecs::Entity, std::string> ground_refusals;
    terrain::SurfaceLibrary own_surfaces; ///< unless PhysicsDesc gives one
    u32 ground_made = 0;                  ///< the latest tick's
    f64 ground_ms = 0.0;                  ///< likewise
    u32 dug_out = 0;
    u32 last_steps = 0;
    sim::Frames frames; ///< as they are this tick (sync_in)

    explicit Impl(const PhysicsDesc& d)
        : desc(d) {}

    ~Impl() {
        for (auto& [entity, joint] : joints) {
            remove_joint(joint);
        }
        joints.clear();
        for (auto& [entity, link] : links) {
            remove_body(link);
        }
        for (auto& [entity, ground] : grounds) {
            clear_patches(ground);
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
            space.system->SetContactListener(&impact_listener);
        }
        return space;
    }

    void remove_joint(JointLink& joint) {
        if (joint.constraint == nullptr) {
            return;
        }
        if (const auto found = spaces.find(joint.space); found != spaces.end()) {
            found->second.system->RemoveConstraint(joint.constraint);
        }
        if (joint.apart) {
            joined_pairs->remove(group_of(joint.a), group_of(joint.b));
        }
        joint.constraint = nullptr;
    }

    void remove_body(Link& link) {
        if (link.body.IsInvalid()) {
            return;
        }
        leave_ground(link);
        // Its joints first: Jolt's hold the body. They are made again with it.
        for (auto it = joints.begin(); it != joints.end();) {
            if (it->second.space == link.space &&
                (it->second.body_a == link.body || it->second.body_b == link.body)) {
                remove_joint(it->second);
                it = joints.erase(it);
            } else {
                ++it;
            }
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

    /// Stops simulating a body, for `reason`. A quiet reason is a wait for something
    /// expected (voxels being generated): not worth a warning.
    void refuse(const ecs::Registry& registry, ecs::Entity entity, std::string reason,
                bool quiet = false) {
        auto& kept = refusals[entity];
        if (kept != reason) {
            if (quiet) {
                PLATO_LOG_DEBUG("Rigid bodies: {} is not simulated yet: {}",
                                describe(registry, entity), reason);
            } else {
                PLATO_LOG_WARN("Rigid bodies: {} is not simulated: {}", describe(registry, entity),
                               reason);
            }
            kept = std::move(reason);
        }
        if (quiet) {
            waiting.insert(entity);
        } else {
            waiting.erase(entity);
        }
        if (const auto link = links.find(entity); link != links.end()) {
            remove_body(link->second);
            links.erase(link);
        }
    }

    /// Why a body cannot be simulated; empty if it can. Resolves its definitions. A
    /// voxel body gives its voxels and no collider; `quiet` is set for a body waiting for
    /// its voxels.
    std::string check(ecs::Registry& registry, ecs::Entity entity, RigidBody& body,
                      const ColliderDef*& collider, u32& collider_version,
                      const VoxelCollider*& voxels, bool& quiet) {
        if (const auto* rails = registry.try_get<sim::RailSwitch>(entity); rails != nullptr) {
            // On rails far from the action, physics near it (ADR 0030).
            if (registry.all_of<sim::GravityAffected>(entity)) {
                return "it is also moved by gravity (plato.GravityAffected): one mover at a "
                       "time";
            }
            if (!registry.any_of<sim::Coast, sim::Orbit>(entity)) {
                return "it has a plato.RailSwitch but no rails to go back on: give it a "
                       "plato.Coast or a plato.Orbit";
            }
            if (!rails->off_rails) {
                quiet = true;
                return "it is on its rails (plato.RailSwitch): far from every plato.Focus";
            }
        } else if (registry.any_of<sim::GravityAffected, sim::Coast, sim::Orbit>(entity)) {
            return "it is also moved by gravity, a coast or an orbit (plato.GravityAffected, "
                   "plato.Coast, plato.Orbit): one mover at a time; a plato.RailSwitch lets "
                   "a coast or an orbit hand it over";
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
        if (const auto* found = registry.try_get<VoxelCollider>(entity);
            found != nullptr && found->volume != nullptr) {
            if (body.def->motion == "dynamic" && body.def->mass != 0.0) {
                return std::format("it is voxels (plato.VoxelCollider), which weigh themselves: "
                                   "its definition '{}' must leave mass 0, not {}",
                                   body.def.name, body.def->mass);
            }
            if (registry.all_of<Craft>(entity)) {
                return "it is voxels (plato.VoxelCollider): a voxel body cannot be a craft "
                       "(plato.Craft)";
            }
            if (const auto empty = empty_voxels.find(entity);
                empty != empty_voxels.end() &&
                empty->second == std::pair(found->volume.get(), found->volume->revision())) {
                return "it has no solid voxels";
            }
            empty_voxels.erase(entity);
            voxels = found;
            return {};
        }
        const std::string& name = body.def->collider.name;
        if (name.empty()) {
            quiet = true;
            return std::format("its definition '{}' names no collider, and it has no voxels "
                               "(plato.VoxelCollider) yet",
                               body.def.name);
        }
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

    /// A voxel body's shape: a part for each chunk with solid voxels (ADR 0029). No
    /// shape at all if it has none.
    static Result<VoxelLink> build_voxels(std::shared_ptr<const voxel::VoxelVolume> volume,
                                          f64 density, const dvec3& scale) {
        VoxelLink link;
        link.volume = std::move(volume);
        link.revision = link.volume->revision();
        link.unit = link.volume->voxel_size() * scale;
        link.density = density;
        const JPH::Ref<JPH::MutableCompoundShapeSettings> settings =
            new JPH::MutableCompoundShapeSettings();
        for (const ivec3 chunk : sorted_chunks(*link.volume)) {
            const auto* entry = link.volume->find(chunk);
            auto made = chunk_shape(entry->chunk, chunk, link.unit, density);
            if (!made) {
                return std::unexpected(std::move(made.error()));
            }
            link.parts[chunk] = {.revision = entry->revision};
            if (*made) {
                settings->AddShape((*made)->position, JPH::Quat::sIdentity(),
                                   (*made)->shape.GetPtr());
                link.order.push_back(chunk);
            }
        }
        if (link.order.empty()) {
            return link;
        }
        JPH::ShapeSettings::ShapeResult result = settings->Create();
        if (result.HasError()) {
            return fail(ErrorCode::InvalidData, "Jolt refused the voxels: {}",
                        result.GetError().c_str());
        }
        link.shape = static_cast<JPH::MutableCompoundShape*>(result.Get().GetPtr());
        return link;
    }

    /// Builds again the chunks of a voxel body edited since it was last brought up to
    /// date, and wakes the bodies about them. Why it cannot go on, if it cannot (it has
    /// no solid voxel left); empty if it can.
    std::string update_voxels(Link& link) {
        VoxelLink& v = *link.voxels;
        const voxel::VoxelVolume& volume = *v.volume;
        if (volume.revision() == v.revision) {
            return {};
        }
        v.revision = volume.revision();
        std::vector<ivec3> stale;
        for (const auto& [chunk, entry] : volume.chunks()) {
            const auto part = v.parts.find(chunk);
            if (part == v.parts.end() || part->second.revision != entry.revision) {
                stale.push_back(chunk);
            }
        }
        for (const auto& [chunk, part] : v.parts) {
            if (volume.find(chunk) == nullptr) {
                stale.push_back(chunk); // removed (prune, clear)
            }
        }
        if (stale.empty()) {
            return {};
        }
        std::sort(stale.begin(), stale.end(), chunk_less);
        link.ground.free = -1.0; // it may reach farther now
        const JPH::Vec3 previous_center = v.shape->GetCenterOfMass();
        dvec3 low(std::numeric_limits<f64>::infinity());
        dvec3 high(-std::numeric_limits<f64>::infinity());
        for (const ivec3 chunk : stale) {
            if (const auto at = std::find(v.order.begin(), v.order.end(), chunk);
                at != v.order.end()) {
                v.shape->RemoveShape(static_cast<JPH::uint>(at - v.order.begin()));
                v.order.erase(at);
            }
            const dvec3 corner = dvec3(voxel::chunk_origin(chunk)) * v.unit;
            low = glm::min(low, corner);
            high = glm::max(high, corner + dvec3(voxel::chunk_size) * v.unit);
            const auto* entry = volume.find(chunk);
            if (entry == nullptr) {
                v.parts.erase(chunk);
                continue;
            }
            auto made = chunk_shape(entry->chunk, chunk, v.unit, v.density);
            if (!made) {
                return std::format("its voxels: {}", made.error().message);
            }
            v.parts[chunk] = {.revision = entry->revision};
            if (*made) {
                v.shape->AddShape((*made)->position, JPH::Quat::sIdentity(),
                                  (*made)->shape.GetPtr());
                v.order.push_back(chunk);
            }
        }
        if (v.order.empty()) {
            return "it has no solid voxels";
        }
        JPH::BodyInterface& bodies = spaces.at(link.space).system->GetBodyInterface();
        if (link.dynamic) {
            // Lighter, its centre of mass elsewhere: the body stays where it is.
            v.shape->AdjustCenterOfMass();
            bodies.NotifyShapeChanged(link.body, previous_center, true, JPH::EActivation::Activate);
            const JPH::BodyLockRead lock(spaces.at(link.space).system->GetBodyLockInterface(),
                                         link.body);
            if (lock.Succeeded()) {
                link.mass =
                    1.0 / static_cast<f64>(lock.GetBody().GetMotionProperties()->GetInverseMass());
            }
        } else {
            bodies.NotifyShapeChanged(link.body, previous_center, false,
                                      JPH::EActivation::DontActivate);
        }
        // What rested on the old voxels, or was held up by them, moves again.
        JPH::RVec3 position;
        JPH::Quat rotation;
        bodies.GetPositionAndRotation(link.body, position, rotation);
        JPH::AABox around;
        for (int corner = 0; corner < 8; ++corner) {
            const dvec3 local((corner & 1) != 0 ? high.x : low.x,
                              (corner & 2) != 0 ? high.y : low.y,
                              (corner & 4) != 0 ? high.z : low.z);
            around.Encapsulate(JPH::Vec3(position + rotation * to_jolt(local)));
        }
        around.ExpandBy(JPH::Vec3::sReplicate(0.1F));
        bodies.ActivateBodiesInAABox(around, JPH::BroadPhaseLayerFilter(),
                                     JPH::ObjectLayerFilter());
        return {};
    }

    std::string create(ecs::Registry& registry, ecs::Entity entity, const RigidBody& body,
                       const ColliderDef* collider, u32 collider_version,
                       const VoxelCollider* voxels) {
        const RigidBodyDef& def = *body.def;
        const ecs::Transform& transform = registry.get<ecs::Transform>(entity);
        JPH::RefConst<JPH::Shape> shape;
        std::optional<VoxelLink> voxel_link;
        if (voxels != nullptr) {
            auto built = build_voxels(voxels->volume, def.density, transform.scale);
            if (!built) {
                return std::format("its voxels: {}", built.error().message);
            }
            if (built->order.empty()) {
                empty_voxels[entity] = {voxels->volume.get(), voxels->volume->revision()};
                return "it has no solid voxels";
            }
            shape = built->shape.GetPtr();
            voxel_link = std::move(*built);
        } else {
            auto made = make_shape(*collider, def.density, transform.scale);
            if (!made) {
                return std::format("its collider '{}': {}", def.collider.name,
                                   made.error().message);
            }
            shape = *made;
        }
        const JPH::EMotionType motion = motion_of(def);
        JPH::BodyCreationSettings settings(
            shape.GetPtr(), to_jolt_position(transform.position), to_jolt(transform.rotation),
            motion,
            motion == JPH::EMotionType::Static ? object_layers::still : object_layers::moving);
        settings.mUserData = entity_data(entity); // for the impacts
        settings.mCollisionGroup = JPH::CollisionGroup(joined_pairs, group_of(entity), 0);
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
        if (def.mass > 0.0 && motion == JPH::EMotionType::Dynamic && voxels == nullptr) {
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
            .continuous = def.quality == "continuous",
            .swept = def.quality == "continuous",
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
            .voxels = std::move(voxel_link),
            .ground = {},
        };
        refusals.erase(entity);
        waiting.erase(entity);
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
            const f64 own = c.dry_mass + c.fuel;
            // The assist moves what is fixed to the craft too (ADR 0031).
            const f64 mass = own + c.carried_mass;
            const dmat3 inertia = c.base_inertia * (own / c.base_mass) + c.carried_inertia;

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
            set_mass(system, link, own - 0.5 * thrust.flow * h);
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
    /// A body's mass properties now, in its frame.
    [[nodiscard]] std::optional<MassProperties> properties(const Link& link) const {
        const JPH::PhysicsSystem& system = *spaces.at(link.space).system;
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

    // --- Joints (ADR 0031) ---------------------------------------------------------------

    /// Stops simulating a joint, for `reason`; `quiet` for a wait (a body not made yet).
    void refuse_joint(const ecs::Registry& registry, ecs::Entity entity, std::string reason,
                      bool quiet = false) {
        auto& kept = joint_refusals[entity];
        if (kept != reason) {
            if (quiet) {
                PLATO_LOG_DEBUG("Joints: {} is not simulated yet: {}", describe(registry, entity),
                                reason);
            } else {
                PLATO_LOG_WARN("Joints: {} is not simulated: {}", describe(registry, entity),
                               reason);
            }
            kept = std::move(reason);
        }
        if (quiet) {
            joints_waiting.insert(entity);
        } else {
            joints_waiting.erase(entity);
        }
        if (const auto found = joints.find(entity); found != joints.end()) {
            remove_joint(found->second);
            joints.erase(found);
        }
    }

    /// Makes a joint between `a` and `b` (null: the frame), as `joint` says; an empty
    /// string, or why not. Records its pose in `joint` the first time.
    std::string make_joint(ecs::Entity entity, Joint& joint, ecs::Entity a, ecs::Entity b) {
        const Link& one = links.at(a);
        const Link* two = b != ecs::null_entity ? &links.at(b) : nullptr;
        const dvec3 pa = one.position;
        const dquat ra = one.rotation;
        const dvec3 pb = two != nullptr ? two->position : dvec3(0.0);
        const dquat rb = two != nullptr ? two->rotation : dquat(1.0, 0.0, 0.0, 0.0);
        if (!joint.placed) {
            joint.b_position = glm::conjugate(ra) * (pb - pa);
            joint.b_rotation = glm::normalize(glm::conjugate(ra) * rb);
            joint.placed = true;
        }
        // Where b should be on a, and how a point or direction there is placed on b as it
        // is now: Jolt reads b's half of the settings in b's axes as they are now.
        const dvec3 held_at = pa + ra * joint.b_position;
        const dquat held_turn = glm::normalize(ra * joint.b_rotation);
        const dquat onto_b = rb * glm::conjugate(held_turn);
        const auto point_on_b = [&](const dvec3& x) { return pb + onto_b * (x - held_at); };
        const auto f = [](f64 value) { return static_cast<float>(value); };

        JPH::Ref<JPH::TwoBodyConstraintSettings> settings;
        if (joint.kind == "fixed") {
            auto* fixed = new JPH::FixedConstraintSettings;
            fixed->mSpace = JPH::EConstraintSpace::WorldSpace;
            fixed->mPoint1 = to_jolt_position(held_at);
            fixed->mAxisX1 = to_jolt(held_turn * dvec3(1, 0, 0));
            fixed->mAxisY1 = to_jolt(held_turn * dvec3(0, 1, 0));
            fixed->mPoint2 = to_jolt_position(pb);
            fixed->mAxisX2 = to_jolt(rb * dvec3(1, 0, 0));
            fixed->mAxisY2 = to_jolt(rb * dvec3(0, 1, 0));
            settings = fixed;
        } else if (joint.kind == "hinge") {
            const dvec3 axis = ra * glm::normalize(joint.axis);
            const dvec3 other = std::abs(axis.x) < 0.9 ? dvec3(1, 0, 0) : dvec3(0, 1, 0);
            const dvec3 normal = glm::normalize(glm::cross(axis, other));
            const dvec3 point = pa + ra * joint.anchor_a;
            auto* hinge = new JPH::HingeConstraintSettings;
            hinge->mSpace = JPH::EConstraintSpace::WorldSpace;
            hinge->mPoint1 = to_jolt_position(point);
            hinge->mHingeAxis1 = to_jolt(axis);
            hinge->mNormalAxis1 = to_jolt(normal);
            hinge->mPoint2 = to_jolt_position(point_on_b(point));
            hinge->mHingeAxis2 = to_jolt(onto_b * axis);
            hinge->mNormalAxis2 = to_jolt(onto_b * normal);
            hinge->mLimitsMin = f(joint.min_angle);
            hinge->mLimitsMax = f(joint.max_angle);
            hinge->mLimitsSpringSettings.mFrequency = f(joint.stiffness);
            hinge->mLimitsSpringSettings.mDamping = f(joint.damping);
            settings = hinge;
        } else if (joint.kind == "point") {
            const dvec3 point = pa + ra * joint.anchor_a;
            auto* ball = new JPH::PointConstraintSettings;
            ball->mSpace = JPH::EConstraintSpace::WorldSpace;
            ball->mPoint1 = to_jolt_position(point);
            ball->mPoint2 = to_jolt_position(point_on_b(point));
            settings = ball;
        } else { // distance
            const dvec3 end_a = pa + ra * joint.anchor_a;
            const dvec3 end_b = pb + rb * joint.anchor_b;
            if (joint.max_length <= 0.0) {
                joint.max_length = std::max(glm::length(end_b - end_a), joint.min_length);
            }
            auto* tether = new JPH::DistanceConstraintSettings;
            tether->mSpace = JPH::EConstraintSpace::WorldSpace;
            tether->mPoint1 = to_jolt_position(end_a);
            tether->mPoint2 = to_jolt_position(end_b);
            tether->mMinDistance = f(joint.min_length);
            tether->mMaxDistance = f(joint.max_length);
            tether->mLimitsSpringSettings.mFrequency = f(joint.stiffness);
            tether->mLimitsSpringSettings.mDamping = f(joint.damping);
            settings = tether;
        }

        Space& space = spaces.at(one.space);
        JPH::BodyInterface& bodies = space.system->GetBodyInterface();
        JPH::TwoBodyConstraint* made = bodies.CreateConstraint(
            settings.GetPtr(), one.body, two != nullptr ? two->body : JPH::BodyID());
        if (made == nullptr) {
            return "Jolt could not make it";
        }
        JointLink link{.space = one.space,
                       .a = a,
                       .b = b,
                       .body_a = one.body,
                       .body_b = two != nullptr ? two->body : JPH::BodyID(),
                       .constraint = made,
                       .made_from = joint,
                       .apart = !joint.collide && two != nullptr};
        space.system->AddConstraint(made);
        bodies.ActivateConstraint(made);
        if (link.apart) {
            joined_pairs->add(group_of(a), group_of(b));
        }
        joints[entity] = std::move(link);
        joint_refusals.erase(entity);
        joints_waiting.erase(entity);
        return {};
    }

    /// Makes, keeps or removes each plato.Joint's joint, after the bodies are up to date.
    void sync_joints(ecs::Registry& registry) {
        for (auto it = joints.begin(); it != joints.end();) {
            if (!registry.valid(it->first) || !registry.all_of<Joint>(it->first)) {
                remove_joint(it->second);
                it = joints.erase(it);
            } else {
                ++it;
            }
        }
        std::erase_if(joint_refusals, [&](const auto& each) {
            return !registry.valid(each.first) || !registry.all_of<Joint>(each.first);
        });
        std::erase_if(joints_waiting,
                      [&](ecs::Entity each) { return !joint_refusals.contains(each); });

        std::map<std::string, ecs::KeyLookup, std::less<>> keys;
        for (auto [entity, key] : registry.view<ecs::Key>().each()) {
            ecs::KeyLookup& found = keys[key.value];
            if (found.entity == ecs::null_entity) {
                found.entity = entity;
            } else {
                found.duplicate = true;
                found.entity = std::min(found.entity, entity);
            }
        }
        std::vector<ecs::Entity> entities;
        for (const ecs::Entity entity : registry.view<Joint>()) {
            entities.push_back(entity);
        }
        std::sort(entities.begin(), entities.end()); // made in the same order, every run
        for (const ecs::Entity entity : entities) {
            Joint& joint = registry.get<Joint>(entity);
            if (auto valid = joint.validate(); !valid) {
                refuse_joint(registry, entity, valid.error().message);
                continue;
            }
            if (joint.broken) {
                refuse_joint(registry, entity, "it is broken", true);
                joints_waiting.erase(entity); // it will not pass
                continue;
            }
            bool quiet = false;
            const auto body = [&](const std::string& key, ecs::Entity& out) -> std::string {
                const auto found = keys.find(key);
                if (found == keys.end()) {
                    quiet = true;
                    return std::format("no entity has the key '{}'", key);
                }
                if (found->second.duplicate) {
                    return std::format("more than one entity has the key '{}'", key);
                }
                if (!links.contains(found->second.entity)) {
                    quiet = true;
                    return std::format("'{}' is not a simulated rigid body (yet)", key);
                }
                out = found->second.entity;
                return {};
            };
            ecs::Entity a = ecs::null_entity;
            ecs::Entity b = ecs::null_entity;
            std::string reason = body(joint.a, a);
            if (reason.empty() && !joint.b.empty()) {
                reason = body(joint.b, b);
            }
            if (reason.empty() && b != ecs::null_entity) {
                if (links.at(a).space != links.at(b).space) {
                    reason = "its bodies are in different frames: a joint holds two bodies in "
                             "one space";
                } else if (!links.at(a).dynamic && !links.at(b).dynamic) {
                    reason = "neither body is dynamic";
                }
            } else if (reason.empty() && !links.at(a).dynamic) {
                reason = "it holds a body that is not dynamic to its frame";
            }
            if (!reason.empty()) {
                refuse_joint(registry, entity, std::move(reason), quiet);
                continue;
            }
            if (const auto found = joints.find(entity); found != joints.end()) {
                const JointLink& kept = found->second;
                if (kept.a == a && kept.b == b && kept.body_a == links.at(a).body &&
                    (b == ecs::null_entity || kept.body_b == links.at(b).body) &&
                    kept.made_from == joint) {
                    continue;
                }
                remove_joint(found->second); // made again, as it is now
                joints.erase(found);
            }
            if (std::string failed = make_joint(entity, joint, a, b); !failed.empty()) {
                refuse_joint(registry, entity, std::move(failed));
            }
        }
    }

    /// The force and torque each joint in `frame`'s space carried over the step just
    /// taken (`h`): those over what they take break.
    void break_joints(ecs::Entity frame, f64 h) {
        for (auto it = joints.begin(); it != joints.end();) {
            JointLink& joint = it->second;
            const Joint& def = joint.made_from;
            if (joint.space != frame || (def.break_force <= 0.0 && def.break_torque <= 0.0)) {
                ++it;
                continue;
            }
            f64 impulse = 0.0;
            f64 angular = 0.0;
            JPH::Vec3 linear = JPH::Vec3::sZero();  ///< what it gave b (and took from a)
            JPH::Vec3 turning = JPH::Vec3::sZero(); ///< likewise, as angular impulse
            JPH::TwoBodyConstraint* constraint = joint.constraint.GetPtr();
            if (def.kind == "fixed") {
                const auto* fixed = static_cast<JPH::FixedConstraint*>(constraint);
                linear = fixed->GetTotalLambdaPosition();
                turning = fixed->GetTotalLambdaRotation();
                impulse = static_cast<f64>(linear.Length());
                angular = static_cast<f64>(turning.Length());
            } else if (def.kind == "hinge") {
                const auto* hinge = static_cast<JPH::HingeConstraint*>(constraint);
                linear = hinge->GetTotalLambdaPosition();
                impulse = static_cast<f64>(linear.Length());
                const auto turn = hinge->GetTotalLambdaRotation();
                const auto stop = static_cast<f64>(hinge->GetTotalLambdaRotationLimits());
                angular =
                    std::sqrt(static_cast<f64>(turn[0]) * static_cast<f64>(turn[0]) +
                              static_cast<f64>(turn[1]) * static_cast<f64>(turn[1]) + stop * stop);
            } else if (def.kind == "point") {
                const auto* ball = static_cast<JPH::PointConstraint*>(constraint);
                linear = ball->GetTotalLambdaPosition();
                impulse = static_cast<f64>(linear.Length());
            } else {
                const auto* tether = static_cast<JPH::DistanceConstraint*>(constraint);
                const f64 lambda = static_cast<f64>(tether->GetTotalLambdaPosition());
                impulse = std::abs(lambda);
                linear = along_tether(joint) * static_cast<float>(lambda);
            }
            const f64 force = impulse / h;
            const f64 torque = angular / h;
            const bool over_force = def.break_force > 0.0 && force > def.break_force;
            const bool over_torque = def.break_torque > 0.0 && torque > def.break_torque;
            if (over_force || over_torque) {
                // It gave way during the step: it carried only what it takes. The rest of
                // what the step put through it is given back.
                f64 carried = 1.0;
                if (over_force) {
                    carried = std::min(carried, def.break_force / force);
                }
                if (over_torque) {
                    carried = std::min(carried, def.break_torque / torque);
                }
                give_back(joint, linear, turning, static_cast<float>(1.0 - carried));
                broken.push_back({.joint = it->first,
                                  .a = joint.a,
                                  .b = joint.b,
                                  .force = force,
                                  .torque = torque});
                remove_joint(joint);
                it = joints.erase(it);
            } else {
                ++it;
            }
        }
    }

    /// Where a joint's constraint sits on each body, in its space.
    [[nodiscard]] std::pair<JPH::RVec3, JPH::RVec3> joint_points(const JointLink& joint) const {
        const JPH::BodyInterface& bodies = spaces.at(joint.space).system->GetBodyInterface();
        const JPH::TwoBodyConstraint& constraint = *joint.constraint;
        const JPH::RVec3 one = bodies.GetCenterOfMassTransform(joint.body_a) *
                               constraint.GetConstraintToBody1Matrix().GetTranslation();
        const JPH::RVec3 two =
            joint.body_b.IsInvalid()
                ? JPH::RVec3(constraint.GetConstraintToBody2Matrix().GetTranslation())
                : bodies.GetCenterOfMassTransform(joint.body_b) *
                      constraint.GetConstraintToBody2Matrix().GetTranslation();
        return {one, two};
    }

    /// A tether's direction, from a's end towards b's.
    [[nodiscard]] JPH::Vec3 along_tether(const JointLink& joint) const {
        const auto [one, two] = joint_points(joint);
        const JPH::Vec3 between(two - one);
        return between.LengthSq() > 0.0F ? between.Normalized() : JPH::Vec3::sZero();
    }

    /// Takes back `share` of what a joint gave its bodies over the step (Jolt gives b +l
    /// and a -l, at its points; likewise the angular impulse).
    void give_back(const JointLink& joint, JPH::Vec3 linear, JPH::Vec3 turning, float share) {
        if (share <= 0.0F) {
            return;
        }
        JPH::BodyInterface& bodies = spaces.at(joint.space).system->GetBodyInterface();
        const auto [one, two] = joint_points(joint);
        const bool tether = joint.made_from.kind == "distance";
        bodies.AddImpulse(joint.body_a, linear * share, tether ? two : one);
        bodies.AddAngularImpulse(joint.body_a, turning * share);
        if (!joint.body_b.IsInvalid()) {
            bodies.AddImpulse(joint.body_b, -linear * share, two);
            bodies.AddAngularImpulse(joint.body_b, -turning * share);
        }
    }

    /// What each craft carries: the dynamic bodies fixed to it, directly or through others,
    /// as they are now.
    void carry() {
        std::map<ecs::Entity, std::vector<ecs::Entity>> fixed;
        for (const auto& [entity, joint] : joints) {
            if (joint.made_from.kind == "fixed" && joint.b != ecs::null_entity &&
                links.at(joint.a).dynamic && links.at(joint.b).dynamic) {
                fixed[joint.a].push_back(joint.b);
                fixed[joint.b].push_back(joint.a);
            }
        }
        for (auto& [entity, link] : links) {
            if (!link.craft) {
                continue;
            }
            CraftLink& craft = *link.craft;
            craft.carried_mass = 0.0;
            craft.carried_inertia = dmat3(0.0);
            if (!fixed.contains(entity)) {
                continue;
            }
            const auto own = properties(link);
            if (!own) {
                continue;
            }
            const dmat3 to_craft = glm::mat3_cast(glm::conjugate(link.rotation));
            std::set<ecs::Entity> seen{entity};
            std::vector<ecs::Entity> next{entity};
            while (!next.empty()) {
                const ecs::Entity at = next.back();
                next.pop_back();
                for (const ecs::Entity other : fixed[at]) {
                    if (!seen.insert(other).second) {
                        continue;
                    }
                    next.push_back(other);
                    const auto part = properties(links.at(other));
                    if (!part || part->mass <= 0.0) {
                        continue;
                    }
                    // Its inertia about the craft's centre of mass, in the craft's axes.
                    const dvec3 d = to_craft * (part->center_of_mass - own->center_of_mass);
                    craft.carried_mass += part->mass;
                    craft.carried_inertia +=
                        to_craft * part->inertia * glm::transpose(to_craft) +
                        part->mass * (glm::dot(d, d) * dmat3(1.0) - glm::outerProduct(d, d));
                }
            }
        }
    }

    // --- Solid ground (ADR 0039) ----------------------------------------------------------

    /// Takes a ground's patches out of its space. Bodies that had any look again, awake.
    void clear_patches(Ground& ground) {
        const auto space = spaces.find(ground.space);
        for (auto& [packed, patch] : ground.patches) {
            if (!patch.body.IsInvalid() && space != spaces.end()) {
                JPH::BodyInterface& bodies = space->second.system->GetBodyInterface();
                bodies.RemoveBody(patch.body);
                bodies.DestroyBody(patch.body);
            }
        }
        ground.patches.clear();
    }

    void forget_ground(ecs::Entity entity, Ground& ground) {
        clear_patches(ground);
        for (auto& [each, link] : links) {
            link.ground.free = -1.0;
            if (link.ground.ground == entity) {
                link.ground.ground = ecs::null_entity;
                link.ground.patches.clear();
                spaces.at(link.space).system->GetBodyInterface().ActivateBody(link.body);
            }
        }
    }

    /// Gives back the patches a body had; those nobody else has go before the next step.
    void leave_ground(Link& link) {
        if (const auto found = grounds.find(link.ground.ground); found != grounds.end()) {
            for (const u64 packed : link.ground.patches) {
                --found->second.patches.at(packed).users;
            }
        }
        link.ground = {};
    }

    /// Why a plato.GroundCollider cannot be solid; empty if it can. Puts where it is and
    /// what it is made of in `now`.
    std::string check_ground(const ecs::Registry& registry, ecs::Entity entity,
                             GroundCollider& collider, Ground& now) {
        if (registry.all_of<sim::ReferenceFrame>(entity)) {
            now.space = entity;
        } else {
            now.space = ecs::parent_of(registry, entity);
            if (now.space != ecs::null_entity && !registry.all_of<sim::ReferenceFrame>(now.space)) {
                return std::format("neither it nor its parent {} is a reference frame",
                                   describe(registry, now.space));
            }
            if (const auto* transform = registry.try_get<ecs::Transform>(entity)) {
                now.position = transform->position;
                now.rotation = glm::normalize(transform->rotation);
            }
        }
        if (auto valid = collider.validate(); !valid) {
            return valid.error().message;
        }
        now.friction = collider.friction;
        now.restitution = collider.restitution;
        if (desc.assets == nullptr) {
            return "physics has no asset registry to find its terrain in";
        }
        now.name = collider.terrain.name;
        if (auto resolved = collider.terrain.resolve_now(*desc.assets); !resolved) {
            return std::format("its terrain '{}': {}", now.name, resolved.error().message);
        }
        now.version = collider.terrain.handle.version();
        return {};
    }

    /// Brings the grounds up to date with their entities.
    void sync_grounds(ecs::Registry& registry) {
        for (auto it = grounds.begin(); it != grounds.end();) {
            if (!registry.valid(it->first) || !registry.all_of<GroundCollider>(it->first)) {
                forget_ground(it->first, it->second);
                it = grounds.erase(it);
            } else {
                ++it;
            }
        }
        std::erase_if(ground_refusals, [&](const auto& each) {
            return !registry.valid(each.first) || !registry.all_of<GroundCollider>(each.first);
        });
        std::vector<ecs::Entity> entities;
        for (const ecs::Entity entity : registry.view<GroundCollider>()) {
            entities.push_back(entity);
        }
        std::sort(entities.begin(), entities.end()); // the same order every run
        for (const ecs::Entity entity : entities) {
            Ground now;
            std::string reason =
                check_ground(registry, entity, registry.get<GroundCollider>(entity), now);
            const auto found = grounds.find(entity);
            if (reason.empty() && found != grounds.end()) {
                const Ground& kept = found->second;
                if (kept.name == now.name && kept.version == now.version &&
                    kept.space == now.space && kept.position == now.position &&
                    kept.rotation == now.rotation && kept.friction == now.friction &&
                    kept.restitution == now.restitution) {
                    continue;
                }
            }
            if (reason.empty()) {
                const GroundCollider& collider = registry.get<GroundCollider>(entity);
                const assets::AssetInfo* info = desc.assets->find(collider.terrain.handle.id());
                terrain::SurfaceLibrary& library =
                    desc.surfaces != nullptr ? *desc.surfaces : own_surfaces;
                auto surface = library.get(now.name, now.version, *collider.terrain,
                                           info != nullptr ? info->path : std::filesystem::path());
                if (surface) {
                    now.surface = std::move(*surface);
                    now.level = terrain::finest_level(now.surface->def());
                } else if (found != grounds.end() && found->second.name == now.name) {
                    // A bad edit: the ground there was stays, as it does on screen.
                    if (found->second.version != now.version) {
                        PLATO_LOG_ERROR("Ground: {} keeps its last good terrain: {}",
                                        describe(registry, entity), surface.error());
                        found->second.version = now.version;
                    }
                    continue;
                } else {
                    reason = std::format("its terrain '{}': {}", now.name, surface.error().message);
                }
            }
            if (found != grounds.end()) {
                forget_ground(entity, found->second);
                grounds.erase(found);
            }
            if (reason.empty()) {
                ground_refusals.erase(entity);
                grounds.emplace(entity, std::move(now));
                for (auto& [each, link] : links) {
                    link.ground.free = -1.0; // there is new ground to look for
                }
            } else if (std::string& kept = ground_refusals[entity]; kept != reason) {
                PLATO_LOG_WARN("Ground: {} is not solid: {}", describe(registry, entity), reason);
                kept = std::move(reason);
            }
        }
    }

    /// The ground in `space` that `position` is least high above: over its highest place,
    /// which is `clear` metres below (negative: it is among the mountains). Null: none.
    std::pair<const ecs::Entity, Ground>* nearest_ground(ecs::Entity space, const dvec3& position,
                                                         f64& clear, f64& next_clear) {
        std::pair<const ecs::Entity, Ground>* nearest = nullptr;
        clear = next_clear = std::numeric_limits<f64>::infinity();
        for (auto& each : grounds) {
            if (each.second.space != space) {
                continue;
            }
            const f64 above = glm::length(position - each.second.position) - each.second.top();
            if (nearest == nullptr || above < clear) {
                next_clear = clear;
                clear = above;
                nearest = &each;
            } else {
                next_clear = std::min(next_clear, above);
            }
        }
        return nearest;
    }

    /// Before a step of `h`: gives each dynamic body the patches of ground it could touch in
    /// it, makes those that are new, and takes away those no body has. What there is depends
    /// on where the bodies are and how they move alone, never on how long making it takes.
    void update_grounds(const ecs::Registry& registry, f64 h, JobSystem* jobs) {
        if (grounds.empty()) {
            return;
        }
        const Stopwatch timer;
        for (auto& [entity, link] : links) {
            if (link.dynamic) {
                look_for_ground(registry, entity, link, h);
            }
        }
        for (auto& [entity, ground] : grounds) {
            const auto space = spaces.find(ground.space);
            if (space == spaces.end()) {
                continue;
            }
            JPH::BodyInterface& bodies = space->second.system->GetBodyInterface();
            std::vector<GroundPatch*> missing;
            for (auto it = ground.patches.begin(); it != ground.patches.end();) {
                GroundPatch& patch = it->second;
                if (patch.users == 0) {
                    if (!patch.body.IsInvalid()) {
                        bodies.RemoveBody(patch.body);
                        bodies.DestroyBody(patch.body);
                    }
                    it = ground.patches.erase(it);
                    continue;
                }
                if (patch.body.IsInvalid()) {
                    missing.push_back(&patch);
                }
                ++it;
            }
            make_patches(registry, entity, ground, bodies, missing, jobs);
        }
        ground_ms += timer.elapsed_seconds() * 1000.0;
    }

    void make_patches(const ecs::Registry& registry, ecs::Entity entity, const Ground& ground,
                      JPH::BodyInterface& bodies, const std::vector<GroundPatch*>& missing,
                      JobSystem* jobs) {
        if (missing.empty()) {
            return;
        }
        std::vector<std::optional<Result<detail::GroundShape>>> shapes(missing.size());
        auto make = [&](u32 begin, u32 end, u32 /*thread*/) {
            for (u32 i = begin; i < end; ++i) {
                shapes[i] = detail::make_ground_shape(*ground.surface, missing[i]->key, jobs);
            }
        };
        const auto count = static_cast<u32>(missing.size());
        if (jobs != nullptr && count > 1) {
            jobs->parallel_for(count, 1, make);
        } else {
            make(0, count, 0);
        }
        // Into the space in order, on this thread: Jolt numbers bodies as they come.
        for (usize i = 0; i < missing.size(); ++i) {
            const Result<detail::GroundShape>& made = *shapes[i];
            if (!made) {
                PLATO_LOG_ERROR("Ground: {}: {}", describe(registry, entity), made.error());
                continue;
            }
            JPH::BodyCreationSettings settings(
                made->shape.GetPtr(),
                to_jolt_position(ground.position + ground.rotation * made->origin),
                to_jolt(ground.rotation), JPH::EMotionType::Static, object_layers::still);
            settings.mUserData = entity_data(entity) | ground_bit;
            // A ball coming down on flat ground would otherwise be kicked by the edges
            // between its triangles.
            settings.mEnhancedInternalEdgeRemoval = true;
            settings.mFriction = static_cast<float>(ground.friction);
            settings.mRestitution = static_cast<float>(ground.restitution);
            const JPH::Body* body = bodies.CreateBody(settings);
            if (body == nullptr) {
                PLATO_LOG_ERROR("Ground: no room for a patch of {}: its space is full ({} bodies)",
                                describe(registry, entity), desc.max_bodies);
                continue;
            }
            bodies.AddBody(body->GetID(), JPH::EActivation::DontActivate);
            missing[i]->body = body->GetID();
            ++ground_made;
        }
    }

    /// Which patches a body needs for a step of `h`, unless what it has will do.
    void look_for_ground(const ecs::Registry& registry, ecs::Entity entity, Link& link, f64 h) {
        JPH::BodyInterface& bodies = spaces.at(link.space).system->GetBodyInterface();
        if (link.ground.free >= 0.0 && !bodies.IsActive(link.body)) {
            return; // asleep where it was
        }
        dvec3 x = from_jolt(bodies.GetCenterOfMassPosition(link.body));
        dvec3 v = from_jolt(bodies.GetLinearVelocity(link.body));
        constexpr f64 pushed = 0.05; // m: what gravity and contacts may add in the step
        if (link.ground.outside(x) <= link.ground.free &&
            link.ground.outside(x + h * v) + pushed <= link.ground.free) {
            return;
        }
        GroundLink now{.ground = ecs::null_entity,
                       .patches = {},
                       .from = x,
                       .ahead = dvec3(0.0),
                       .free = std::numeric_limits<f64>::infinity()}; // no ground here
        const f64 travel = glm::length(v) * h + pushed;
        f64 clear = 0.0;
        f64 next_clear = 0.0;
        if (auto* nearest = nearest_ground(link.space, x, clear, next_clear); nearest != nullptr) {
            const JPH::AABox box = bodies.GetShape(link.body)->GetLocalBounds(); // about its centre
            const f64 bound =
                static_cast<f64>(JPH::Vec3::sMax(box.mMin.Abs(), box.mMax.Abs()).Length());
            now.free = clear - bound;
            if (now.free < travel) {
                Ground& ground = nearest->second;
                f64 gap = ground.over(x).altitude - bound;
                if (gap < -2.0 * bound) {
                    const dvec3 up = ground.over(x).up;
                    dig_out(registry, entity, link, -gap, up);
                    x -= gap * up;
                    v -= std::min(glm::dot(v, up), 0.0) * up;
                    now.from = x;
                    gap = 0.0;
                }
                // How far it is sure to be free, any way it goes: as far as the ground,
                // however steep, cannot have risen to it.
                const f64 least = std::max(1.0, 2.0 * travel);
                now.free = 0.9 * gap;
                while (now.free >= least &&
                       gap - now.free <= ground.surface->rise(bound + now.free)) {
                    now.free *= 0.7;
                }
                if (now.free < least) {
                    // Along its way instead, for this step or, if it is slow, some more.
                    const f64 speed = glm::length(v);
                    now.free = std::max(1.0, 0.1 * bound);
                    now.ahead = v * std::max(h, std::min(0.25, 8.0 / std::max(speed, 1e-3)));
                    if (!patches_along(ground, now, bound) &&
                        link.ground.patches.size() < desc.max_ground_patches) {
                        PLATO_LOG_WARN("Ground: {} reaches over more than {} patches: it has the "
                                       "nearest only",
                                       describe(registry, entity), desc.max_ground_patches);
                    }
                }
            }
            if (now.ahead == dvec3(0.0)) {
                now.free = std::min(now.free, std::max(next_clear - bound, travel));
            }
            for (const u64 packed : now.patches) {
                ++nearest->second.patches.at(packed).users;
            }
            now.ground = now.patches.empty() ? ecs::null_entity : nearest->first;
        }
        if (const bool sweep = link.continuous || !now.patches.empty(); sweep != link.swept) {
            bodies.SetMotionQuality(link.body, sweep ? JPH::EMotionQuality::LinearCast
                                                     : JPH::EMotionQuality::Discrete);
            link.swept = sweep;
        }
        leave_ground(link); // after the new ones are held, so what stays is not made again
        link.ground = std::move(now);
    }

    /// The patches a body reaching `bound` metres may touch along its way: into `link`, and
    /// into the ground's if they are new to it. False if that is more than it may have.
    bool patches_along(Ground& ground, GroundLink& link, f64 bound) const {
        const f64 length = glm::length(link.ahead);
        const f64 stride = std::max(terrain::patch_size(*ground.surface, ground.level), bound);
        const auto parts = static_cast<u32>(std::clamp(std::ceil(length / stride), 1.0, 4096.0));
        const f64 reach = bound + link.free + 0.5 * length / parts;
        std::set<u64> found;
        std::vector<terrain::PatchKey> keys;
        for (u32 part = 0; part < parts; ++part) {
            const dvec3 at = link.from + link.ahead * ((part + 0.5) / parts);
            const Ground::Over over = ground.over(at);
            if (over.altitude - reach > ground.surface->rise(reach)) {
                continue; // too high there
            }
            const usize room = desc.max_ground_patches - found.size();
            const bool all =
                terrain::patches_near(*ground.surface, glm::conjugate(ground.rotation) * over.up,
                                      reach, ground.level, std::max(room, usize{1}), keys);
            for (const terrain::PatchKey& key : keys) {
                if (found.insert(key.packed()).second) {
                    ground.patches[key.packed()].key = key;
                    link.patches.push_back(key.packed());
                }
            }
            if (!all || found.size() >= desc.max_ground_patches) {
                return false;
            }
            if (over.altitude < -reach) {
                break; // under the ground by then: it is stopped before
            }
        }
        return true;
    }

    /// Raises a body found wholly under the ground by `lift` metres, onto it, no longer
    /// falling.
    void dig_out(const ecs::Registry& registry, ecs::Entity entity, const Link& link, f64 lift,
                 const dvec3& up) {
        JPH::BodyInterface& bodies = spaces.at(link.space).system->GetBodyInterface();
        const dvec3 v = from_jolt(bodies.GetLinearVelocity(link.body));
        bodies.SetPosition(link.body, bodies.GetPosition(link.body) + to_jolt_position(lift * up),
                           JPH::EActivation::Activate);
        bodies.SetLinearVelocity(link.body, to_jolt(v - std::min(glm::dot(v, up), 0.0) * up));
        ++dug_out;
        PLATO_LOG_WARN("Ground: {} was {:.1f} m under the ground: set back on it",
                       describe(registry, entity), lift);
    }

    // --- Across frames (ADR 0032) ---------------------------------------------------------

    /// Moves each dynamic body that has left its frame, or come within another's extent,
    /// into that frame: its position, rotation and velocities re-expressed there, and its
    /// world transforms with them, so it is drawn going on from where it was. It is made
    /// again in that frame's space next tick. Bodies joined together go together, or stay;
    /// one held to its frame stays, and so does one with rails to go back on.
    void cross_frames(ecs::World& world) {
        const ecs::Registry& registry = world.registry();
        std::map<ecs::Entity, ecs::Entity> wanted; ///< body -> the frame it is in now
        for (const auto& [entity, link] : links) {
            if (!link.dynamic || registry.all_of<sim::RailSwitch>(entity)) {
                continue; // a switch's rails are its frame's (ADR 0030)
            }
            const sim::Frames::Located at = frames.locate(link.position, link.space);
            if (at.frame != link.space && carried_by(at.frame) == ecs::null_entity) {
                wanted[entity] = at.frame;
            }
        }
        if (wanted.empty()) {
            return;
        }
        std::map<ecs::Entity, std::vector<ecs::Entity>> joined;
        std::set<ecs::Entity> pinned;
        for (const auto& [entity, joint] : joints) {
            if (joint.b == ecs::null_entity) {
                pinned.insert(joint.a);
            } else {
                joined[joint.a].push_back(joint.b);
                joined[joint.b].push_back(joint.a);
            }
        }
        std::set<ecs::Entity> seen;
        for (const auto& [entity, frame] : wanted) {
            if (!seen.insert(entity).second) {
                continue;
            }
            std::vector<ecs::Entity> group{entity};
            bool together = true;
            for (usize i = 0; i < group.size(); ++i) {
                const ecs::Entity member = group[i];
                const auto want = wanted.find(member);
                together = together && !pinned.contains(member) && want != wanted.end() &&
                           want->second == frame;
                for (const ecs::Entity other : joined[member]) {
                    if (seen.insert(other).second) {
                        group.push_back(other);
                    }
                }
            }
            if (together) {
                for (const ecs::Entity member : group) {
                    move_body(world, member, frame);
                }
            }
        }
    }

    void move_body(ecs::World& world, ecs::Entity entity, ecs::Entity frame) {
        ecs::Registry& registry = world.registry();
        const ecs::Entity from = links.at(entity).space;
        const RigidBody& body = registry.get<RigidBody>(entity);
        const ecs::Transform& transform = registry.get<ecs::Transform>(entity);
        const sim::Motion there = frames.motion({.position = transform.position,
                                                 .velocity = body.velocity,
                                                 .orientation = transform.rotation,
                                                 .angular_velocity = body.angular_velocity},
                                                from, frame);
        if (auto moved = sim::move_into_frame(world, entity, frame, frames); !moved) {
            PLATO_LOG_WARN("Rigid bodies: {} stays in {}: {}", describe(registry, entity),
                           frames.name(from), moved.error().message);
            return;
        }
        RigidBody& now = registry.get<RigidBody>(entity); // set_parent may add components
        now.velocity = there.velocity;
        now.angular_velocity = there.angular_velocity;
        PLATO_LOG_INFO("Rigid bodies: {} went from {} into {}", describe(registry, entity),
                       frames.name(from), frames.name(frame));
    }

    void sync_in(ecs::World& world) {
        ecs::Registry& registry = world.registry();
        frames = sim::Frames::now(registry);
        sync_grounds(registry);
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
        std::erase_if(waiting, [&](ecs::Entity each) { return !refusals.contains(each); });
        std::erase_if(empty_voxels, [&](const auto& each) {
            return !registry.valid(each.first) || !registry.all_of<VoxelCollider>(each.first);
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
            const VoxelCollider* voxels = nullptr;
            bool quiet = false;
            if (std::string reason =
                    check(registry, entity, body, collider, collider_version, voxels, quiet);
                !reason.empty()) {
                refuse(registry, entity, std::move(reason), quiet);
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
                const bool other_voxels =
                    link.voxels.has_value() != (voxels != nullptr) ||
                    (voxels != nullptr && link.voxels->volume != voxels->volume);
                if (link.space != ecs::parent_of(registry, entity) ||
                    link.def_version != body.def.handle.version() ||
                    link.collider_version != collider_version || link.scale != transform.scale ||
                    other_voxels) {
                    remove_body(found->second); // made again, as it is now
                    links.erase(found);
                    found = links.end();
                }
            }
            if (found == links.end()) {
                if (std::string reason =
                        create(registry, entity, body, collider, collider_version, voxels);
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
            if (link.voxels) {
                if (std::string reason = update_voxels(link); !reason.empty()) {
                    empty_voxels[entity] = {link.voxels->volume.get(),
                                            link.voxels->volume->revision()};
                    refuse(registry, entity, std::move(reason));
                    continue;
                }
            }
            update_craft(registry, entity, link, parts);
        }
        sync_joints(registry);
        carry();
    }

    /// Writes Jolt's positions and velocities back to the entities.
    void sync_out(ecs::World& world) {
        ecs::Registry& registry = world.registry();
        for (const JointBroken& each : broken) {
            if (registry.valid(each.joint)) {
                if (auto* joint = registry.try_get<Joint>(each.joint)) {
                    joint->broken = true;
                    PLATO_LOG_INFO("Joints: {} broke, carrying {:.0f} N and {:.0f} N m",
                                   describe(registry, each.joint), each.force, each.torque);
                }
            }
        }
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
    impl.impacts.clear();
    impl.broken.clear();
    impl.ground_made = 0;
    impl.ground_ms = 0.0;
    if (dt > 0.0) {
        impl.prepare_gravity(world.registry());
        JPH::JobSystem& jolt_jobs = impl.jolt_jobs_for(jobs);
        for (u32 i = 0; i < steps; ++i) {
            impl.update_grounds(world.registry(), step, jobs);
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
                impl.impact_listener.take(frame, impl.impacts);
                impl.break_joints(frame, step);
            }
        }
        impl.last_steps = steps;
    }
    impl.sync_out(world);
    impl.cross_frames(world);
}

void PhysicsWorld::sync(ecs::World& world) {
    impl_->sync_in(world);
}

std::span<const Impact> PhysicsWorld::impacts() const {
    return impl_->impacts;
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
    u32 patches = 0;
    for (const auto& [entity, ground] : impl_->grounds) {
        patches += static_cast<u32>(ground.patches.size());
    }
    return {.spaces = spaces,
            .bodies = bodies,
            .awake = impl_->awake(),
            .steps = impl_->last_steps,
            .joints = static_cast<u32>(impl_->joints.size()),
            .ground_patches = patches,
            .ground_made = impl_->ground_made,
            .ground_ms = impl_->ground_ms,
            .dug_out = impl_->dug_out};
}

std::optional<GroundBelow> PhysicsWorld::ground_below(ecs::Entity frame, const dvec3& position,
                                                      f64 within) const {
    f64 clear = 0.0;
    f64 next_clear = 0.0;
    const auto* nearest = impl_->nearest_ground(frame, position, clear, next_clear);
    if (nearest == nullptr || clear > within) {
        return std::nullopt;
    }
    const Ground::Over over = nearest->second.over(position);
    return GroundBelow{.ground = nearest->first, .up = over.up, .altitude = over.altitude};
}

std::string PhysicsWorld::ground_refusal(ecs::Entity ground) const {
    const auto found = impl_->ground_refusals.find(ground);
    return found != impl_->ground_refusals.end() ? found->second : std::string();
}

std::optional<MassProperties> PhysicsWorld::mass_of(ecs::Entity entity) const {
    const auto found = impl_->links.find(entity);
    if (found == impl_->links.end()) {
        return std::nullopt;
    }
    return impl_->properties(found->second);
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

std::string PhysicsWorld::joint_refusal(ecs::Entity joint) const {
    const auto found = impl_->joint_refusals.find(joint);
    return found != impl_->joint_refusals.end() ? found->second : std::string();
}

bool PhysicsWorld::joint_waiting(ecs::Entity joint) const {
    return impl_->joints_waiting.contains(joint);
}

bool PhysicsWorld::joined(ecs::Entity body) const {
    return std::ranges::any_of(impl_->joints, [&](const auto& each) {
        return each.second.a == body || each.second.b == body;
    });
}

std::span<const JointBroken> PhysicsWorld::broken_joints() const {
    return impl_->broken;
}

std::string PhysicsWorld::refusal(ecs::Entity entity) const {
    const auto found = impl_->refusals.find(entity);
    return found != impl_->refusals.end() ? found->second : std::string();
}

bool PhysicsWorld::waiting(ecs::Entity entity) const {
    return impl_->waiting.contains(entity);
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
