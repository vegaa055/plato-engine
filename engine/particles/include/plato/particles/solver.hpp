// ParticleSolver: moves clouds of particles on the GPU (ADR 0034).
//
//   auto solver = ParticleSolver::create(device).value();
//   const CloudId cloud = solver.add(start, {.step = 0.05, .softening = 1.0}, first).value();
//   ...each frame, before drawing:
//   solver.advance(cloud, steps);          // sim::ParticleRun::pending
//   view.places = solver.view(cloud).places; ...
//
// It submits its own work to the graphics queue, apart from the renderer's frames, so
// particles go on while nothing is drawn, and a program with no window can use it. The
// renderer's next submission on the same queue sees the finished steps: each submission
// here ends with the barrier for it. Use it only from the thread that draws.
//
// Never more than a few submissions are under way: past that advance() waits for the GPU,
// so work cannot pile up. A long run of steps is split over submissions, none of them long
// enough for the system to think the GPU has hung.
//
// The same start and steps give the same particles on the same GPU and driver. Another
// GPU may round differently, and chaos does the rest: nothing that must be reproducible
// may depend on them.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/render/particles.hpp>
#include <plato/sim/particles.hpp>

#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace plato::rhi {
class Device;
}

namespace plato::particles {

using CloudId = u64; ///< never 0, never used twice

struct CloudSettings {
    f64 step = 0.0;      ///< s
    f64 softening = 0.0; ///< of the particles' own pull, m
};

/// A particle read back from the GPU.
struct ParticleState {
    dvec3 position{0.0};
    dvec3 velocity{0.0};
    dvec3 acceleration{0.0};
};

struct SolverStats {
    f64 step_ms = 0.0;   ///< GPU time of a step in the latest finished submission
    f64 waited_ms = 0.0; ///< the latest advance()'s wait for the GPU
    u64 steps = 0;       ///< taken so far, of all clouds
    u64 submissions = 0;
};

class ParticleSolver {
public:
    /// `device` must outlive it. `shader_directory`: where particle_drift.spv and
    /// particle_pull.spv are; empty: "shaders" next to the executable. Fails without compiled
    /// shaders.
    [[nodiscard]] static Result<ParticleSolver>
    create(const rhi::Device& device, const std::filesystem::path& shader_directory = {});

    /// Waits for the GPU to finish everything.
    ~ParticleSolver();
    ParticleSolver(ParticleSolver&& other) noexcept;
    ParticleSolver& operator=(ParticleSolver&& other) noexcept;
    ParticleSolver(const ParticleSolver&) = delete;
    ParticleSolver& operator=(const ParticleSolver&) = delete;

    /// Uploads a cloud and works out its first accelerations, with `first` outside it.
    [[nodiscard]] Result<CloudId> add(const sim::ParticleStart& start,
                                      const CloudSettings& settings,
                                      const sim::ParticleStep& first);
    /// Waits for the GPU (frames may be drawing it), then frees it.
    void remove(CloudId cloud);
    [[nodiscard]] bool has(CloudId cloud) const noexcept;

    /// Takes the steps, in order.
    [[nodiscard]] Result<> advance(CloudId cloud, std::span<const sim::ParticleStep> steps);

    /// The cloud's buffers, count and scale, for a frame drawn after this; the rest of
    /// the view is the caller's.
    [[nodiscard]] render::ParticleView view(CloudId cloud) const;
    /// Where the particles are, in the order they were given. Waits for the GPU: for tests
    /// and tools.
    [[nodiscard]] Result<std::vector<ParticleState>> read_back(CloudId cloud);

    [[nodiscard]] SolverStats stats() const noexcept;

private:
    struct Impl;
    explicit ParticleSolver(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace plato::particles
