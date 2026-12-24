# plato::rhi: the thin Vulkan layer. Device (instance, GPU choice, queues, memory),
# swapchain, debug names, shaders and pipelines (layouts from SPIRV-Reflect). Vulkan types are part of its interface; vk-bootstrap and the
# VMA implementation are private.

add_library(plato_rhi
    src/acceleration_structure.cpp
    src/buffer.cpp
    src/buffer_heap.cpp
    src/deletion_queue.cpp
    src/descriptors.cpp
    src/device.cpp
    src/gpu_profiler.cpp
    src/gpu_selection.cpp
    src/pipeline.cpp
    src/shader.cpp
    src/swapchain.cpp
    src/texture_table.cpp
    src/timeline.cpp
    src/upload.cpp
    src/vma.cpp
    src/vulkan.cpp
)
add_library(plato::rhi ALIAS plato_rhi)

target_include_directories(plato_rhi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_rhi
    PUBLIC  plato::core plato::platform volk::volk
    PRIVATE vk-bootstrap::vk-bootstrap GPUOpen::VulkanMemoryAllocator spirv-reflect-static
)
# volk's headers are used without prototypes; every user must agree.
target_compile_definitions(plato_rhi PUBLIC VK_NO_PROTOTYPES)

plato_set_compile_options(plato_rhi)
