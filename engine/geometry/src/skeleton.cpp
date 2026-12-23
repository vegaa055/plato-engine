#include <plato/core/assert.hpp>
#include <plato/core/profile.hpp>
#include <plato/geometry/skeleton.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace plato::geometry {
namespace {

quat to_quat(vec4 v) {
    return {v.w, v.x, v.y, v.z};
}

/// `q` with length 1; no turn for one that has none.
quat unit(quat q) {
    const f32 length = glm::length(q);
    return length > 1e-12F ? q / length : quat(1.0F, 0.0F, 0.0F, 0.0F);
}

mat4 matrix_of(const JointPose& pose) {
    mat4 m = glm::mat4_cast(pose.rotation);
    m[0] *= pose.scale.x;
    m[1] *= pose.scale.y;
    m[2] *= pose.scale.z;
    m[3] = vec4(pose.translation, 1.0F);
    return m;
}

usize values_per_time(const AnimationTrack& track) {
    return track.interpolation == Interpolation::Cubic ? 3 : 1;
}

} // namespace

const AnimationClip* Rig::find_clip(std::string_view name) const noexcept {
    const auto found = std::ranges::find_if(
        clips, [&](const AnimationClip& clip) { return name.empty() || clip.name == name; });
    return found == clips.end() ? nullptr : &*found;
}

Result<> check(const Rig& rig) {
    const std::vector<Joint>& joints = rig.skeleton.joints;
    if (joints.size() > most_joints) {
        return fail(ErrorCode::InvalidData, "{} joints: at most {}", joints.size(), most_joints);
    }
    for (usize j = 0; j < joints.size(); ++j) {
        if (joints[j].parent != no_joint && joints[j].parent >= j) {
            return fail(ErrorCode::InvalidData, "joint {} comes before its parent {}", j,
                        joints[j].parent);
        }
    }
    for (const AnimationClip& clip : rig.clips) {
        for (const AnimationTrack& track : clip.tracks) {
            if (track.joint >= joints.size() || track.times.empty() ||
                track.values.size() != track.times.size() * values_per_time(track)) {
                return fail(ErrorCode::InvalidData, "clip '{}' has a track that does not fit",
                            clip.name);
            }
            if (std::ranges::adjacent_find(track.times, [](f32 a, f32 b) { return !(a < b); }) !=
                track.times.end()) {
                return fail(ErrorCode::InvalidData, "clip '{}' has times that do not increase",
                            clip.name);
            }
        }
    }
    return {};
}

vec4 sample(const AnimationTrack& track, f32 time) noexcept {
    const usize stride = values_per_time(track);
    const auto value = [&](usize key) { return track.values[key * stride + stride / 2]; };
    const auto after = std::ranges::upper_bound(track.times, time);
    if (after == track.times.begin()) {
        return value(0);
    }
    const auto next = static_cast<usize>(std::distance(track.times.begin(), after));
    const usize key = next - 1;
    if (next == track.times.size() || track.interpolation == Interpolation::Step) {
        return value(key);
    }
    const f32 span = track.times[next] - track.times[key];
    const f32 t = (time - track.times[key]) / span;
    const bool turns = track.path == TrackPath::Rotation;
    vec4 result(0.0F);
    if (track.interpolation == Interpolation::Cubic) {
        const f32 t2 = t * t;
        const f32 t3 = t2 * t;
        result = value(key) * (2.0F * t3 - 3.0F * t2 + 1.0F) +
                 track.values[key * 3 + 2] * (span * (t3 - 2.0F * t2 + t)) +
                 value(next) * (3.0F * t2 - 2.0F * t3) +
                 track.values[next * 3] * (span * (t3 - t2));
    } else if (turns) {
        const quat q = glm::slerp(unit(to_quat(value(key))), unit(to_quat(value(next))), t);
        result = {q.x, q.y, q.z, q.w};
    } else {
        result = glm::mix(value(key), value(next), t);
    }
    if (turns) {
        const quat q = unit(to_quat(result));
        return {q.x, q.y, q.z, q.w};
    }
    return result;
}

void sample(const Skeleton& skeleton, const AnimationClip* clip, f32 time, std::span<mat4> out) {
    PLATO_PROFILE_ZONE("geometry::sample");
    const std::vector<Joint>& joints = skeleton.joints;
    PLATO_ASSERT(out.size() >= joints.size());
    std::vector<JointPose> poses(joints.size());
    for (usize j = 0; j < joints.size(); ++j) {
        poses[j] = joints[j].rest;
    }
    if (clip != nullptr) {
        for (const AnimationTrack& track : clip->tracks) {
            const vec4 value = sample(track, time);
            JointPose& pose = poses[track.joint];
            switch (track.path) {
            case TrackPath::Translation: pose.translation = vec3(value); break;
            case TrackPath::Rotation: pose.rotation = to_quat(value); break;
            case TrackPath::Scale: pose.scale = vec3(value); break;
            }
        }
    }
    for (usize j = 0; j < joints.size(); ++j) {
        const u32 parent = joints[j].parent;
        out[j] = (parent == no_joint ? skeleton.root : out[parent]) * matrix_of(poses[j]);
    }
    for (usize j = 0; j < joints.size(); ++j) {
        out[j] = out[j] * joints[j].inverse_bind;
    }
}

} // namespace plato::geometry
