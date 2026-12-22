# Astronomy: NASA's CSPICE and the data it reads (ADR 0037).
#
# These are files on NASA's server, not Git repositories: each is downloaded once into
# PLATO_DOWNLOAD_DIR, which all build configurations share, and must have the hash given here.
#
#   cspice.zip      the SPICE toolkit, N0067: only its library's sources are unpacked, and
#                   only what plato::astro needs is compiled (cspice_sources.txt)
#   de440s.bsp      JPL's planetary ephemeris DE440, 1849 to 2150 (33 MB)
#   pck00011.tpc    how the planets and moons turn (IAU 2015)
#   gm_de440.tpc    their masses, as DE440 has them
#   naif0012.tls    leap seconds: only the tests read it, to check ours

set(PLATO_DOWNLOAD_DIR "${PROJECT_SOURCE_DIR}/build/downloads" CACHE PATH
    "Where data files are downloaded to, once for all build configurations")
set(PLATO_KERNEL_DIR "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/kernels"
    CACHE INTERNAL "Where programs find the ephemeris")

# Downloads `url` into PLATO_DOWNLOAD_DIR, unless it is there already.
function(plato_download url sha256)
    get_filename_component(name "${url}" NAME)
    set(file "${PLATO_DOWNLOAD_DIR}/${name}")
    if(EXISTS "${file}")
        file(SHA256 "${file}" found)
        if(found STREQUAL sha256)
            return()
        endif()
    endif()
    message(STATUS "Downloading ${url}")
    set(part "${file}.part")
    file(DOWNLOAD "${url}" "${part}" STATUS status TLS_VERIFY ON)
    list(GET status 0 code)
    if(NOT code EQUAL 0)
        # CMake brings its own curl, which on some machines knows no certificates; the
        # system's does. Its check stays on.
        find_program(PLATO_CURL curl)
        mark_as_advanced(PLATO_CURL)
        if(PLATO_CURL)
            execute_process(COMMAND "${PLATO_CURL}" -sSfL --retry 3 -o "${part}" "${url}"
                RESULT_VARIABLE code ERROR_VARIABLE status)
        endif()
    endif()
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "Could not download ${url}: ${status}\n"
                            "Put the file into ${PLATO_DOWNLOAD_DIR} by hand and configure again.")
    endif()
    file(SHA256 "${part}" found)
    if(NOT found STREQUAL sha256)
        message(FATAL_ERROR "${url} is not the file expected: SHA-256 ${found}, not ${sha256}")
    endif()
    file(RENAME "${part}" "${file}")
endfunction()

set(_naif https://naif.jpl.nasa.gov/pub/naif)
file(MAKE_DIRECTORY "${PLATO_DOWNLOAD_DIR}")
# Configurations made side by side must not fetch or unpack over each other.
file(LOCK "${PLATO_DOWNLOAD_DIR}" DIRECTORY GUARD FILE)
plato_download(${_naif}/toolkit/C/PC_Windows_VisualC_64bit/packages/cspice.zip
    98d60b814b412fa55294aeaaeb7dab46d849cc87a8b709ffe835d08de17625dc)
plato_download(${_naif}/generic_kernels/spk/planets/de440s.bsp
    c1c7feeab882263fc493a9d5a5b2ddd71b54826cdf65d8d17a76126b260a49f2)
plato_download(${_naif}/generic_kernels/pck/pck00011.tpc
    3dff7b1dbeceaa01f25467767d3fa25816051c85d162d1edf04acb310ee28bb1)
plato_download(${_naif}/generic_kernels/pck/gm_de440.tpc
    924ddf4fb9ead9fe8a1aa55780bcabde40b09d00065d58226e24b68d8092f140)
plato_download(${_naif}/generic_kernels/lsk/naif0012.tls
    678e32bdb5a744117a467cd9601cd6b373f0e9bc9bbde1371d5eee39600a039b)

# --- CSPICE -------------------------------------------------------------------
# Fortran turned into C by f2c: old-style C that no compiler likes, with globals throughout.
# Only plato::astro links it. Its sources are the same for every platform but for a header
# that names the platform and a few files of console output.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${PROJECT_SOURCE_DIR}/cmake/cspice_sources.txt")
file(STRINGS "${PROJECT_SOURCE_DIR}/cmake/cspice_sources.txt" _cspice_sources)
file(SHA256 "${PROJECT_SOURCE_DIR}/cmake/cspice_sources.txt" _cspice_list)
string(SUBSTRING "${_cspice_list}" 0 8 _cspice_list)
set(_cspice "${PLATO_DOWNLOAD_DIR}/cspice-N0067-${_cspice_list}")
if(NOT EXISTS "${_cspice}/unpacked")
    message(STATUS "Unpacking CSPICE")
    set(_patterns "cspice/include/*.h" "cspice/src/cspice/*.h")
    foreach(source IN LISTS _cspice_sources)
        list(APPEND _patterns "cspice/src/cspice/${source}")
    endforeach()
    file(ARCHIVE_EXTRACT INPUT "${PLATO_DOWNLOAD_DIR}/cspice.zip" DESTINATION "${_cspice}"
        PATTERNS ${_patterns})
    file(TOUCH "${_cspice}/unpacked")
endif()
file(LOCK "${PLATO_DOWNLOAD_DIR}" DIRECTORY RELEASE)

enable_language(C)
list(TRANSFORM _cspice_sources PREPEND "${_cspice}/cspice/src/cspice/")
add_library(plato_cspice STATIC ${_cspice_sources})
target_include_directories(plato_cspice SYSTEM PUBLIC "${_cspice}/cspice/include")
target_compile_definitions(plato_cspice PRIVATE _COMPLEX_DEFINED OMIT_BLANK_CC)
if(WIN32)
    target_compile_definitions(plato_cspice PRIVATE MSDOS NON_ANSI_STDIO)
else()
    # In place of the package's SpiceZpl.h, which says Windows.
    target_compile_definitions(plato_cspice
        PRIVATE NON_UNIX_STDIO
        PUBLIC  HAVE_PLATFORM_MACROS_H CSPICE_PC_LINUX_64BIT_GCC)
endif()
if(MSVC)
    target_compile_options(plato_cspice PRIVATE /w)
    # CSPICE declares isatty() itself, which Microsoft's io.h only accepts after its own.
    set_source_files_properties("${_cspice}/cspice/src/cspice/inquire.c"
                                "${_cspice}/cspice/src/cspice/open.c"
        PROPERTIES COMPILE_OPTIONS "/FIio.h")
else()
    # No contraction: the same positions, to the bit, with FMA and without (ADR 0021).
    target_compile_options(plato_cspice PRIVATE -std=gnu89 -w -ffp-contract=off)
endif()
# Always optimised: nobody steps through it, and a debug build of the engine should not wait.
if(NOT MSVC)
    target_compile_options(plato_cspice PRIVATE -O2)
endif()

# --- Kernels --------------------------------------------------------------------
# Beside the programs, as hard links where the disk can: no second copy of 33 MB.
file(MAKE_DIRECTORY "${PLATO_KERNEL_DIR}")
foreach(kernel de440s.bsp pck00011.tpc gm_de440.tpc)
    if(NOT EXISTS "${PLATO_KERNEL_DIR}/${kernel}")
        file(CREATE_LINK "${PLATO_DOWNLOAD_DIR}/${kernel}" "${PLATO_KERNEL_DIR}/${kernel}"
            COPY_ON_ERROR)
    endif()
endforeach()
