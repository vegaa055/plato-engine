// Generating voxel bodies from their definitions, with FastNoise2.
//
//   auto generator = VoxelGenerator::create(def);    // Result<VoxelGenerator>
//   for (ivec3 c : generator->chunks()) volume.put_chunk(c, generator->generate(c));
//
//   // Or all of it, in parallel on the job system's threads:
//   auto volume = generate_volume(def, &jobs);        // Result<VoxelVolume>
//
// generate() is const and thread-safe: one generator serves every worker. Noise is
// computed a whole chunk at a time (32^3 samples per field in one SIMD call), at voxel
// centres, in metres from the body's centre (the volume's origin).
//
// FastNoise2 picks the widest SIMD the CPU has (SSE2 to AVX-512). Its results can
// differ in the last bits between those, and between optimisation levels, so a voxel
// right on the surface may come out differently on another machine. Voxel data that
// must match everywhere is saved, not generated again.
#pragma once

#include <plato/core/result.hpp>
#include <plato/voxel/volume.hpp>
#include <plato/voxel/voxel_body.hpp>

#include <memory>
#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::voxel {

class VoxelGenerator {
public:
    /// Fails, saying why, for a definition validate() refuses.
    [[nodiscard]] static Result<VoxelGenerator> create(const VoxelBodyDef& def);
    ~VoxelGenerator();
    VoxelGenerator(VoxelGenerator&&) noexcept;
    VoxelGenerator& operator=(VoxelGenerator&&) noexcept;

    /// Every chunk that can hold a solid voxel: those meeting the sphere of the largest
    /// radius the noise allows.
    [[nodiscard]] std::vector<ivec3> chunks() const;
    /// The chunk's voxels. Thread-safe.
    [[nodiscard]] Chunk generate(ivec3 chunk) const;
    [[nodiscard]] const VoxelBodyDef& def() const noexcept;

private:
    struct Impl;
    explicit VoxelGenerator(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

/// Generates every chunk of the body (on `jobs`' threads, or this one if null) into a
/// new volume, leaving out chunks with no solid voxel. Every chunk is dirty.
[[nodiscard]] Result<VoxelVolume> generate_volume(const VoxelBodyDef& def, JobSystem* jobs);

} // namespace plato::voxel
