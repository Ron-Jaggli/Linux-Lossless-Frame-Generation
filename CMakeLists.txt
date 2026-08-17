cmake_minimum_required(VERSION 3.20)
project(lsfg-cap VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(PkgConfig REQUIRED)
find_package(Vulkan REQUIRED)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
pkg_check_modules(PORTAL REQUIRED IMPORTED_TARGET libportal)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)

# LSFG frame-generation backend (lsfg-vk, GPL-3.0). Static libraries built
# from the submodule; they consume the Vulkan headers our executable already
# links. This makes lsfg-cap a GPL-3.0 combined work. No Lossless Scaling
# assets are bundled — shaders are read from the user's owned Lossless.dll at
# runtime, same as lsfg-vk.
add_subdirectory(third_party/lsfg-vk/lsfg-vk-common EXCLUDE_FROM_ALL)
add_subdirectory(third_party/lsfg-vk/lsfg-vk-backend EXCLUDE_FROM_ALL)
target_link_libraries(lsfg-vk-common PUBLIC Vulkan::Vulkan)

# --- shaders: GLSL -> SPIR-V -> C header (Anime4K upscaler) ---
find_program(GLSLANG_EXE NAMES glslangValidator glslang REQUIRED)
set(SHADER_GEN_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${SHADER_GEN_DIR}")
add_custom_command(
    OUTPUT "${SHADER_GEN_DIR}/anime4k_comp_spv.h"
    COMMAND ${GLSLANG_EXE} -V --vn kAnime4kCompSpv
            -o "${SHADER_GEN_DIR}/anime4k_comp_spv.h"
            "${CMAKE_SOURCE_DIR}/shaders/anime4k.comp"
    DEPENDS "${CMAKE_SOURCE_DIR}/shaders/anime4k.comp"
    COMMENT "Compiling anime4k.comp -> SPIR-V")
add_custom_target(lsfg-shaders DEPENDS "${SHADER_GEN_DIR}/anime4k_comp_spv.h")

add_executable(lsfg-cap
    src/main.cpp
    src/portal.cpp
    src/capture.cpp
    src/cadence.cpp
    src/control.cpp
    src/shell.cpp
    src/renderer.cpp
    src/fg/frame_gen.cpp
    src/fg/exchange.cpp
    src/fx/upscaler.cpp
    src/vk/context.cpp
    src/vk/frame_pool.cpp
    src/vk/dmabuf_import.cpp
)

add_dependencies(lsfg-cap lsfg-shaders)
target_include_directories(lsfg-cap PRIVATE src "${SHADER_GEN_DIR}")
target_compile_options(lsfg-cap PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_link_libraries(lsfg-cap PRIVATE
    Vulkan::Vulkan
    PkgConfig::PIPEWIRE
    PkgConfig::PORTAL
    PkgConfig::SDL3
    lsfg-vk-backend
)

install(TARGETS lsfg-cap RUNTIME DESTINATION bin)

# Optional Qt/QML control panel (separate lsfg-cap-ui binary).
add_subdirectory(ui)
