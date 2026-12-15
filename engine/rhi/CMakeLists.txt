# plato::rhi: the thin Vulkan layer. Device (instance, GPU choice, queues, memory),
# swapchain, debug names. Vulkan types are part of its interface; vk-bootstrap and the
# VMA implementation are private.

add_library(plato_rhi
    src/deletion_queue.cpp
    src/device.cpp
    src/gpu_selection.cpp
    src/swapchain.cpp
    src/timeline.cpp
    src/vma.cpp
    src/vulkan.cpp
)
add_library(plato::rhi ALIAS plato_rhi)

target_include_directories(plato_rhi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_rhi
    PUBLIC  plato::core plato::platform volk::volk
    PRIVATE vk-bootstrap::vk-bootstrap GPUOpen::VulkanMemoryAllocator
)
# volk's headers are used without prototypes; every user must agree.
target_compile_definitions(plato_rhi PUBLIC VK_NO_PROTOTYPES)

plato_set_compile_options(plato_rhi)
