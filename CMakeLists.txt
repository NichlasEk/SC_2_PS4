cmake_minimum_required(VERSION 3.16)
project(starcraft_recomp C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

file(GLOB RECOMP_CHUNKS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/generated/chunk_*.c")

set(RECOMP_COMMON_SOURCES
    runtime/main.c
    runtime/recomp_runtime.c
    runtime/recomp_win32.c
    runtime/recomp_win32_sc.c
    runtime/recomp_com.c
    generated/dispatch.c
    ${RECOMP_CHUNKS}
)

if(CMAKE_CROSSCOMPILING)
    find_program(GLSLANG glslangValidator REQUIRED)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    set(PS4_STACK "/run/media/nichlas/Kingston1TB/ScummVM-PS4/.tools/opengnm-stack"
        CACHE PATH "Existing local OpenGNM/Vulkan stack")

    set(PS4_SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/hal/shaders")
    add_custom_command(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/scene_shaders.h"
        COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-scene-shaders.py"
                "${GLSLANG}"
                "${PS4_SHADER_DIR}"
                "${CMAKE_CURRENT_BINARY_DIR}/scene_shaders.h"
        DEPENDS
            "${PS4_SHADER_DIR}/scene.vert"
            "${PS4_SHADER_DIR}/scene.frag"
            "${PS4_SHADER_DIR}/background.frag"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-scene-shaders.py"
        VERBATIM
    )

    add_executable(starcraft_recomp
        ${RECOMP_COMMON_SOURCES}
        hal/hal_ps4_vk.c
        hal/ps4_gpu.c
        hal/present.c
        "${CMAKE_CURRENT_BINARY_DIR}/scene_shaders.h"
    )

    target_include_directories(starcraft_recomp PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime"
        "${CMAKE_CURRENT_SOURCE_DIR}/hal"
        "${CMAKE_CURRENT_SOURCE_DIR}/generated"
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${PS4_STACK}/Vulkan-Headers/include"
        "${PS4_STACK}/opengnm/include"
    )

    target_compile_options(starcraft_recomp PRIVATE
        -O1
        -Wno-unused-label
        -Wno-unused-variable
        -Wno-unused-parameter
    )

    target_link_options(starcraft_recomp PRIVATE
        -fuse-ld=lld
        -nostdlib
        "-Wl,--wrap=sceGnmVideoOutSubmitFlipAndWait"
        "-Wl,-pie,--eh-frame-hdr,-z,max-page-size=0x4000"
        "-Wl,--script=${OO_PS4_TOOLCHAIN}/link.x"
        "-L${OO_PS4_TOOLCHAIN}/lib"
        "${OO_PS4_TOOLCHAIN}/lib/crt1.o"
    )

    target_link_libraries(starcraft_recomp PRIVATE
        "-Wl,--start-group"
        "${PS4_STACK}/vulkan-ps4/libvulkan_ps4.a"
        "${PS4_STACK}/opengnm/libopengnm.a"
        "${PS4_STACK}/opengnm-psbc/libpsbc.orbis.a"
        "-Wl,--end-group"
        SceGnmDriver
        SceVideoOut
        SceAudioOut
        ScePad
        SceUserService
        SceSystemService
        c++ c++abi unwind c kernel
    )

    set_target_properties(starcraft_recomp PROPERTIES SUFFIX ".elf")
else()
    find_package(SDL2 REQUIRED)
    find_package(OpenGL REQUIRED)

    add_executable(starcraft_recomp
        ${RECOMP_COMMON_SOURCES}
        hal/hal_sdl_gl.c
    )

    target_include_directories(starcraft_recomp PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/runtime"
        "${CMAKE_CURRENT_SOURCE_DIR}/hal"
        "${CMAKE_CURRENT_SOURCE_DIR}/generated"
        ${SDL2_INCLUDE_DIRS}
    )

    target_compile_options(starcraft_recomp PRIVATE
        -O1
        -Wno-unused-label
        -Wno-unused-variable
        -Wno-unused-parameter
    )

    target_link_libraries(starcraft_recomp PRIVATE SDL2::SDL2 OpenGL::GL m)
endif()
