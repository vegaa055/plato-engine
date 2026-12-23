// Meshes that move: a tree of joints, and clips that turn, shift and scale those over time.
//
//   std::vector<mat4> joints(rig.skeleton.joints.size());
//   sample(rig.skeleton, &rig.clips[0], seconds, joints);   // what the vertices are moved by
//
// Each vertex follows up to four joints (SkinVertex, mesh_data.hpp): its place is the mean, by
// weight, of where joints[j] * position puts it. Parts that move without bending (doors,
// wheels, a dish) are the same with one joint.
//
// Interpolation is glTF's: linear (rotations the short way round), step, and cubic splines.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato::geometry {

inline constexpr u32 no_joint = 0xFFFFFFFFU;
/// SkinVertex names joints in a byte.
inline constexpr usize most_joints = 256;

/// Where a joint is, from its parent.
struct JointPose {
    vec3 translation{0.0F};
    quat rotation{1.0F, 0.0F, 0.0F, 0.0F};
    vec3 scale{1.0F};
};

struct Joint {
    std::string name;
    u32 parent = no_joint; ///< always one before it
    JointPose rest;        ///< where no clip says otherwise
    /// From the mesh, as its vertices are stored, to the joint's own frame.
    mat4 inverse_bind{1.0F};
};

struct Skeleton {
    std::vector<Joint> joints;
    /// From the frame that the first joints are in to the mesh's (its scale, its up axis).
    mat4 root{1.0F};
};

enum class TrackPath : u8 { Translation, Rotation, Scale };
enum class Interpolation : u8 { Linear, Step, Cubic };

/// One thing about one joint, over time.
struct AnimationTrack {
    u32 joint = 0;
    TrackPath path = TrackPath::Translation;
    Interpolation interpolation = Interpolation::Linear;
    std::vector<f32> times; ///< seconds, increasing
    /// One for each time (cubic: three, the slope before, the value, the slope after).
    /// Rotations are x, y, z, w.
    std::vector<vec4> values;
};

struct AnimationClip {
    std::string name;
    f32 duration = 0.0F; ///< seconds
    std::vector<AnimationTrack> tracks;
};

/// What moves a mesh. Empty for one that does not.
struct Rig {
    Skeleton skeleton;
    std::vector<AnimationClip> clips;

    [[nodiscard]] bool empty() const noexcept { return skeleton.joints.empty(); }
    /// The clip of that name; the first if `name` is empty; or null.
    [[nodiscard]] const AnimationClip* find_clip(std::string_view name) const noexcept;
};

/// Whether every parent and track is in range, and in the order it must be.
[[nodiscard]] Result<> check(const Rig& rig);

/// A track at `time`; before its first time and after its last, those.
[[nodiscard]] vec4 sample(const AnimationTrack& track, f32 time) noexcept;

/// The matrices that move a mesh's vertices, as `clip` has them at `time` (null: at rest), one
/// for each joint, into `out`, which must have room.
void sample(const Skeleton& skeleton, const AnimationClip* clip, f32 time, std::span<mat4> out);

} // namespace plato::geometry
