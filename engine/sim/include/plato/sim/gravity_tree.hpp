// Barnes-Hut gravity: the pull of many sources in O(N log N), nearly (ADR 0033).
//
// The sources are sorted into an octree. Seen from far enough away, a cell full of them
// pulls much as one body at their centre of mass does; the tree uses that body, corrected
// for the cell's shape (its quadrupole), in place of the sources. `theta`, the opening
// angle, says what far enough is: a cell of size l at distance d is taken whole when
// l / d < theta, or thereabouts. Smaller is more exact and slower; 0 is the direct sum.
//
//   GravityTree tree;                            // keep it: it allocates nothing once warm
//   tree.accelerations(sources, targets, out, softening, 0.5, jobs);
//
// Every evaluation sorts the sources afresh: they have moved. The targets are taken in
// small groups of neighbours. A group walks the tree once, opening whatever any of its
// members would, so what it pulls with is one list for all of them: whole cells, and the
// sources of the cells it opened, which go through the direct kernel (gravity.hpp).
//
// Unlike the direct sum, two bodies' pulls on each other are not exactly equal and
// opposite, so momentum drifts a little. Everything else that kernel promises holds: the
// same bits from SIMD and scalar code, with jobs or without, run after run.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/sim/gravity.hpp>

#include <span>
#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::sim {

/// The largest opening angle: beyond it a cell could be taken whole from inside itself.
inline constexpr f64 max_theta = 1.0;

/// The work of one evaluation.
struct TreeStats {
    u32 nodes = 0;  ///< cells of the tree
    u32 groups = 0; ///< groups of targets
    u64 pairs = 0;  ///< pulls of a source on a target
    u64 cells = 0;  ///< pulls of a whole cell on a target

    /// The same work in pulls of a source on a target: a cell's costs about three.
    [[nodiscard]] u64 pulls() const noexcept { return pairs + 3 * cells; }
};

class GravityTree {
public:
    /// Fills `out[i]` with the acceleration at `targets[i]` (m/s^2), as
    /// gravity_accelerations() does, to the accuracy `theta` (0 to max_theta) gives. With
    /// theta 0, or positions that are not finite, it is gravity_accelerations().
    void accelerations(const GravitySources& sources, std::span<const dvec3> targets,
                       std::span<dvec3> out, f64 softening, f64 theta, JobSystem* jobs = nullptr,
                       GravityKernel kernel = GravityKernel::Best);

    /// The latest evaluation's work.
    [[nodiscard]] const TreeStats& stats() const noexcept { return stats_; }

private:
    /// Points in Morton (Z) order: neighbours in the order are neighbours in space, and
    /// every octree cell is a run of it.
    struct Order {
        struct Entry {
            u64 key = 0;
            u32 index = 0;
        };
        std::vector<Entry> entries, scratch;

        /// Sorts the entries by key; equal keys keep their order.
        void sort();
        /// Whether the entries [begin, end) can be split: their keys are not all the same.
        [[nodiscard]] bool splits(u32 begin, u32 end) const noexcept;
        /// Splits them into octants of the smallest cell that holds them all: calls
        /// each(begin, end) for each that is not empty, at least twice.
        template <class Each>
        void split(u32 begin, u32 end, Each&& each) const;
    };

    struct Node {
        u32 begin = 0; ///< its sources, in order
        u32 end = 0;
        u32 first_child = 0;
        u32 child_count = 0;       ///< 0: a leaf
        dvec3 low{0.0}, high{0.0}; ///< the box round its sources
        dvec3 centre{0.0};         ///< of mass
        f64 gm = 0.0;
        /// Second moments about the centre: sums of gm x x, gm y y, gm z z, gm x y, ...
        f64 xx = 0.0, yy = 0.0, zz = 0.0, xy = 0.0, xz = 0.0, yz = 0.0;
        f64 reach = 0.0; ///< taken whole from farther than this from its centre
    };

    /// A run of the targets' order, and the box round it.
    struct Group {
        u32 begin = 0;
        u32 end = 0;
        dvec3 middle{0.0}, half{0.0};
    };

    /// Cells taken whole, as a structure of arrays padded like GravitySources.
    struct Cells {
        std::vector<f64> x, y, z, gm, xx, yy, zz, xy, xz, yz;
        usize count = 0;

        void fill(std::span<const Node> nodes, std::span<const u32> taken);
        [[nodiscard]] usize padded_size() const noexcept { return x.size(); }
    };

    /// A thread's working memory.
    struct Scratch {
        std::vector<u32> stack;
        std::vector<u32> whole;  ///< the cells a group takes whole
        std::vector<u32> opened; ///< the leaves it opens
        Cells cells;
        GravitySources sources;
        u64 pair_pulls = 0, cell_pulls = 0;
    };

    bool build(const GravitySources& sources, f64 theta);
    bool group_targets(std::span<const dvec3> targets);
    void grow(u32 node);
    void add_groups(u32 begin, u32 end);
    void pull_group(const Group& group, f64 softening, GravityKernel kernel, Scratch& scratch);

    Order source_order_, target_order_;
    std::vector<dvec3> positions_; ///< the sources', in order
    std::vector<f64> gms_;
    std::vector<Node> nodes_;             ///< the root first, children after their parents
    std::vector<dvec3> target_positions_; ///< the targets', in order
    std::vector<dvec3> target_pulls_;
    std::vector<Group> groups_;
    std::vector<Scratch> scratch_; ///< by thread
    TreeStats stats_;
};

/// How far a tree's pulls are from the direct sum's.
struct TreeError {
    usize samples = 0; ///< targets compared
    f64 typical = 0.0; ///< the root mean square of the errors, over that of the pulls
    f64 worst = 0.0;   ///< the largest error of one target, over the pull on it
};

/// Compares the pulls `tree` gives with the direct sum's, on about `samples` of the
/// targets, spread evenly (all, if there are no more). The tree does every target, as in a
/// run: its groups, and so its errors, are those of the run.
[[nodiscard]] TreeError compare_with_direct(GravityTree& tree, const GravitySources& sources,
                                            std::span<const dvec3> targets, f64 softening,
                                            f64 theta, usize samples, JobSystem* jobs = nullptr);

} // namespace plato::sim
