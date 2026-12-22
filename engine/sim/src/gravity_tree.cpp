#include <plato/core/assert.hpp>
#include <plato/core/jobs.hpp>
#include <plato/sim/gravity_tree.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>

#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#define PLATO_GRAVITY_SSE2 1
#else
#define PLATO_GRAVITY_SSE2 0
#endif

namespace plato::sim {

namespace {

constexpr usize lanes = GravitySources::lanes;
/// Sources in a leaf, at most (more only if they share a place). This and the next were
/// chosen by measurement (ADR 0033); the time hardly changes from half to twice either.
constexpr u32 leaf_sources = 8;
/// Targets in a group, at most (likewise).
constexpr u32 group_targets_most = 64;
/// Cells with no more sources than this are not taken whole: the sources are as cheap.
constexpr u32 always_open = 2;
/// Fewer targets than this are not worth jobs.
constexpr usize parallel_targets = 128;

/// Bits of a key per axis: cells down to 2^-21 of the whole cloud's size.
constexpr u32 key_bits = 21;

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// The low 21 bits of `v`, two zeros after each.
u64 spread(u64 v) {
    v &= 0x1fffffULL;
    v = (v | (v << 32U)) & 0x1f00000000ffffULL;
    v = (v | (v << 16U)) & 0x1f0000ff0000ffULL;
    v = (v | (v << 8U)) & 0x100f00f00f00f00fULL;
    v = (v | (v << 4U)) & 0x10c30c30c30c30c3ULL;
    v = (v | (v << 2U)) & 0x1249249249249249ULL;
    return v;
}

/// The cube round some points, as Morton keys divide it.
struct KeySpace {
    dvec3 low{0.0};
    f64 scale = 0.0; ///< cells per metre

    /// False if a point is not finite, or they are too far apart for doubles.
    template <class At>
    bool cover(usize count, const At& at) {
        low = dvec3(std::numeric_limits<f64>::max());
        dvec3 high(std::numeric_limits<f64>::lowest());
        for (usize i = 0; i < count; ++i) {
            const dvec3 p = at(i);
            if (!finite(p)) {
                return false;
            }
            low = glm::min(low, p);
            high = glm::max(high, p);
        }
        const dvec3 size = high - low;
        const f64 largest = std::max({size.x, size.y, size.z});
        if (!std::isfinite(largest)) {
            return false;
        }
        scale = largest > 0.0 ? static_cast<f64>(1U << key_bits) / largest : 0.0;
        if (!std::isfinite(scale)) {
            scale = 0.0; // closer together than doubles can divide: one cell
        }
        return true;
    }

    [[nodiscard]] u64 key(const dvec3& p) const {
        const auto cell = [this](f64 offset) {
            constexpr f64 last = static_cast<f64>((1U << key_bits) - 1U);
            return static_cast<u64>(std::min(offset * scale, last));
        };
        const dvec3 offset = p - low;
        return (spread(cell(offset.x)) << 2U) | (spread(cell(offset.y)) << 1U) |
               spread(cell(offset.z));
    }
};

// --- The cells' kernel -----------------------------------------------------------------
//
// The pull of a cell of mass gm at d from the target, its second moments S about its
// centre of mass, softened exactly as each source's pull is, to second order in the
// cell's size:
//
//   s = 1 / sqrt(|d|^2 + eps^2)
//   a = d (gm s^3 + 15/2 (d.S d) s^7 - 3/2 tr(S) s^5) - 3 (S d) s^5
//
// Written once, for two lanes at a time. The scalar pair does what the SSE2 one does, in
// the same order, so the bits agree.

struct ScalarPair {
    f64 a = 0.0;
    f64 b = 0.0;

    static ScalarPair all(f64 v) { return {v, v}; }
    static ScalarPair load(const f64* p) { return {p[0], p[1]}; }
    [[nodiscard]] ScalarPair root() const { return {std::sqrt(a), std::sqrt(b)}; }
    [[nodiscard]] f64 sum() const { return a + b; }
    friend ScalarPair operator+(ScalarPair l, ScalarPair r) { return {l.a + r.a, l.b + r.b}; }
    friend ScalarPair operator-(ScalarPair l, ScalarPair r) { return {l.a - r.a, l.b - r.b}; }
    friend ScalarPair operator*(ScalarPair l, ScalarPair r) { return {l.a * r.a, l.b * r.b}; }
    friend ScalarPair operator/(ScalarPair l, ScalarPair r) { return {l.a / r.a, l.b / r.b}; }
};

#if PLATO_GRAVITY_SSE2
struct Sse2Pair {
    __m128d v;

