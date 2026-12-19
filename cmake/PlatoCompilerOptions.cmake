# Compiler warnings and options applied to Plato's own targets only.
# Third-party code is included as SYSTEM so these warnings never fire on it.

function(plato_set_compile_options target)
    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4
            /permissive-
            /utf-8
            /Zc:__cplusplus
            /Zc:preprocessor
            /w14242   # conversion, possible loss of data
            /w14254   # larger bit field to smaller, possible loss of data
            /w14263   # member function does not override base class virtual
            /w14265   # class has virtual functions but non-virtual destructor
            /w14287   # unsigned/negative constant mismatch
            /w14296   # expression is always true/false
            /w14311   # pointer truncation
            /w14826   # sign-extended conversion
            /w14905   # wide string literal cast to LPSTR
            /w14928   # illegal copy-initialization
            /wd4324   # padded because of alignas: that is what alignas is for
            /bigobj   # ECS and reflection templates pass 2^16 sections in one file
        )
        if(PLATO_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wsign-conversion
            -Wdouble-promotion      # float -> double silently: the precision rule
            -Wold-style-cast
            -Wnon-virtual-dtor
            -Woverloaded-virtual
            -Wnull-dereference
            -Wcast-align
            -Wformat=2
            -Wimplicit-fallthrough
            -Wunused
        )
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            # -Wduplicated-branches crashes GCC 14 on glaze (`x ? void() : void()` in a
            # template). 16 is the oldest version known to manage.
            target_compile_options(${target} PRIVATE
                -Wmisleading-indentation
                -Wduplicated-cond
                $<$<VERSION_GREATER_EQUAL:${CMAKE_CXX_COMPILER_VERSION},16>:-Wduplicated-branches>
                -Wlogical-op
                -Wuseless-cast
            )
        endif()
        if(MINGW)
            # COFF holds 2^15 sections unless told otherwise, and one file of ECS
            # systems with reflection (the sandbox's scene.cpp) passes that in Debug.
            target_compile_options(${target} PRIVATE -Wa,-mbig-obj)
        endif()
        if(PLATO_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()

    # Debug builds and explicit opt-in get runtime asserts.
    target_compile_definitions(${target} PRIVATE
        $<$<OR:$<CONFIG:Debug>,$<BOOL:${PLATO_ENABLE_ASSERTS}>>:PLATO_ENABLE_ASSERTS=1>
    )
endfunction()
