#include <plato/core/jobs.hpp>
#include <plato/core/profile.hpp>
#include <plato/voxel/generator.hpp>

#include <algorithm>
#include <cmath>

#include <FastNoise/FastNoise.h>

namespace plato::voxel {

struct VoxelGenerator::Impl {
    VoxelBodyDef def;
    FastNoise::SmartNode<FastNoise::FractalFBm> surface;
    FastNoise::SmartNode<FastNoise::Simplex> veins;
    VoxelId surface_id = empty_voxel;
    VoxelId interior_id = empty_voxel;
    VoxelId vein_id = empty_voxel;
    i32 surface_seed = 0;
    i32 vein_seed = 0;
};

VoxelGenerator::VoxelGenerator(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
VoxelGenerator::~VoxelGenerator() = default;
VoxelGenerator::VoxelGenerator(VoxelGenerator&&) noexcept = default;
VoxelGenerator& VoxelGenerator::operator=(VoxelGenerator&&) noexcept = default;

Result<VoxelGenerator> VoxelGenerator::create(const VoxelBodyDef& def) {
    if (auto valid = def.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    auto impl = std::make_unique<Impl>();
    impl->def = def;
    // Feature scale 1: positions are given in noise space (metres x frequency).
    auto simplex = FastNoise::New<FastNoise::Simplex>();
    simplex->SetScale(1.0F);
    impl->surface = FastNoise::New<FastNoise::FractalFBm>();
    impl->surface->SetSource(simplex);
    impl->surface->SetOctaveCount(static_cast<int>(def.octaves));
    impl->veins = FastNoise::New<FastNoise::Simplex>();
    impl->veins->SetScale(1.0F);
    impl->surface_id = def.id_of(def.surface);
    impl->interior_id = def.id_of(def.interior);
    impl->vein_id = def.id_of(def.vein);
    // Seeds are ints to FastNoise2; the vein field gets a different one from the surface.
    impl->surface_seed = static_cast<i32>(def.seed);
    impl->vein_seed = static_cast<i32>(def.seed ^ 0x5bd1e995U);
    return VoxelGenerator(std::move(impl));
}

const VoxelBodyDef& VoxelGenerator::def() const noexcept {
    return impl_->def;
}

std::vector<ivec3> VoxelGenerator::chunks() const {
    const VoxelBodyDef& def = impl_->def;
    const f64 reach = def.radius * (1.0 + def.roughness); // metres
    const f64 chunk_metres = def.voxel_size * chunk_size;
    const auto last = static_cast<i32>(std::floor(reach / chunk_metres));
    std::vector<ivec3> out;
    for (i32 z = -last - 1; z <= last; ++z) {
        for (i32 y = -last - 1; y <= last; ++y) {
            for (i32 x = -last - 1; x <= last; ++x) {
                // The chunk's nearest point to the centre, in metres.
                const dvec3 min = dvec3(x, y, z) * chunk_metres;
                const dvec3 nearest = glm::clamp(dvec3(0.0), min, min + chunk_metres);
                if (glm::length(nearest) <= reach) {
                    out.emplace_back(x, y, z);
                }
            }
        }
    }
    return out;
}

Chunk VoxelGenerator::generate(ivec3 chunk) const {
    PLATO_PROFILE_ZONE("Generate voxel chunk");
    const Impl& impl = *impl_;
    const VoxelBodyDef& def = impl.def;
    const dvec3 first = (dvec3(chunk_origin(chunk)) + 0.5) * def.voxel_size; // metres

    // Not thread_local, to keep them between chunks: MinGW frees a thread's thread_locals
    // before it runs their destructors, so a worker would free garbage as it exits.
    std::vector<f32> surface_noise(chunk_voxels);
    std::vector<f32> vein_noise(chunk_voxels);
    std::vector<VoxelId> voxels(chunk_voxels);

    const auto grid = [&](const auto& node, std::vector<f32>& out, f64 frequency, i32 seed) {
        const dvec3 offset = first * frequency;
        const auto step = static_cast<f32>(def.voxel_size * frequency);
        node->GenUniformGrid3D(out.data(), static_cast<f32>(offset.x), static_cast<f32>(offset.y),
                               static_cast<f32>(offset.z), chunk_size, chunk_size, chunk_size, step,
                               step, step, seed);
    };
    grid(impl.surface, surface_noise, def.frequency, impl.surface_seed);
    const bool veins = impl.vein_id != empty_voxel;
    if (veins) {
        grid(impl.veins, vein_noise, def.vein_frequency, impl.vein_seed);
    }

    for (i32 z = 0; z < chunk_size; ++z) {
        for (i32 y = 0; y < chunk_size; ++y) {
            for (i32 x = 0; x < chunk_size; ++x) {
                const u32 i = voxel_index({x, y, z});
                const dvec3 p = first + dvec3(x, y, z) * def.voxel_size;
                const f64 distance = glm::length(p);
                // fBm reaches past +-1 at times: clamp, so the reach in chunks() holds.
                const f64 noise = std::clamp(static_cast<f64>(surface_noise[i]), -1.0, 1.0);
                const f64 surface = def.radius * (1.0 + def.roughness * noise);
                VoxelId id = empty_voxel;
                if (distance < surface) {
                    id = distance > surface - def.crust_depth ? impl.surface_id : impl.interior_id;
                    if (veins && id == impl.interior_id &&
                        std::abs(static_cast<f64>(vein_noise[i])) < def.vein_width) {
                        id = impl.vein_id;
                    }
                }
                voxels[i] = id;
            }
        }
    }
    Chunk out;
    out.assign(voxels);
    return out;
}

Result<VoxelVolume> generate_volume(const VoxelBodyDef& def, JobSystem* jobs) {
    PLATO_PROFILE_ZONE("Generate voxel volume");
    auto generator = VoxelGenerator::create(def);
    if (!generator) {
        return std::unexpected(std::move(generator.error()));
    }
    const std::vector<ivec3> coords = generator->chunks();
    std::vector<Chunk> chunks(coords.size());
    auto run = [&](u32 begin, u32 end, u32 /*thread*/) {
        for (u32 i = begin; i < end; ++i) {
            chunks[i] = generator->generate(coords[i]);
        }
    };
    const auto count = static_cast<u32>(coords.size());
    if (jobs != nullptr) {
        jobs->parallel_for(count, 1, run);
    } else {
        run(0, count, 0);
    }
    VoxelVolume volume(def.voxel_size);
    for (usize i = 0; i < coords.size(); ++i) {
        if (!chunks[i].empty()) {
            volume.put_chunk(coords[i], std::move(chunks[i]));
        }
    }
    return volume;
}

} // namespace plato::voxel
