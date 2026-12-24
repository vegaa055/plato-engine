// The render graph's plans, without a GPU: which passes run, the barriers between them, and
// the memory transient images take turns in.
#include <plato/core/random.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "graph_plan.hpp"

using namespace plato;
using namespace plato::render;

namespace {

constexpr VkPipelineStageFlags2 color_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
constexpr VkPipelineStageFlags2 fragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr VkPipelineStageFlags2 compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

ResourceInfo imported(std::string_view name) {
    return {.name = name, .image = true, .transient = false, .aspect = VK_IMAGE_ASPECT_COLOR_BIT};
}
ResourceInfo transient(std::string_view name) {
    return {.name = name, .image = true, .transient = true, .aspect = VK_IMAGE_ASPECT_COLOR_BIT};
}
ResourceInfo buffer(std::string_view name) {
    return {.name = name, .image = false, .transient = false, .aspect = 0};
}
PlannedUse to(u32 resource, Use use, Before before = Before::Keep) {
    return {.resource = resource, .use = use, .before = before};
}
PassInfo pass(std::string_view name, std::vector<PlannedUse> uses, bool keep = false) {
    return {.name = name, .uses = std::move(uses), .keep = keep};
}

/// A whole plan, each transient image in a block of its own unless told otherwise.
struct Planned {
    std::vector<bool> runs;
    std::vector<Barriers> barriers;
    std::vector<AccessState> states;
};
Planned plan(const std::vector<PassInfo>& passes, const std::vector<ResourceInfo>& resources,
             std::vector<AccessState> states = {}) {
    const auto runs = passes_to_run(passes, resources);
    REQUIRE_MESSAGE(runs, (runs ? "" : runs.error().message));
    states.resize(resources.size());
    std::vector<u32> block_of(resources.size());
    std::vector<BlockUse> blocks(resources.size());
    for (u32 r = 0; r < resources.size(); ++r) {
        block_of[r] = r;
    }
    auto barriers = plan_barriers(passes, *runs, resources, states, block_of, blocks);
    return {.runs = *runs, .barriers = std::move(barriers), .states = std::move(states)};
}
std::string refusal(const std::vector<PassInfo>& passes,
                    const std::vector<ResourceInfo>& resources) {
    const auto runs = passes_to_run(passes, resources);
    return runs ? std::string() : runs.error().message;
}

} // namespace

TEST_CASE("a pass runs only if what it makes is wanted") {
    const std::vector<ResourceInfo> resources{imported("screen"), transient("bright"),
                                              transient("blurred"), transient("unused")};
    const std::vector<PassInfo> passes{
        pass("Bright", {to(1, Use::ColorAttachment, Before::Discard)}),
        pass("Blur", {to(1, Use::FragmentSampled), to(2, Use::ColorAttachment, Before::Discard)}),
        pass("Wasted source", {to(3, Use::ColorAttachment, Before::Discard)}),
        pass("Wasted", {to(3, Use::ColorAttachment)}),
        pass("Uploads", {}, true),
        pass("Scene", {to(0, Use::ColorAttachment, Before::Discard), to(2, Use::FragmentSampled)}),
        pass("Too late", {to(2, Use::ColorAttachment)}),
        pass("Nothing", {}),
    };
    CHECK(plan(passes, resources).runs ==
          std::vector<bool>{true, true, false, false, true, true, false, false});

    // A pass that replaces a transient image does not want what was there.
    const std::vector<PassInfo> replaced{
        pass("Lost", {to(1, Use::ColorAttachment, Before::Discard)}),
        pass("Again", {to(1, Use::ColorAttachment, Before::Discard)}),
        pass("Scene", {to(0, Use::ColorAttachment, Before::Discard), to(1, Use::FragmentSampled)})};
    CHECK(plan(replaced, resources).runs == std::vector<bool>{false, true, true});
}

