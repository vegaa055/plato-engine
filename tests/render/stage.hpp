// What tests that draw meshes on a real (headless) device draw.
#pragma once

#include <plato/geometry/meshlets.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/buffer_heap.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/texture_table.hpp>
#include <plato/rhi/upload.hpp>

#include <doctest/doctest.h>

#include <array>
#include <utility>
#include <vector>

#include "mesh_pass.hpp" // engine/render/src: internal to plato::render

namespace plato::test {

using namespace plato::render;

/// Things to draw, and the memory they are in.
struct Stage {
    const rhi::Device* device;
    rhi::StagingUploader* uploader;
    rhi::BufferHeap heap;
    MeshStore meshes;
    rhi::TextureTable table;
    TextureStore textures;
    MaterialStore materials;
    MaterialHandle plain;
    std::vector<MeshInstance> instances;

    Stage(const rhi::Device& on, rhi::StagingUploader& with)
        : device(&on)
        , uploader(&with)
        , heap(on, {.name = "Meshes",
                    .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                             on.build_input_usage()})
        , table(std::move(rhi::TextureTable::create(on).value())) {
        plain = add_material({});
    }

    /// In up to `levels` levels of detail.
    MeshHandle add_mesh(MeshData mesh, u32 levels = 1) {
        const geometry::MeshDetail detail = geometry::build_detail(mesh, levels);
        const auto range =
            heap.allocate(packed_size(mesh, detail.meshlets.size()), PackedMesh::alignment);
        REQUIRE(range);
        const PackedMesh packed = pack_mesh(mesh, detail.meshlets, range->offset);
        REQUIRE(uploader->upload(heap.page(range->page), packed.bytes, range->offset));
        return meshes.emplace(describe_mesh(mesh, detail, *range, packed, "Mesh"));
    }
    /// One that no light changes.
    MaterialHandle add_material(MaterialDef def, const MaterialTextures& with = {}) {
        def.shading = "unlit";
        return add_lit_material(def, with);
    }
    MaterialHandle add_lit_material(const MaterialDef& def, const MaterialTextures& with = {}) {
        auto entry = make_material(def, "Material", with);
        REQUIRE(entry);
        return materials.emplace(std::move(*entry));
    }
    /// Two texels wide and high, linear.
    TextureHandle add_texture(const std::array<std::array<u8, 4>, 4>& texels) {
        auto image = rhi::Image::create(
            *device, {.name = "Texture",
                      .extent = {.width = 2, .height = 2},
                      .format = VK_FORMAT_R8G8B8A8_UNORM,
                      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT});
        REQUIRE(image);
        const rhi::StagingUploader::ImagePart part{
            .mip = 0, .extent = {.width = 2, .height = 2}, .offset = 0};
        REQUIRE(uploader->upload(*image, std::as_bytes(std::span(texels)), std::span(&part, 1)));
        const auto number = table.add(image->view());
        REQUIRE(number);
        return textures.emplace(
            GpuTexture{.image = std::move(*image), .number = *number, .bytes = 16, .name = "T"});
    }
};

} // namespace plato::test