    static Sse2Pair all(f64 value) { return {_mm_set1_pd(value)}; }
    static Sse2Pair load(const f64* p) { return {_mm_loadu_pd(p)}; }
    [[nodiscard]] Sse2Pair root() const { return {_mm_sqrt_pd(v)}; }
    [[nodiscard]] f64 sum() const {
        return _mm_cvtsd_f64(v) + _mm_cvtsd_f64(_mm_unpackhi_pd(v, v));
    }
    friend Sse2Pair operator+(Sse2Pair l, Sse2Pair r) { return {_mm_add_pd(l.v, r.v)}; }
    friend Sse2Pair operator-(Sse2Pair l, Sse2Pair r) { return {_mm_sub_pd(l.v, r.v)}; }
    friend Sse2Pair operator*(Sse2Pair l, Sse2Pair r) { return {_mm_mul_pd(l.v, r.v)}; }
    friend Sse2Pair operator/(Sse2Pair l, Sse2Pair r) { return {_mm_div_pd(l.v, r.v)}; }
};
#endif

/// The arrays of the cells a kernel reads.
struct CellArrays {
    const f64 *x, *y, *z, *gm, *xx, *yy, *zz, *xy, *xz, *yz;
    usize padded;
};

template <class Pair>
struct PairSum {
    Pair x = Pair::all(0.0);
    Pair y = Pair::all(0.0);
    Pair z = Pair::all(0.0);
};

template <class Pair>
inline void pull_cells(const CellArrays& c, usize j, Pair px, Pair py, Pair pz, Pair eps2,
                       PairSum<Pair>& a) {
    const Pair dx = Pair::load(c.x + j) - px;
    const Pair dy = Pair::load(c.y + j) - py;
    const Pair dz = Pair::load(c.z + j) - pz;
    const Pair r2 = ((dx * dx + dy * dy) + dz * dz) + eps2;
    const Pair s = Pair::all(1.0) / r2.root();
    const Pair s2 = s * s;
    const Pair s3 = s2 * s;
    const Pair s5 = s3 * s2;
    const Pair xx = Pair::load(c.xx + j);
    const Pair yy = Pair::load(c.yy + j);
    const Pair zz = Pair::load(c.zz + j);
    const Pair xy = Pair::load(c.xy + j);
    const Pair xz = Pair::load(c.xz + j);
    const Pair yz = Pair::load(c.yz + j);
    const Pair sx = (xx * dx + xy * dy) + xz * dz;
    const Pair sy = (xy * dx + yy * dy) + yz * dz;
    const Pair sz = (xz * dx + yz * dy) + zz * dz;
    const Pair along = (dx * sx + dy * sy) + dz * sz;
    const Pair trace = (xx + yy) + zz;
    const Pair f =
        Pair::load(c.gm + j) * s3 + s5 * (Pair::all(7.5) * along * s2 - Pair::all(1.5) * trace);
    const Pair g = Pair::all(3.0) * s5;
    a.x = a.x + (f * dx - g * sx);
    a.y = a.y + (f * dy - g * sy);
    a.z = a.z + (f * dz - g * sz);
}

/// Adds the cells' pulls at each target to `out`.
template <class Pair>
void add_cells(const CellArrays& cells, std::span<const dvec3> targets, std::span<dvec3> out,
               f64 softening) {
    const Pair eps2 = Pair::all(softening * softening);
    for (usize i = 0; i < targets.size(); ++i) {
        const Pair px = Pair::all(targets[i].x);
        const Pair py = Pair::all(targets[i].y);
        const Pair pz = Pair::all(targets[i].z);
        PairSum<Pair> low;
        PairSum<Pair> high;
        for (usize j = 0; j < cells.padded; j += lanes) {
            pull_cells(cells, j, px, py, pz, eps2, low);
            pull_cells(cells, j + 2, px, py, pz, eps2, high);
        }
        out[i] += dvec3(low.x.sum() + high.x.sum(), low.y.sum() + high.y.sum(),
                        low.z.sum() + high.z.sum());
    }
}

} // namespace

// --- Order -----------------------------------------------------------------------------

void GravityTree::Order::sort() {
    constexpr u32 digit_bits = 11;
    constexpr u32 digits = 1U << digit_bits;
    constexpr u32 passes = (3 * key_bits + digit_bits - 1) / digit_bits;
    // A least-significant-digit radix sort, every digit counted in one go.
    std::array<std::array<u32, digits>, passes> counts{};
    for (const Entry& entry : entries) {
        for (u32 pass = 0; pass < passes; ++pass) {
            ++counts[pass][(entry.key >> (pass * digit_bits)) & (digits - 1U)];
        }
    }
    scratch.resize(entries.size());
    for (u32 pass = 0; pass < passes; ++pass) {
        auto& count = counts[pass];
        if (std::ranges::any_of(count, [&](u32 n) { return n == entries.size(); })) {
            continue; // every key has the same digit here
        }
        u32 before = 0;
        for (u32& n : count) {
            const u32 here = n;
            n = before;
            before += here;
        }
        for (const Entry& entry : entries) {
            scratch[count[(entry.key >> (pass * digit_bits)) & (digits - 1U)]++] = entry;
        }
        entries.swap(scratch);
    }
}

bool GravityTree::Order::splits(u32 begin, u32 end) const noexcept {
    return entries[begin].key != entries[end - 1].key;
}

template <class Each>
void GravityTree::Order::split(u32 begin, u32 end, Each&& each) const {
    // The first and last keys differ first at the level that splits the cell.
    const u64 differ = entries[begin].key ^ entries[end - 1].key;
    PLATO_ASSERT(differ != 0);
    const auto highest = 63U - static_cast<u32>(std::countl_zero(differ));
    const u32 shift = highest / 3U * 3U;
    u32 at = begin;
    while (at < end) {
        const u64 octant = entries[at].key >> shift;
        const auto next = std::partition_point(
            entries.begin() + at, entries.begin() + end,
            [octant, shift](const Entry& entry) { return entry.key >> shift == octant; });
        const auto stop = static_cast<u32>(next - entries.begin());
        each(at, stop);
        at = stop;
    }
}

// --- The tree --------------------------------------------------------------------------

/// Splits a node into cells, down to the leaves.
void GravityTree::grow(u32 node) {
    const u32 begin = nodes_[node].begin;
    const u32 end = nodes_[node].end;
    if (end - begin <= leaf_sources || !source_order_.splits(begin, end)) {
        return;
    }
    const auto first = static_cast<u32>(nodes_.size());
    source_order_.split(begin, end, [this](u32 from, u32 to) {
        Node child;
        child.begin = from;
        child.end = to;
        nodes_.push_back(child);
    });
    const auto count = static_cast<u32>(nodes_.size()) - first;
    nodes_[node].first_child = first;
    nodes_[node].child_count = count;
    for (u32 child = first; child < first + count; ++child) {
        grow(child);
    }
}

/// False if a position is not finite.
bool GravityTree::build(const GravitySources& sources, f64 theta) {
    const auto at = [&sources](usize k) {
        return dvec3(sources.x()[k], sources.y()[k], sources.z()[k]);
    };
    nodes_.clear();
    KeySpace space;
    if (!space.cover(sources.size(), at)) {
        return false;
    }
    auto& entries = source_order_.entries;
    entries.clear();
    for (usize k = 0; k < sources.size(); ++k) {
        if (sources.gm()[k] != 0.0) { // the others pull nothing
            entries.push_back({.key = space.key(at(k)), .index = static_cast<u32>(k)});
        }
    }
    if (entries.empty()) {
        return true;
    }
    source_order_.sort();
    positions_.resize(entries.size());
    gms_.resize(entries.size());
    for (usize i = 0; i < entries.size(); ++i) {
        positions_[i] = at(entries[i].index);
        gms_[i] = sources.gm()[entries[i].index];
    }

    Node root;
    root.end = static_cast<u32>(entries.size());
    nodes_.push_back(root);
    grow(0);

    // From the leaves up: children come after their parents.
    const auto add_moment = [](Node& node, const dvec3& d, f64 gm) {
        node.xx += gm * d.x * d.x;
        node.yy += gm * d.y * d.y;
        node.zz += gm * d.z * d.z;
        node.xy += gm * d.x * d.y;
        node.xz += gm * d.x * d.z;
        node.yz += gm * d.y * d.z;
    };
    for (usize n = nodes_.size(); n-- > 0;) {
        Node& node = nodes_[n];
        // Centres are summed from a source nearby, not the origin: far from it, sums of
        // positions would round away the cell's size.
        const dvec3 beside = positions_[node.begin];
        dvec3 moment(0.0);
        if (node.child_count == 0) {
            node.low = node.high = beside;
            for (u32 i = node.begin; i < node.end; ++i) {
                node.low = glm::min(node.low, positions_[i]);
                node.high = glm::max(node.high, positions_[i]);
                node.gm += gms_[i];
                moment += gms_[i] * (positions_[i] - beside);
            }
            node.centre = beside + moment / node.gm;
            for (u32 i = node.begin; i < node.end; ++i) {
                add_moment(node, positions_[i] - node.centre, gms_[i]);
            }
        } else {
            const std::span children(nodes_.data() + node.first_child, node.child_count);
            node.low = children[0].low;
            node.high = children[0].high;
            for (const Node& child : children) {
                node.low = glm::min(node.low, child.low);
                node.high = glm::max(node.high, child.high);
                node.gm += child.gm;
                moment += child.gm * (child.centre - beside);
            }
            node.centre = beside + moment / node.gm;
            for (const Node& child : children) {
                add_moment(node, child.centre - node.centre, child.gm);
                node.xx += child.xx;
                node.yy += child.yy;
                node.zz += child.zz;
                node.xy += child.xy;
                node.xz += child.xz;
                node.yz += child.yz;
            }
        }
        // Barnes (1994): the cell's size over theta, and how far its mass is off its
        // middle. With theta at most 1, nothing inside the cell is that far from it.
        const dvec3 size = node.high - node.low;
        const dvec3 middle = node.low + 0.5 * size;
        node.reach = std::max({size.x, size.y, size.z}) / theta + glm::length(node.centre - middle);
    }
    return true;
}

void GravityTree::add_groups(u32 begin, u32 end) {
    if (end - begin > group_targets_most && target_order_.splits(begin, end)) {
        target_order_.split(begin, end, [this](u32 from, u32 to) { add_groups(from, to); });
        return;
    }
    dvec3 low = target_positions_[begin];
    dvec3 high = low;
    for (u32 i = begin + 1; i < end; ++i) {
        low = glm::min(low, target_positions_[i]);
        high = glm::max(high, target_positions_[i]);
    }
    const dvec3 half = 0.5 * (high - low);
    groups_.push_back({.begin = begin, .end = end, .middle = low + half, .half = half});
}

/// False if a target is not finite.
bool GravityTree::group_targets(std::span<const dvec3> targets) {
    groups_.clear();
    KeySpace space;
    if (!space.cover(targets.size(), [targets](usize i) { return targets[i]; })) {
        return false;
    }
    auto& entries = target_order_.entries;
    entries.resize(targets.size());
    for (usize i = 0; i < targets.size(); ++i) {
        entries[i] = {.key = space.key(targets[i]), .index = static_cast<u32>(i)};
    }
    target_order_.sort();
    target_positions_.resize(targets.size());
    target_pulls_.resize(targets.size());
    for (usize i = 0; i < targets.size(); ++i) {
        target_positions_[i] = targets[entries[i].index];
    }
    add_groups(0, static_cast<u32>(targets.size()));
    return true;
}

void GravityTree::Cells::fill(std::span<const Node> nodes, std::span<const u32> taken) {
    count = taken.size();
    const usize padded = (count + lanes - 1) / lanes * lanes;
    for (auto* array : {&x, &y, &z, &gm, &xx, &yy, &zz, &xy, &xz, &yz}) {
        array->resize(padded);
    }
    for (usize i = 0; i < padded; ++i) {
        // Padding: the last cell again, of no mass, so never at a target's own place.
        const Node& node = nodes[taken[std::min(i, count - 1)]];
        const f64 real = i < count ? 1.0 : 0.0;
        x[i] = node.centre.x;
        y[i] = node.centre.y;
        z[i] = node.centre.z;
        gm[i] = real * node.gm;
        xx[i] = real * node.xx;
        yy[i] = real * node.yy;
        zz[i] = real * node.zz;
        xy[i] = real * node.xy;
        xz[i] = real * node.xz;
        yz[i] = real * node.yz;
    }
}

void GravityTree::pull_group(const Group& group, f64 softening, GravityKernel kernel,
                             Scratch& scratch) {
    scratch.whole.clear();
    scratch.opened.clear();
    scratch.stack.assign(1, 0U);
    usize opened = 0;
    while (!scratch.stack.empty()) {
        const u32 at = scratch.stack.back();
        scratch.stack.pop_back();
        const Node& node = nodes_[at];
        const u32 count = node.end - node.begin;
        // The nearest any member of the group can be to the cell's centre of mass.
        const dvec3 away = glm::max(glm::abs(node.centre - group.middle) - group.half, dvec3(0.0));
        if (count > always_open && glm::dot(away, away) > node.reach * node.reach) {
            scratch.whole.push_back(at);
        } else if (node.child_count == 0) {
            scratch.opened.push_back(at);
            opened += count;
        } else {
            for (u32 child = node.child_count; child-- > 0;) {
                scratch.stack.push_back(node.first_child + child);
            }
        }
    }

    scratch.sources.resize(opened);
    usize next = 0;
    for (const u32 leaf : scratch.opened) {
        for (u32 i = nodes_[leaf].begin; i < nodes_[leaf].end; ++i) {
            scratch.sources.set(next++, positions_[i], gms_[i]);
        }
    }
    const u32 count = group.end - group.begin;
    const auto targets = std::span<const dvec3>(target_positions_).subspan(group.begin, count);
    const auto out = std::span<dvec3>(target_pulls_).subspan(group.begin, count);
    gravity_accelerations(scratch.sources, targets, out, softening, nullptr, kernel);
    if (!scratch.whole.empty()) {
        scratch.cells.fill(nodes_, scratch.whole);
        const Cells& c = scratch.cells;
        const CellArrays cells{c.x.data(),  c.y.data(),  c.z.data(),     c.gm.data(),
                               c.xx.data(), c.yy.data(), c.zz.data(),    c.xy.data(),
                               c.xz.data(), c.yz.data(), c.padded_size()};
#if PLATO_GRAVITY_SSE2
        if (kernel == GravityKernel::Best) {
            add_cells<Sse2Pair>(cells, targets, out, softening);
        } else {
            add_cells<ScalarPair>(cells, targets, out, softening);
        }
#else
        add_cells<ScalarPair>(cells, targets, out, softening);
#endif
    }
    scratch.pair_pulls += opened * count;
    scratch.cell_pulls += scratch.whole.size() * count;
}

void GravityTree::accelerations(const GravitySources& sources, std::span<const dvec3> targets,
                                std::span<dvec3> out, f64 softening, f64 theta, JobSystem* jobs,
                                GravityKernel kernel) {
    PLATO_ASSERT(out.size() == targets.size());
    PLATO_ASSERT(theta >= 0.0 && theta <= max_theta);
    stats_ = {};
    if (targets.empty()) {
        return;
    }
    if (!(theta > 0.0) || !build(sources, theta) || !group_targets(targets)) {
        gravity_accelerations(sources, targets, out, softening, jobs, kernel);
        stats_.pairs = u64{targets.size()} * sources.size();
        return;
    }
    if (nodes_.empty()) { // nothing pulls
        std::ranges::fill(out, dvec3(0.0));
        return;
    }

    const bool parallel =
        jobs != nullptr && targets.size() >= parallel_targets && groups_.size() > 1;
    scratch_.resize(std::max<usize>(scratch_.size(), parallel ? jobs->thread_count() : 1));
    for (Scratch& scratch : scratch_) {
        scratch.pair_pulls = scratch.cell_pulls = 0;
    }
    auto pull = [&](u32 begin, u32 end, u32 thread) {
        for (u32 g = begin; g < end; ++g) {
            pull_group(groups_[g], softening, kernel, scratch_[thread]);
        }
    };
    if (parallel) {
        jobs->parallel_for(static_cast<u32>(groups_.size()), 4, pull);
    } else {
        pull(0, static_cast<u32>(groups_.size()), 0);
    }
    for (usize i = 0; i < targets.size(); ++i) {
        out[target_order_.entries[i].index] = target_pulls_[i];
    }
    stats_.nodes = static_cast<u32>(nodes_.size());
    stats_.groups = static_cast<u32>(groups_.size());
    for (const Scratch& scratch : scratch_) {
        stats_.pairs += scratch.pair_pulls;
        stats_.cells += scratch.cell_pulls;
    }
}

TreeError compare_with_direct(GravityTree& tree, const GravitySources& sources,
                              std::span<const dvec3> targets, f64 softening, f64 theta,
                              usize samples, JobSystem* jobs) {
    if (targets.empty() || samples == 0) {
        return {};
    }
    std::vector<dvec3> pulls(targets.size());
    tree.accelerations(sources, targets, pulls, softening, theta, jobs);
    const usize step = std::max<usize>(1, targets.size() / samples);
    std::vector<dvec3> at;
    std::vector<dvec3> found;
    for (usize i = 0; i < targets.size(); i += step) {
        at.push_back(targets[i]);
        found.push_back(pulls[i]);
    }
    std::vector<dvec3> exact(at.size());
    gravity_accelerations(sources, at, exact, softening, jobs);
    TreeError error{.samples = at.size()};
    f64 errors = 0.0;
    f64 sizes = 0.0;
    for (usize i = 0; i < at.size(); ++i) {
        const dvec3 off = found[i] - exact[i];
        const f64 size = glm::length(exact[i]);
        errors += glm::dot(off, off);
        sizes += size * size;
        if (size > 0.0) {
            error.worst = std::max(error.worst, glm::length(off) / size);
        }
    }
    error.typical = sizes > 0.0 ? std::sqrt(errors / sizes) : 0.0;
    return error;
}

} // namespace plato::sim