TEST_CASE("uses that make no sense are refused, by name") {
    const std::vector<ResourceInfo> resources{imported("screen"), transient("light"),
                                              buffer("counts")};
    const auto has = [](const std::string& text, std::string_view part) {
        CAPTURE(text);
        CHECK(text.find(part) != std::string::npos);
    };
    has(refusal({pass("Scene", {to(1, Use::FragmentSampled)})}, resources), "'Scene', 'light'");
    has(refusal({pass("Scene", {to(1, Use::ColorAttachment)})}, resources), "put anything in it");
    has(refusal({pass("Scene", {to(0, Use::FragmentSampled), to(0, Use::ColorAttachment)})},
                resources),
        "in another way");
    has(refusal({pass("Scene", {to(2, Use::ColorAttachment)})}, resources), "only an image");
    has(refusal({pass("Scene", {to(0, Use::IndirectRead)})}, resources), "only a buffer");
    has(refusal({pass("Scene", {to(0, Use::FragmentSampled, Before::Discard)})}, resources),
        "cannot discard");
    has(refusal({pass("Show", {to(0, Use::Presented)}), pass("Scene", {to(0, Use::CopySource)})},
                resources),
        "last use");
    has(refusal({pass("Scene", {to(7, Use::FragmentSampled)})}, resources), "not in this frame");
    // Two reads of one thing are no contradiction.
    CHECK(refusal({pass("Cull", {to(2, Use::ComputeRead), to(2, Use::IndirectRead)})}, resources)
              .empty());
}

TEST_CASE("what rays go through: builds wait for moved vertices, and drawing for builds") {
    enum : u32 { vertices, structures, screen };
    const std::vector<ResourceInfo> resources{buffer("vertices"), buffer("structures"),
                                              imported("screen")};
    const std::vector<PassInfo> passes{
        pass("Skinning", {to(vertices, Use::ComputeWrite, Before::Discard)}),
        pass("Ray scene", {to(structures, Use::BuildWrite), to(vertices, Use::BuildRead)}),
        pass("Scene", {to(screen, Use::ColorAttachment, Before::Discard),
                       to(vertices, Use::VertexRead), to(structures, Use::FragmentTraced)})};
    std::vector<AccessState> states(resources.size());
    // The frame before may still trace them.
    states[structures] = {.read_stages = fragment,
                          .read_access = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR};
    const Planned planned = plan(passes, resources, states);
    CHECK(planned.runs == std::vector<bool>{true, true, true});
    constexpr VkPipelineStageFlags2 build =
        VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    const auto has = [&](u32 before, VkPipelineStageFlags2 from, VkPipelineStageFlags2 to_stage,
                         VkAccessFlags2 access) {
        const Barriers& barriers = planned.barriers[before];
        return (barriers.from_stages & from) == from && (barriers.to_stages & to_stage) != 0 &&
               (barriers.to_access & access) == access;
    };
    CHECK(has(1, compute, build, VK_ACCESS_2_SHADER_READ_BIT));
    CHECK(has(1, fragment, build, 0));
    CHECK(has(2, build, fragment, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR));
    CHECK(to_string(Use::FragmentTraced) == "traced by fragments");
}

