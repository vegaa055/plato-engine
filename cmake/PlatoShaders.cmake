# Shader compilation: Slang -> SPIR-V at build time.
#
#   plato_add_shaders(<target>
#       SOURCES      a.slang b.slang      # files with entry points ([shader("vertex")] ...)
#       INCLUDE_DIRS lib/                 # where `import` finds shared modules
#       [FLAGS       -fp-mode precise]    # more slangc arguments, for all of these
#       [OUTPUT_DIR  <dir>])              # default: <build>/bin/shaders
#
# Each source becomes <OUTPUT_DIR>/<name>.spv, one SPIR-V module holding all of its
# entry points under their own names (vs_main, fs_main, ...). slangc writes a depfile,
# so editing an imported module rebuilds the shaders that import it.
#
# A manifest, <OUTPUT_DIR>/<target>.manifest, records the compiler, its arguments and
# each shader's source path. The engine reads it to recompile shaders while running
# (hot reload). It holds build-machine paths, so it only helps on the machine that
# built it, which is the point.
#
# Without slangc (no Vulkan SDK), shaders are skipped with a warning and the renderer
# falls back to a plain clear colour.

find_program(PLATO_SLANGC slangc
    HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
    DOC "Slang shader compiler (ships with the Vulkan SDK)")

if(PLATO_SLANGC)
    execute_process(COMMAND "${PLATO_SLANGC}" -v
        OUTPUT_VARIABLE _plato_slangc_version ERROR_VARIABLE _plato_slangc_version
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_STRIP_TRAILING_WHITESPACE)
    message(STATUS "Slang shader compiler: ${PLATO_SLANGC} (${_plato_slangc_version})")
else()
    message(WARNING "slangc not found: shaders will not be built. Install the Vulkan SDK "
                    "(https://vulkan.lunarg.com) for shader support.")
endif()

set(PLATO_SHADER_OUTPUT_DIR "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders"
    CACHE INTERNAL "Where compiled shaders go")

# Arguments for every compile. SPIR-V 1.6 is Vulkan 1.3's version; matrices are
# column-major like GLM; entry points keep their source names; warnings are errors.
set(PLATO_SLANG_FLAGS
    -target spirv
    -profile spirv_1_6
    -fvk-use-entrypoint-name
    -matrix-layout-column-major
    -warnings-as-errors all
    CACHE INTERNAL "slangc arguments for every shader")

function(plato_add_shaders target)
    cmake_parse_arguments(ARG "" "OUTPUT_DIR" "SOURCES;INCLUDE_DIRS;FLAGS" ${ARGN})
    if(NOT ARG_OUTPUT_DIR)
        set(ARG_OUTPUT_DIR "${PLATO_SHADER_OUTPUT_DIR}")
    endif()

    if(NOT PLATO_SLANGC)
        add_custom_target(${target})
        return()
    endif()

    set(include_args "")
    set(manifest "compiler\t${PLATO_SLANGC}\n")
    foreach(flag IN LISTS PLATO_SLANG_FLAGS ARG_FLAGS)
        string(APPEND manifest "arg\t${flag}\n")
    endforeach()
    foreach(dir IN LISTS ARG_INCLUDE_DIRS)
        cmake_path(ABSOLUTE_PATH dir BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                   NORMALIZE OUTPUT_VARIABLE dir)
        list(APPEND include_args -I "${dir}")
        string(APPEND manifest "include\t${dir}\n")
    endforeach()

    set(outputs "")
    foreach(source IN LISTS ARG_SOURCES)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                   NORMALIZE OUTPUT_VARIABLE source)
        cmake_path(GET source STEM name)
        set(output "${ARG_OUTPUT_DIR}/${name}.spv")
        add_custom_command(
            OUTPUT "${output}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${ARG_OUTPUT_DIR}"
            COMMAND "${PLATO_SLANGC}" "${source}" ${PLATO_SLANG_FLAGS} ${ARG_FLAGS}
                    ${include_args}
                    -o "${output}" -depfile "${output}.d"
            DEPENDS "${source}"
            DEPFILE "${output}.d"
            COMMENT "Compiling shader ${name}.slang"
            VERBATIM)
        list(APPEND outputs "${output}")
        string(APPEND manifest "shader\t${name}\t${source}\n")
    endforeach()

    file(GENERATE OUTPUT "${ARG_OUTPUT_DIR}/${target}.manifest" CONTENT "${manifest}")
    add_custom_target(${target} ALL DEPENDS ${outputs} SOURCES ${ARG_SOURCES})
endfunction()
