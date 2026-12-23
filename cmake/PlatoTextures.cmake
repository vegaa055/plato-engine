# Basis Universal: compressed textures (ADR 0044).
#
# Encodes and reads KTX2 files, transcodes them to the formats that GPUs read, and brings
# readers for PNG and JPEG. plato::cook links the encoder; what loads textures needs only the
# transcoder.
#
# The repository is 315 MB of examples and test pictures around 13 MB of library. So it is not
# fetched as the other dependencies are: Git takes only the folders that are compiled, at one
# commit, once for all build configurations (PLATO_DOWNLOAD_DIR, PlatoAstronomy.cmake).

set(_basisu_commit 9bebe16726b3a61c8c213eeee3b7cffb462ef34e) # v2_50
string(SUBSTRING ${_basisu_commit} 0 10 _basisu_short)
set(_basisu "${PLATO_DOWNLOAD_DIR}/basisu-${_basisu_short}")

file(MAKE_DIRECTORY "${PLATO_DOWNLOAD_DIR}")
file(LOCK "${PLATO_DOWNLOAD_DIR}" DIRECTORY GUARD FILE)
if(NOT EXISTS "${_basisu}/fetched")
    find_package(Git REQUIRED)
    message(STATUS "Fetching Basis Universal (13 MB)")
    file(REMOVE_RECURSE "${_basisu}") # what an interrupted try left
    file(MAKE_DIRECTORY "${_basisu}")
    foreach(step IN ITEMS
            "init --quiet"
            "remote add origin https://github.com/BinomialLLC/basis_universal.git"
            "config core.autocrlf false"
            "sparse-checkout set encoder transcoder zstd LICENSES"
            "fetch --quiet --depth 1 --filter=blob:none origin ${_basisu_commit}"
            "checkout --quiet --detach FETCH_HEAD")
        separate_arguments(step UNIX_COMMAND "${step}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" ${step}
            WORKING_DIRECTORY "${_basisu}" RESULT_VARIABLE code ERROR_VARIABLE why)
        if(NOT code EQUAL 0)
            message(FATAL_ERROR "Could not fetch Basis Universal (git ${step}): ${why}")
        endif()
    endforeach()
    file(TOUCH "${_basisu}/fetched")
endif()
file(LOCK "${PLATO_DOWNLOAD_DIR}" DIRECTORY RELEASE)

# Third-party code: our warnings are off, and it is always optimised. A debug build of the
# engine should not take minutes to cook a texture.
function(plato_basisu_options target)
    target_include_directories(${target} SYSTEM PUBLIC "${_basisu}/transcoder" "${_basisu}/encoder")
    target_compile_features(${target} PUBLIC cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /w /bigobj)
    else()
        # Its own build asks for no strict aliasing.
        target_compile_options(${target} PRIVATE -w -O2 -fno-strict-aliasing)
    endif()
endfunction()

add_library(plato_basisu_transcoder STATIC
    "${_basisu}/transcoder/basisu_transcoder.cpp"
    "${_basisu}/zstd/zstd.c")
plato_basisu_options(plato_basisu_transcoder)

set(_basisu_encoder
    3rdparty/android_astc_decomp backend basis_file comp enc etc frontend gpu_texture pvrtc1_4
    resampler resample_filters ssim uastc_enc bc7e_scalar dds_export bc7enc jpgd kernels_sse
    bc15_spmd bc15_spmd_sse opencl pvpngreader uastc_hdr_4x4_enc astc_hdr_6x6_enc
    astc_hdr_common astc_ldr_common astc_ldr_encode astc_ldr_fencode xbc7_encode tinyexr)
set(_basisu_sources)
foreach(source IN LISTS _basisu_encoder)
    if(NOT source MATCHES "^(3rdparty/|jpgd|pvpngreader)")
        set(source "basisu_${source}")
    endif()
    list(APPEND _basisu_sources "${_basisu}/encoder/${source}.cpp")
endforeach()
add_library(plato_basisu_encoder STATIC ${_basisu_sources})
plato_basisu_options(plato_basisu_encoder)
target_compile_definitions(plato_basisu_encoder PUBLIC BASISU_SUPPORT_SSE=0
                                                PRIVATE BASISU_SUPPORT_ASTCENC=0)
find_package(Threads REQUIRED)
target_link_libraries(plato_basisu_encoder PUBLIC plato_basisu_transcoder Threads::Threads)