TEST_CASE("a frame as the renderer draws it: the same barriers as by hand") {
    enum : u32 { screen, depth, shadows, sky, pixels };
    std::vector<ResourceInfo> resources{imported("screen"), transient("depth"), imported("shadows"),
                                        imported("sky"), buffer("pixels")};
    resources[depth].aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    resources[shadows].aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    const std::vector<PassInfo> passes{
        pass("Shadows", {to(shadows, Use::DepthAttachment, Before::Discard)}),
        pass("Scene", {to(screen, Use::ColorAttachment, Before::Discard),
                       to(depth, Use::DepthAttachment, Before::Discard),
                       to(sky, Use::FragmentSampled), to(shadows, Use::FragmentSampled)}),
        pass("Overlay", {to(screen, Use::ColorAttachment)}),
        pass("Capture",
             {to(screen, Use::CopySource), to(pixels, Use::CopyTarget, Before::Discard)}),
        pass("After", {to(screen, Use::Presented), to(pixels, Use::HostRead)}, true)};
    std::vector<AccessState> states(resources.size());
    states[screen].write_stages = color_stage; // the acquire semaphore
    states[sky] = {.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   .write_stages = color_stage,
                   .write_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   .read_stages = fragment,
                   .read_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
    const Planned planned = plan(passes, resources, states);

    CHECK(planned.barriers[0].images.size() == 1);
    const Barriers& scene = planned.barriers[1];
    REQUIRE(scene.images.size() == 3); // the sky is as it was: no barrier
    CHECK(scene.images[0] == ImageBarrier{.resource = screen,
                                          .from_stages = color_stage,
                                          .from_access = VK_ACCESS_2_NONE,
                                          .to_stages = color_stage,
                                          .to_access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                                                       VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                          .from_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                                          .to_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL});
    CHECK(scene.images[1].resource == depth);
    CHECK(scene.images[2] ==
          ImageBarrier{.resource = shadows,
                       .from_stages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                       .from_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                       .to_stages = fragment,
                       .to_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                       .from_layout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                       .to_layout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL});
    const Barriers& overlay = planned.barriers[2];
    REQUIRE(overlay.images.size() == 1);
    CHECK(overlay.images[0].from_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    CHECK(overlay.images[0].from_access == VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    CHECK(planned.barriers[3].images.size() == 1);
    CHECK_FALSE(planned.barriers[3].memory()); // nothing used the buffer before
    const Barriers& after = planned.barriers[4];
    REQUIRE(after.images.size() == 1);
    CHECK(after.images[0].to_layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    CHECK(after.images[0].from_stages == VK_PIPELINE_STAGE_2_COPY_BIT);
    CHECK(after.from_access == VK_ACCESS_2_TRANSFER_WRITE_BIT);
    CHECK(after.to_stages == VK_PIPELINE_STAGE_2_HOST_BIT);
    CHECK(planned.states[screen].layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
}

TEST_CASE("reads after a write share one barrier, and the next write waits for them all") {
    const std::vector<ResourceInfo> resources{imported("light"), imported("screen")};
    const std::vector<PassInfo> passes{
        pass("Draw", {to(0, Use::ColorAttachment, Before::Discard)}),
        pass("Sample", {to(0, Use::FragmentSampled), to(1, Use::ColorAttachment)}),
        pass("Measure", {to(0, Use::ComputeSampled)}, true),
        pass("Draw again", {to(0, Use::ColorAttachment)})};
    const Planned planned = plan(passes, resources);
    REQUIRE(planned.barriers[1].images.size() == 2);
    CHECK(planned.barriers[1].images[0].to_stages == (fragment | compute));
    CHECK(planned.barriers[2].empty());
    REQUIRE(planned.barriers[3].images.size() == 1);
    CHECK((planned.barriers[3].images[0].from_stages & (fragment | compute)) ==
          (fragment | compute));
}

TEST_CASE("images whose passes do not overlap take turns in memory") {
    const auto need = [](u64 size, u32 first, u32 last, u32 types = ~0U) {
        return MemoryNeed{.size = size,
                          .alignment = 256,
                          .type_bits = types,
                          .life = {.first = first, .last = last}};
    };
    // A chain, each used by the pass that makes it and the next.
    const std::vector<MemoryNeed> chain{need(100, 0, 1), need(50, 1, 2), need(25, 2, 3),
                                        need(80, 3, 4)};
    const MemoryPlan shared = share_memory(chain);
    u64 total = 0;
    for (const MemoryBlock& block : shared.blocks) {
        total += block.size;
    }
    CHECK(total == 100 + 50 + 25); // of 255: the last is where the first was
    CHECK(shared.block_of[3] == shared.block_of[0]);
    for (usize a = 0; a < chain.size(); ++a) {
        for (usize b = a + 1; b < chain.size(); ++b) {
            CHECK_FALSE((shared.block_of[a] == shared.block_of[b] &&
                         chain[a].life.overlaps(chain[b].life)));
        }
    }
    // Of one size, as a blur's: two blocks do for any number.
    CHECK(share_memory(std::vector{need(100, 0, 1), need(100, 1, 2), need(100, 2, 3),
                                   need(100, 3, 4), need(100, 4, 5)})
              .blocks.size() == 2);
    // Not where no memory suits both.
    CHECK(share_memory(std::vector{need(100, 0, 1, 1), need(100, 2, 3, 2)}).blocks.size() == 2);
    CHECK(share_memory(std::vector{need(100, 0, 1, 3), need(100, 2, 3, 2)}).blocks[0].type_bits ==
          2);
    CHECK(share_memory({}).blocks.empty());
}

namespace {

// A model of what the GPU may do, apart from the planner's: what each barrier orders and
// makes visible (the Vulkan specification's chapter on synchronisation), one memory at a time.
struct Memory {
    struct Done {
        VkPipelineStageFlags2 stages = 0;
        VkPipelineStageFlags2 after = 0; ///< stages that a barrier has put after it
    };
    std::optional<Done> write;
    VkAccessFlags2 written = 0;
    bool available = true;
    std::vector<std::pair<VkPipelineStageFlags2, VkAccessFlags2>> visible;
    std::vector<Done> reads;
    u32 holds = ~0U; ///< the image whose contents are there

    static void order(Done& done, VkPipelineStageFlags2 from, VkPipelineStageFlags2 to) {
        if ((from & (done.stages | done.after)) != 0) {
            done.after |= to;
        }
    }
    void flush(VkPipelineStageFlags2 from, VkAccessFlags2 access) {
        available =
            available || !write || ((write->stages & ~from) == 0 && (written & ~access) == 0);
    }
    /// All stages of everything done so far are in `from`, directly or through a barrier.
    [[nodiscard]] bool all_before(VkPipelineStageFlags2 from) const {
        const auto before = [&](const Done& done) {
            return (done.stages & ~from) == 0 || (done.after & from) != 0;
        };
        return (!write || before(*write)) && std::ranges::all_of(reads, before);
    }
    void barrier(VkPipelineStageFlags2 from, VkAccessFlags2 from_access, VkPipelineStageFlags2 to,
                 VkAccessFlags2 to_access) {
        flush(from, from_access);
        if (write) {
            const bool ordered = (from & (write->stages | write->after)) != 0;
            order(*write, from, to);
            if (ordered && available) {
                visible.emplace_back(to, to_access);
            }
        }
        for (Done& read : reads) {
            order(read, from, to);
        }
    }
    [[nodiscard]] std::string read(VkPipelineStageFlags2 stages, VkAccessFlags2 access) {
        if (write) {
            for (VkPipelineStageFlags2 s = 1; s != 0 && s <= stages; s <<= 1) {
                for (VkAccessFlags2 a = 1; a != 0 && a <= access; a <<= 1) {
                    if ((stages & s) != 0 && (access & a) != 0 &&
                        std::ranges::none_of(visible, [&](const auto& v) {
                            return (v.first & s) != 0 && (v.second & a) != 0;
                        })) {
                        return "a read does not see the last write";
                    }
                }
            }
        }
        reads.push_back({.stages = stages, .after = 0});
        return {};
    }
    [[nodiscard]] std::string overwrite(VkPipelineStageFlags2 stages, VkAccessFlags2 access) {
        const auto before = [&](const Done& done) { return (stages & ~done.after) == 0; };
        if ((write && (!before(*write) || !available)) || !std::ranges::all_of(reads, before)) {
            return "a write does not wait for what is before it";
        }
        write = Done{.stages = stages, .after = 0};
        written = access & (VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
        available = false;
        visible.clear();
        reads.clear();
        return {};
    }
};

struct Model {
    std::vector<Memory> memories;       ///< by resource, or block + 1000 for transient ones
    std::vector<VkImageLayout> layouts; ///< by resource

    std::string apply(const Barriers& barriers, const std::vector<usize>& memory_of) {
        // At once: every image's change of layout waits for what the memory barrier flushes.
        for (const ImageBarrier& b : barriers.images) {
            Memory& memory = memories[memory_of[b.resource]];
            if (barriers.memory()) {
                memory.flush(barriers.from_stages, barriers.from_access);
            }
            if (memory.holds == b.resource || memory.holds == ~0U) {
                memory.flush(b.from_stages, b.from_access);
            }
            if (b.from_layout != VK_IMAGE_LAYOUT_UNDEFINED &&
                b.from_layout != layouts[b.resource]) {
                return "a barrier from a layout the image is not in";
            }
            if (b.from_layout == b.to_layout) {
                memory.barrier(b.from_stages, b.from_access, b.to_stages, b.to_access);
                continue;
            }
            if (!memory.all_before(b.from_stages) || !memory.available) {
                return "a change of layout does not wait for what is before it";
            }
            layouts[b.resource] = b.to_layout;
            if (b.from_layout == VK_IMAGE_LAYOUT_UNDEFINED) {
                memory.holds = b.resource;
            }
            memory.write = Memory::Done{.stages = b.to_stages, .after = b.to_stages};
            memory.written = 0;
            memory.available = true;
            memory.visible = {{b.to_stages, b.to_access}};
            memory.reads.clear();
        }
        if (barriers.memory()) {
            for (Memory& memory : memories) {
                memory.barrier(barriers.from_stages, barriers.from_access, barriers.to_stages,
                               barriers.to_access);
            }
        }
        return {};
    }
};

} // namespace

TEST_CASE("random frames: every use sees what was written before it, and in the right layout") {
    constexpr std::array image_uses{Use::ColorAttachment, Use::FragmentSampled, Use::ComputeSampled,
                                    Use::ComputeImage,    Use::CopySource,      Use::CopyTarget};
    constexpr std::array depth_uses{Use::DepthAttachment, Use::DepthTested, Use::FragmentSampled,
                                    Use::ComputeSampled};
    constexpr std::array buffer_uses{Use::VertexRead,   Use::FragmentRead, Use::ComputeRead,
                                     Use::ComputeWrite, Use::IndirectRead, Use::CopySource,
                                     Use::CopyTarget};
    Pcg32 random(71);
    const auto below = [&](usize n) {
        return static_cast<usize>(random.uniform(0.0, static_cast<f64>(n) - 1e-9));
    };
    usize barriers_seen = 0;
    usize shared_seen = 0;
    usize dropped_seen = 0;
    for (int trial = 0; trial < 3000; ++trial) {
        // In every other frame transient images are used for a few passes only, as real ones
        // are, so that they take turns in memory.
        const bool brief = trial % 2 == 1;
        std::vector<ResourceInfo> resources;
        const usize count = 2 + below(6);
        for (usize r = 0; r < count; ++r) {
            const usize kind = below(4);
            resources.push_back({.name = "r",
                                 .image = kind != 3,
                                 .transient = kind == 0 || (kind == 1 && below(2) == 0),
                                 .aspect = kind == 3 ? VkImageAspectFlags{0}
                                           : below(3) == 0
                                               ? VkImageAspectFlags{VK_IMAGE_ASPECT_DEPTH_BIT}
                                               : VkImageAspectFlags{VK_IMAGE_ASPECT_COLOR_BIT}});
        }
        std::vector<PassInfo> passes;
        std::vector<bool> filled(count, false);
        const usize length = 2 + below(8);
        std::vector<usize> from(count);
        for (usize& first : from) {
            first = below(length);
        }
        for (usize p = 0; p < length; ++p) {
            PassInfo& made = passes.emplace_back();
            made.name = "p";
            made.keep = below(4) == 0;
            for (u32 r = 0; r < count; ++r) {
                const ResourceInfo& info = resources[r];
                const bool away = brief && info.transient && (p < from[r] || p > from[r] + 2);
                if (away || below(3) == 0) {
                    continue;
                }
                Use use = !info.image ? buffer_uses[below(buffer_uses.size())]
                          : (info.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0
                              ? depth_uses[below(depth_uses.size())]
                              : image_uses[below(image_uses.size())];
                if (info.transient && !filled[r]) {
                    use = (info.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0 ? Use::DepthAttachment
                                                                         : Use::ColorAttachment;
                }
                const bool writes = access_of(use, info.aspect).writes;
                const bool discard = writes && (!filled[r] || below(2) == 0);
                made.uses.push_back(to(r, use, discard ? Before::Discard : Before::Keep));
                filled[r] = filled[r] || writes;
            }
        }
        const auto runs = passes_to_run(passes, resources);
        REQUIRE_MESSAGE(runs, (runs ? "" : runs.error().message));
        dropped_seen += static_cast<usize>(std::ranges::count(*runs, false));
        const std::vector<Lifetime> lives = lifetimes(passes, *runs, count);
        std::vector<MemoryNeed> needs;
        std::vector<u32> needed;
        for (u32 r = 0; r < count; ++r) {
            if (resources[r].transient && lives[r].used()) {
                needs.push_back({.size = 1 + below(100), .life = lives[r]});
                needed.push_back(r);
            }
        }
        const MemoryPlan memory = share_memory(needs);
        std::vector<u32> block_of(count, 0);
        std::vector<BlockUse> blocks(memory.blocks.size());
        std::vector<usize> memory_of(count);
        for (usize r = 0; r < count; ++r) {
            memory_of[r] = r;
        }
        for (usize i = 0; i < needed.size(); ++i) {
            block_of[needed[i]] = memory.block_of[i];
            memory_of[needed[i]] = count + memory.block_of[i];
        }
        for (u32 b = 0; b < blocks.size(); ++b) {
            blocks[b].shared = std::ranges::count(memory.block_of, b) > 1;
            shared_seen += blocks[b].shared ? 1U : 0U;
        }

        Model model{.memories = std::vector<Memory>(count + blocks.size()),
                    .layouts = std::vector<VkImageLayout>(count, VK_IMAGE_LAYOUT_UNDEFINED)};
        std::vector<AccessState> states(count);
        std::string wrong;
        for (int frame = 0; frame < 3 && wrong.empty(); ++frame) {
            const auto barriers = plan_barriers(passes, *runs, resources, states, block_of, blocks);
            for (usize p = 0; p < passes.size() && wrong.empty(); ++p) {
                if (!(*runs)[p]) {
                    CHECK(barriers[p].empty());
                    continue;
                }
                barriers_seen += barriers[p].images.size() + (barriers[p].memory() ? 1U : 0U);
                wrong = model.apply(barriers[p], memory_of);
                for (const PlannedUse& use : passes[p].uses) {
                    if (!wrong.empty()) {
                        break;
                    }
                    const Access access = access_of(use.use, resources[use.resource].aspect);
                    Memory& where = model.memories[memory_of[use.resource]];
                    if (resources[use.resource].image &&
                        model.layouts[use.resource] != access.layout) {
                        wrong = "the wrong layout";
                    } else if (resources[use.resource].transient && where.holds != use.resource) {
                        wrong = "another image is in its memory";
                    } else {
                        wrong = access.writes ? where.overwrite(access.stages, access.access)
                                              : where.read(access.stages, access.access);
                    }
                }
                if (!wrong.empty()) {
                    wrong += std::format(" (trial {}, frame {}, pass {})", trial, frame, p);
                }
            }
        }
        REQUIRE_MESSAGE(wrong.empty(), wrong);
    }
    CHECK(barriers_seen > 10'000);
    CHECK(shared_seen > 250);
    CHECK(dropped_seen > 1000);
}
