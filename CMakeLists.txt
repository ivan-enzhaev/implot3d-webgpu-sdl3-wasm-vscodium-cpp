cmake_minimum_required(VERSION 3.21)

# Default to Debug if no build type is specified
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug")
endif()

project(implot3d-webgpu-sdl3-wasm-vscodium-cpp LANGUAGES CXX)

# Use strict C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# =============================================================================
# Paths (All library versions in one place)
# =============================================================================
set(LIBS_ROOT     "C:/libs")
set(SDL3_PATH     "${LIBS_ROOT}/sdl3-3.5.2-wasm")
set(IMGUI_PATH    "${LIBS_ROOT}/imgui-1.93.1")
set(IMPLOT3D_PATH "${LIBS_ROOT}/implot3d-0.5")

# OFF = normal mode (app.js + app.wasm for web hosting)
# ON  = single-file mode (app.js only, works offline via file:// double-click)
set(WASM_SINGLE_FILE ON)

# Find SDL3 inside the specified folder
find_package(SDL3 REQUIRED CONFIG
    PATHS "${SDL3_PATH}/lib/cmake/SDL3"
    NO_DEFAULT_PATH
    NO_CMAKE_FIND_ROOT_PATH
)

# =============================================================================
# Third-Party Libraries (compiled statically into WebAssembly)
# =============================================================================

# --- Dear ImGui (SDL3 + WebGPU Dawn/emdawnwebgpu backends) -------------------
add_library(imgui STATIC
    "${IMGUI_PATH}/imgui.cpp"
    "${IMGUI_PATH}/imgui_draw.cpp"
    "${IMGUI_PATH}/imgui_tables.cpp"
    "${IMGUI_PATH}/imgui_widgets.cpp"
    "${IMGUI_PATH}/backends/imgui_impl_sdl3.cpp"
    "${IMGUI_PATH}/backends/imgui_impl_wgpu.cpp"
)
target_include_directories(imgui SYSTEM PUBLIC
    "${IMGUI_PATH}"
    "${IMGUI_PATH}/backends"
)

# Expose cached emdawnwebgpu headers so clangd resolves <webgpu/webgpu.h>
set(EMDAWNWEBGPU_INCLUDE_DIR
    "${EMSCRIPTEN_ROOT_PATH}/cache/ports/emdawnwebgpu/emdawnwebgpu_pkg/webgpu/include"
)
if(EXISTS "${EMDAWNWEBGPU_INCLUDE_DIR}")
    target_include_directories(imgui SYSTEM PUBLIC "${EMDAWNWEBGPU_INCLUDE_DIR}")
endif()

target_compile_definitions(imgui PUBLIC IMGUI_IMPL_WEBGPU_BACKEND_DAWN)
target_compile_options(imgui PUBLIC --use-port=emdawnwebgpu)
target_link_libraries(imgui PUBLIC SDL3::SDL3-static)

# --- ImPlot3D ----------------------------------------------------------------
add_library(implot3d STATIC
    "${IMPLOT3D_PATH}/implot3d.cpp"
    "${IMPLOT3D_PATH}/implot3d_items.cpp"
    "${IMPLOT3D_PATH}/implot3d_meshes.cpp"
)
target_include_directories(implot3d SYSTEM PUBLIC
    "${IMPLOT3D_PATH}"
)
target_link_libraries(implot3d PUBLIC imgui)

# =============================================================================
# Application Target
# =============================================================================
add_executable(app src/main.cpp)
set_target_properties(app PROPERTIES SUFFIX ".js")

target_compile_options(app PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(app PRIVATE implot3d imgui SDL3::SDL3-static)

# Enable emdawnwebgpu JS glue and dynamic heap growth in Emscripten
target_link_options(app PRIVATE
    --use-port=emdawnwebgpu
    -sALLOW_MEMORY_GROWTH=1
)

# Optimize binary size in Release mode
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_options(app PRIVATE -Os)
    target_link_options(app PRIVATE -Os)
endif()

# Copy build output to public/js/
if(WASM_SINGLE_FILE)
    target_link_options(app PRIVATE -sSINGLE_FILE=1)

    add_custom_command(TARGET app POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/public/js"
        COMMAND ${CMAKE_COMMAND} -E rm -f "${CMAKE_CURRENT_SOURCE_DIR}/public/js/app.wasm"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE_DIR:app>/app.js"
            "${CMAKE_CURRENT_SOURCE_DIR}/public/js/"
    )
else()
    add_custom_command(TARGET app POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/public/js"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE_DIR:app>/app.js"
            "$<TARGET_FILE_DIR:app>/app.wasm"
            "${CMAKE_CURRENT_SOURCE_DIR}/public/js/"
    )
endif()