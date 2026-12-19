#include <plato/core/assert.hpp>
#include <plato/sim/frame_tree.hpp>

#include <utility>

namespace plato::sim {

namespace {

// One step up: something's motion in a frame, in that frame's parent. The frame sits
// at `frame.position` with axes `frame.orientation`, moving and turning.
Motion up(const Motion& frame, const Motion& m) {
    const dvec3 offset = frame.orientation * m.position; // in the parent's axes
    return {.position = frame.position + offset,
            .velocity = frame.velocity + glm::cross(frame.angular_velocity, offset) +
                        frame.orientation * m.velocity,
            .orientation = glm::normalize(frame.orientation * m.orientation),
            .angular_velocity = frame.angular_velocity + frame.orientation * m.angular_velocity};
}

// One step down: something's motion in a frame's parent, in the frame.
Motion down(const Motion& frame, const Motion& m) {
    const dquat inverse = glm::conjugate(frame.orientation);
    const dvec3 offset = m.position - frame.position;
    return {.position = inverse * offset,
            .velocity = inverse *
                        (m.velocity - frame.velocity - glm::cross(frame.angular_velocity, offset)),
            .orientation = glm::normalize(inverse * m.orientation),
            .angular_velocity = inverse * (m.angular_velocity - frame.angular_velocity)};
}

} // namespace

FrameTree::FrameTree() {
    nodes_.push_back({.name = "world",
                      .parent = root_frame,
                      .depth = 0,
                      .motion = {},
                      .extent = 0.0,
                      .children = {}});
}

FrameId FrameTree::add(std::string name, FrameId parent, const Motion& motion, f64 extent) {
    if (!valid(parent)) {
        parent = root_frame;
    }
    const FrameId id{static_cast<u32>(nodes_.size())};
    nodes_.push_back({.name = std::move(name),
                      .parent = parent,
                      .depth = nodes_[parent.index].depth + 1,
                      .motion = motion,
                      .extent = extent,
                      .children = {}});
    nodes_[parent.index].children.push_back(id);
    return id;
}

void FrameTree::set_motion(FrameId frame, const Motion& motion) {
    PLATO_ASSERT(valid(frame) && frame != root_frame, "the root does not move");
    nodes_[frame.index].motion = motion;
}

const FrameTree::Node& FrameTree::node(FrameId frame) const {
    PLATO_ASSERT(valid(frame), "frame {} is not in this tree", frame.index);
    return nodes_[frame.index];
}

FrameId FrameTree::parent(FrameId frame) const {
    return node(frame).parent;
}
const std::string& FrameTree::name(FrameId frame) const {
    return node(frame).name;
}
const Motion& FrameTree::motion(FrameId frame) const {
    return node(frame).motion;
}
f64 FrameTree::extent(FrameId frame) const {
    return node(frame).extent;
}
u32 FrameTree::depth(FrameId frame) const {
    return node(frame).depth;
}
const std::vector<FrameId>& FrameTree::children(FrameId frame) const {
    return node(frame).children;
}

FrameKind FrameTree::kind(FrameId frame) const {
    if (frame == root_frame) {
        return FrameKind::Root;
    }
    return node(frame).motion.angular_velocity == dvec3(0.0) ? FrameKind::Inertial
                                                             : FrameKind::Rotating;
}

FrameId FrameTree::common_ancestor(FrameId a, FrameId b) const {
    while (depth(a) > depth(b)) {
        a = parent(a);
    }
    while (depth(b) > depth(a)) {
        b = parent(b);
    }
    while (a != b) {
        a = parent(a);
        b = parent(b);
    }
    return a;
}

Motion FrameTree::convert(const Motion& motion, FrameId from, FrameId to) const {
    const FrameId common = common_ancestor(from, to);
    Motion m = motion;
    for (FrameId frame = from; frame != common; frame = parent(frame)) {
        m = up(node(frame).motion, m);
    }
    // Down from the common ancestor to `to`: the path is found upward, applied downward.
    FrameId path[64];
    u32 steps = 0;
    for (FrameId frame = to; frame != common; frame = parent(frame)) {
        PLATO_ASSERT(steps < 64, "frames nest at most 64 deep");
        path[steps++] = frame;
    }
    while (steps > 0) {
        m = down(node(path[--steps]).motion, m);
    }
    return m;
}

Motion FrameTree::relative(FrameId frame, FrameId to) const {
    return convert(Motion{}, frame, to);
}

StateVector FrameTree::convert(const StateVector& state, FrameId from, FrameId to) const {
    const Motion m =
        convert(Motion{.position = state.position, .velocity = state.velocity}, from, to);
    return {.position = m.position, .velocity = m.velocity};
}

dvec3 FrameTree::point(const dvec3& position, FrameId from, FrameId to) const {
    const FrameId common = common_ancestor(from, to);
    dvec3 p = position;
    for (FrameId frame = from; frame != common; frame = parent(frame)) {
        const Motion& m = node(frame).motion;
        p = m.position + m.orientation * p;
    }
    FrameId path[64];
    u32 steps = 0;
    for (FrameId frame = to; frame != common; frame = parent(frame)) {
        PLATO_ASSERT(steps < 64, "frames nest at most 64 deep");
        path[steps++] = frame;
    }
    while (steps > 0) {
        const Motion& m = node(path[--steps]).motion;
        p = glm::conjugate(m.orientation) * (p - m.position);
    }
    return p;
}

dvec3 FrameTree::direction(const dvec3& direction, FrameId from, FrameId to) const {
    return orientation(dquat(1.0, 0.0, 0.0, 0.0), from, to) * direction;
}

dquat FrameTree::orientation(const dquat& orientation, FrameId from, FrameId to) const {
    const FrameId common = common_ancestor(from, to);
    dquat up_part(1.0, 0.0, 0.0, 0.0); // `from`'s axes in the common ancestor's
    for (FrameId frame = from; frame != common; frame = parent(frame)) {
        up_part = node(frame).motion.orientation * up_part;
    }
    dquat down_part(1.0, 0.0, 0.0, 0.0); // `to`'s axes in the common ancestor's
    for (FrameId frame = to; frame != common; frame = parent(frame)) {
        down_part = node(frame).motion.orientation * down_part;
    }
    return glm::normalize(glm::conjugate(down_part) * up_part * orientation);
}

Located FrameTree::locate(const dvec3& position, FrameId in) const {
    Located at{.frame = valid(in) ? in : root_frame, .position = position};
    // Out of every frame it has left.
    while (at.frame != root_frame) {
        const Node& here = node(at.frame);
        if (here.extent <= 0.0 || glm::length(at.position) <= here.extent * leave_factor) {
            break;
        }
        at.position = here.motion.position + here.motion.orientation * at.position;
        at.frame = here.parent;
    }
    // Into the smallest child it is within, as deep as that goes.
    for (;;) {
        FrameId best = at.frame;
        dvec3 best_position = at.position;
        f64 best_extent = 0.0;
        for (const FrameId child : node(at.frame).children) {
            const Node& candidate = node(child);
            if (candidate.extent <= 0.0) {
                continue;
            }
            const dvec3 inside = glm::conjugate(candidate.motion.orientation) *
                                 (at.position - candidate.motion.position);
            if (glm::length(inside) <= candidate.extent &&
                (best == at.frame || candidate.extent < best_extent)) {
                best = child;
                best_position = inside;
                best_extent = candidate.extent;
            }
        }
        if (best == at.frame) {
            return at;
        }
        at = {.frame = best, .position = best_position};
    }
}

const char* to_string(FrameKind kind) noexcept {
    switch (kind) {
    case FrameKind::Root: return "root";
    case FrameKind::Inertial: return "inertial";
    case FrameKind::Rotating: return "rotating";
    }
    return "?";
}

} // namespace plato::sim
