// Reference frames: what positions, velocities and orientations are measured from.
//
// A tree of frames, each placed and moving relative to its parent:
//
//   world (root: the barycentric frame, inertial)
//   ├─ sun                    inertial: follows a body, axes fixed to the world's
//   │  └─ earth               inertial
//   │     ├─ earth surface    rotating: body-fixed, spins with the planet
//   │     └─ station          a craft's own frame
//   └─ alpha centauri         a light-year away: its own origin
//
// A value is stored in the nearest frame, never in one far-off origin, and moved
// between frames through their nearest common ancestor. So two things in the same
// distant system are compared with numbers the size of that system, not of the
// distance to it: a frame a light-year from the root costs nothing in precision to
// what is inside it (double holds a light-year only to about 2 m).
//
// Moving into a frame that rotates brings in the usual terms: a point at rest in a
// spinning frame moves at w x r in its parent. Positions, velocities, directions,
// orientations and whole motions convert both ways.
//
// FrameTree is plain data with no clock: it is where each frame is now. Whoever moves
// frames (sim::Frames, from ReferenceFrame entities; later N-body and on-rails orbits)
// rebuilds or updates it each tick. SI units throughout (metres, m/s, rad/s).
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <string>
#include <vector>

namespace plato::sim {

/// A position and velocity in some frame.
struct StateVector {
    dvec3 position{0.0}; ///< m
    dvec3 velocity{0.0}; ///< m/s
};

/// Where something is and how it moves, in some frame's axes: a frame relative to its
/// parent, or a body or craft relative to the frame it is in.
struct Motion {
    dvec3 position{0.0};                   ///< m
    dvec3 velocity{0.0};                   ///< m/s
    dquat orientation{1.0, 0.0, 0.0, 0.0}; ///< its axes in the frame's
    dvec3 angular_velocity{0.0};           ///< rad/s, in the frame's axes
};

struct FrameId {
    u32 index = 0;
    friend bool operator==(FrameId, FrameId) = default;
};

/// The root: the world's frame. Inertial, at the barycentre in N-body scenes.
inline constexpr FrameId root_frame{};

enum class FrameKind : u8 {
    Root,     ///< the world's frame
    Inertial, ///< axes keep their direction (relative to the parent's), e.g. body-inertial
    Rotating, ///< axes spin (angular_velocity != 0), e.g. body-fixed
};

/// Where locate() puts something: the frame it is in, and its position there.
struct Located {
    FrameId frame;
    dvec3 position{0.0};
};

class FrameTree {
public:
    /// Moving out of a frame waits until this many extents from its origin, so
    /// something on the boundary does not flicker between two frames.
    static constexpr f64 leave_factor = 1.1;

    FrameTree();

    /// A frame placed in `parent` by `motion`. `extent` (m) is how near its origin
    /// something must come for locate() to put it in the frame; 0: locate() never
    /// enters it (or leaves it). An invalid parent means the root.
    FrameId add(std::string name, FrameId parent, const Motion& motion, f64 extent = 0.0);
    /// Moves a frame (each tick, as its body moves).
    void set_motion(FrameId frame, const Motion& motion);

    [[nodiscard]] usize size() const noexcept { return nodes_.size(); }
    [[nodiscard]] bool valid(FrameId frame) const noexcept { return frame.index < nodes_.size(); }
    [[nodiscard]] FrameId parent(FrameId frame) const;
    [[nodiscard]] const std::string& name(FrameId frame) const;
    [[nodiscard]] const Motion& motion(FrameId frame) const; ///< in its parent
    [[nodiscard]] f64 extent(FrameId frame) const;
    [[nodiscard]] FrameKind kind(FrameId frame) const;
    [[nodiscard]] u32 depth(FrameId frame) const; ///< the root's is 0
    [[nodiscard]] const std::vector<FrameId>& children(FrameId frame) const;
    /// The deepest frame both are in (or are).
    [[nodiscard]] FrameId common_ancestor(FrameId a, FrameId b) const;

    /// Something's motion in frame `from`, in frame `to`. Exact up to rounding in the
    /// frames between them and their common ancestor, never further up.
    [[nodiscard]] Motion convert(const Motion& motion, FrameId from, FrameId to) const;
    /// Frame `frame`'s own motion in frame `to`: where its origin is, how it moves and
    /// turns.
    [[nodiscard]] Motion relative(FrameId frame, FrameId to) const;
    [[nodiscard]] StateVector convert(const StateVector& state, FrameId from, FrameId to) const;
    [[nodiscard]] dvec3 point(const dvec3& position, FrameId from, FrameId to) const;
    [[nodiscard]] dvec3 direction(const dvec3& direction, FrameId from, FrameId to) const;
    [[nodiscard]] dquat orientation(const dquat& orientation, FrameId from, FrameId to) const;

    /// The frame something at `position` in frame `in` belongs to: out of every frame
    /// it is beyond leave_factor extents of, then into the smallest child it is within
    /// the extent of, as deep as that goes. Frames of extent 0 are never entered or
    /// left. Its position in that frame comes with it.
    [[nodiscard]] Located locate(const dvec3& position, FrameId in) const;

private:
    struct Node {
        std::string name;
        FrameId parent;
        u32 depth = 0;
        Motion motion;
        f64 extent = 0.0;
        std::vector<FrameId> children;
    };

    [[nodiscard]] const Node& node(FrameId frame) const;

    std::vector<Node> nodes_;
};

/// The name of a kind, for logs and the inspector.
[[nodiscard]] const char* to_string(FrameKind kind) noexcept;

} // namespace plato::sim
