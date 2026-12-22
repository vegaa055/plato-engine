// PatchTree: which patches of a planet to draw, and which to make next.
//
//   PatchTree tree({.size = patch_size(*surface, 0), .deepest = finest_level(def), ...});
//   ...each frame...
//   const PatchSelection& chosen = tree.select(eye);
//   make(chosen.wanted);                 // most needed first; insert() them once made
//   draw(chosen.draws);
//   for (PatchKey gone : tree.trim(4096)) free(gone);
//
// A patch is split into its four children where the eye is nearer than `detail` times its
// size, so a square of the grid looks about as big near and far. It only splits when all
// four are there: until they are made, it is drawn itself, and nothing is ever missing.
//
// No cracks: two patches that share an edge are never more than one level apart, and each
// says which of its edges have a coarser or a finer patch across them. On such an edge the
// finer one uses only the vertices the coarser one has (terrain.slang), so both draw the
// same line. The rule holds whatever has and has not been made yet: a patch that would
// break it stays whole.
//
// Pure bookkeeping: no patch data, no GPU, no threads.
#pragma once

#include <plato/core/math.hpp>
#include <plato/terrain/cube_sphere.hpp>
#include <plato/terrain/patch.hpp>

#include <array>
#include <unordered_map>
#include <vector>

namespace plato::terrain {

/// Below about 2, neighbours would want to be two levels apart, and changes of level would
/// show; above 16 there are millions of triangles.
constexpr f64 least_detail = 2.0;
constexpr f64 most_detail = 16.0;

struct PatchTreeDesc {
    f64 size = 1.0;   ///< of a whole face: patch_size(surface, 0), metres
    u32 deepest = 0;  ///< the finest level
    f64 lowest = 1.0; ///< metres from the planet's centre: ground hides what is behind it
    f64 detail = 4.0; ///< split nearer than this many sizes
};

/// Where the planet is looked at from: in its own axes, from its centre, metres.
struct Eye {
    dvec3 position{0.0};
    /// Normals of the view's sides, unit, pointing in; the planes go through the eye. Zero:
    /// no side there.
    std::array<dvec3, 4> sides{};
    /// Leave out what the planet's own bulk hides.
    bool hide_beyond_horizon = true;

    /// An eye looking along `orientation`'s -z, +y up, as render::Camera does.
    [[nodiscard]] static Eye looking(const dvec3& position, const dquat& orientation,
                                     f64 vertical_fov, f64 aspect) noexcept;
};

struct PatchDraw {
    PatchKey key;
    /// edge_bit()s of the edges with a patch one level coarser, or finer, across them.
    u32 coarser = 0;
    u32 finer = 0;
};

struct PatchSelection {
    std::vector<PatchDraw> draws;
    std::vector<PatchKey> wanted; ///< not there yet, most needed first; in fours, or a face
    u32 off_screen = 0;           ///< chosen, but out of the view's sides
    u32 beyond_horizon = 0;       ///< whole patches hidden by the planet
    u32 deepest = 0;              ///< the finest level drawn
};

class PatchTree {
public:
    explicit PatchTree(const PatchTreeDesc& desc) noexcept;

    /// The patch is made, and may be drawn from the next select() on.
    void insert(const PatchKey& key, const PatchBounds& bounds);
    [[nodiscard]] bool contains(const PatchKey& key) const { return nodes_.contains(key); }
    [[nodiscard]] usize size() const noexcept { return nodes_.size(); }

    const PatchSelection& select(const Eye& eye);

    /// Forgets the patches longest unused, down to `keep` of them, and returns them. Never
    /// one the last select() used.
    std::vector<PatchKey> trim(usize keep);

    /// Between these distances from the eye, metres, a patch of `level` blends into its
    /// parent's shape: by the time the parent is drawn instead, they look the same.
    struct Morph {
        f64 start = 0.0;
        f64 end = 0.0; ///< 0: never (a whole face has no parent)
    };
    [[nodiscard]] Morph morph(u32 level) const noexcept;

    [[nodiscard]] const PatchTreeDesc& desc() const noexcept { return desc_; }
    void set_detail(f64 detail) noexcept;

private:
    enum class State : u8 { Leaf, Split, Hidden };
    struct Node {
        PatchBounds bounds;
        u64 used = 0;    ///< the last select() that needed it here
        u64 visited = 0; ///< the last select() that came to it
        State state = State::Leaf;
    };
    struct Wanted {
        PatchKey key;
        f64 nearness = 0.0;
    };

    [[nodiscard]] bool hidden(const Eye& eye, const PatchBounds& bounds) const noexcept;
    [[nodiscard]] static bool on_screen(const Eye& eye, const PatchBounds& bounds) noexcept;
    /// The patch this select() came to that covers `key`: itself, or its nearest ancestor.
    [[nodiscard]] const Node* covering(PatchKey key, u32& level) const;
    [[nodiscard]] bool may_split(const PatchKey& key) const;

    PatchTreeDesc desc_;
    std::unordered_map<PatchKey, Node, PatchKeyHash> nodes_;
    PatchSelection selection_;
    u64 round_ = 0;
    // Reused from one select() to the next.
    std::vector<PatchKey> level_;
    std::vector<PatchKey> next_;
    std::vector<PatchKey> leaves_;
    std::vector<Wanted> wanted_;
};

} // namespace plato::terrain
