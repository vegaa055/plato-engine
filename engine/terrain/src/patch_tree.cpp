#include <plato/terrain/patch_tree.hpp>

#include <algorithm>
#include <cmath>

namespace plato::terrain {

Eye Eye::looking(const dvec3& position, const dquat& orientation, f64 vertical_fov,
                 f64 aspect) noexcept {
    const f64 up = std::tan(vertical_fov * 0.5);
    const f64 across = up * aspect;
    Eye eye{.position = position};
    // For a side at slope t from straight ahead: inside where t * depth +- offset >= 0.
    eye.sides = {orientation * glm::normalize(dvec3(1.0, 0.0, -across)),
                 orientation * glm::normalize(dvec3(-1.0, 0.0, -across)),
                 orientation * glm::normalize(dvec3(0.0, 1.0, -up)),
                 orientation * glm::normalize(dvec3(0.0, -1.0, -up))};
    return eye;
}

PatchTree::PatchTree(const PatchTreeDesc& desc) noexcept
    : desc_(desc) {
    desc_.deepest = std::min(desc_.deepest, deepest_level);
    set_detail(desc.detail);
}

void PatchTree::set_detail(f64 detail) noexcept {
    desc_.detail = std::clamp(detail, least_detail, most_detail);
}

void PatchTree::insert(const PatchKey& key, const PatchBounds& bounds) {
    // Used now, so that it is not trimmed before it is ever looked at.
    nodes_.insert_or_assign(key, Node{.bounds = bounds, .used = round_});
}

PatchTree::Morph PatchTree::morph(u32 level) const noexcept {
    if (level == 0) {
        return {};
    }
    // Its parent splits at `end`; and it splits itself, its own shape unchanged by then, at
    // half that. Its farthest vertex is up to 1.6 sizes past its nearest.
    const f64 size = desc_.size / static_cast<f64>(u64{1} << level);
    const f64 end = 2.0 * desc_.detail * size;
    return {.start = std::min((desc_.detail + 1.6) * size, 0.95 * end), .end = end};
}

bool PatchTree::hidden(const Eye& eye, const PatchBounds& bounds) const noexcept {
    const f64 out = glm::length(eye.position);
    if (!eye.hide_beyond_horizon || out <= desc_.lowest || bounds.top <= desc_.lowest) {
        return false;
    }
    // Over a ball of radius `lowest`, a point `top` out is seen up to this angle away.
    const f64 reach = std::acos(desc_.lowest / out) + std::acos(desc_.lowest / bounds.top);
    const f64 away =
        std::acos(std::clamp(glm::dot(eye.position / out, bounds.direction), -1.0, 1.0));
    return away - bounds.spread > reach;
}

bool PatchTree::on_screen(const Eye& eye, const PatchBounds& bounds) noexcept {
    const dvec3 from_eye = bounds.centre - eye.position;
    return std::ranges::all_of(
        eye.sides, [&](const dvec3& side) { return glm::dot(side, from_eye) >= -bounds.radius; });
}

const PatchTree::Node* PatchTree::covering(PatchKey key, u32& level) const {
    while (true) {
        const auto found = nodes_.find(key);
        if (found != nodes_.end() && found->second.visited == round_) {
            level = key.level;
            return &found->second;
        }
        if (key.level == 0) {
            return nullptr;
        }
        key = key.parent();
    }
}

bool PatchTree::may_split(const PatchKey& key) const {
    // Its children may only meet patches of its own level or finer: across every edge there
    // must be a patch of this level (whole or split), or nothing drawn at all.
    return std::ranges::all_of(patch_edges, [&](PatchEdge edge) {
        u32 level = 0;
        const Node* across = covering(neighbour(key, edge), level);
        return across == nullptr || level == key.level || across->state == State::Hidden;
    });
}

const PatchSelection& PatchTree::select(const Eye& eye) {
    ++round_;
    selection_.draws.clear();
    selection_.wanted.clear();
    selection_.off_screen = 0;
    selection_.beyond_horizon = 0;
    selection_.deepest = 0;
    leaves_.clear();
    wanted_.clear();
    level_.clear();
    for (u32 face = 0; face < 6; ++face) {
        const PatchKey key{.face = face, .level = 0, .x = 0, .y = 0};
        if (nodes_.contains(key)) {
            level_.push_back(key);
        } else {
            wanted_.push_back({.key = key, .nearness = 0.0});
        }
    }

    // Level by level: when a patch is asked whether it may split, everything a level up has
    // already been decided.
    for (u32 level = 0; !level_.empty(); ++level) {
        const f64 size = desc_.size / static_cast<f64>(u64{1} << level);
        for (const PatchKey& key : level_) {
            Node& node = nodes_.at(key);
            node.used = round_;
            node.visited = round_;
            node.state = State::Leaf;
        }
        // Hidden ones first: a neighbour's answer may turn on it.
        for (const PatchKey& key : level_) {
            Node& node = nodes_.at(key);
            if (hidden(eye, node.bounds)) {
                node.state = State::Hidden;
                ++selection_.beyond_horizon;
            }
        }
        next_.clear();
        for (const PatchKey& key : level_) {
            Node& node = nodes_.at(key);
            if (node.state == State::Hidden) {
                continue;
            }
            const f64 distance =
                std::max(glm::length(eye.position - node.bounds.centre) - node.bounds.radius, 0.0);
            const f64 nearness = distance / size;
            bool split = level < desc_.deepest && nearness < desc_.detail;
            if (split) {
                bool all = true;
                for (u32 quarter = 0; quarter < 4; ++quarter) {
                    const auto child = nodes_.find(key.child(quarter));
                    if (child != nodes_.end()) {
                        child->second.used = round_;
                    } else {
                        all = false;
                        wanted_.push_back({.key = key.child(quarter), .nearness = nearness});
                    }
                }
                split = all && may_split(key);
            }
            if (!split) {
                leaves_.push_back(key);
                continue;
            }
            node.state = State::Split;
            for (u32 quarter = 0; quarter < 4; ++quarter) {
                next_.push_back(key.child(quarter));
            }
        }
        std::swap(level_, next_);
    }

    for (const PatchKey& key : leaves_) {
        if (!on_screen(eye, nodes_.at(key).bounds)) {
            ++selection_.off_screen;
            continue;
        }
        PatchDraw draw{.key = key};
        for (const PatchEdge edge : patch_edges) {
            u32 level = 0;
            const Node* across = covering(neighbour(key, edge), level);
            if (across == nullptr || across->state == State::Hidden) {
                continue;
            }
            if (level < key.level) {
                draw.coarser |= edge_bit(edge);
            } else if (across->state == State::Split) {
                draw.finer |= edge_bit(edge);
            }
        }
        selection_.deepest = std::max(selection_.deepest, key.level);
        selection_.draws.push_back(draw);
    }

    // The coarsest-looking first; ties (the four children) stay together, in order.
    std::ranges::stable_sort(wanted_, {}, &Wanted::nearness);
    for (const Wanted& wanted : wanted_) {
        selection_.wanted.push_back(wanted.key);
    }
    return selection_;
}

std::vector<PatchKey> PatchTree::trim(usize keep) {
    std::vector<PatchKey> gone;
    if (nodes_.size() <= keep) {
        return gone;
    }
    std::vector<std::pair<u64, PatchKey>> unused;
    for (const auto& [key, node] : nodes_) {
        if (node.used < round_ && key.level > 0) {
            unused.emplace_back(node.used, key);
        }
    }
    const usize count = std::min(nodes_.size() - keep, unused.size());
    // Longest unused first, and the finer first among those: a parent outlives its children.
    std::ranges::sort(unused, [](const auto& a, const auto& b) {
        if (a.first != b.first) {
            return a.first < b.first;
        }
        return a.second.level != b.second.level ? a.second.level > b.second.level
                                                : a.second.packed() < b.second.packed();
    });
    gone.reserve(count);
    for (usize i = 0; i < count; ++i) {
        gone.push_back(unused[i].second);
        nodes_.erase(unused[i].second);
    }
    return gone;
}

} // namespace plato::terrain
