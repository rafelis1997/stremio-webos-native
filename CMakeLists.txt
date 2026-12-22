cmake_minimum_required(VERSION 3.16)

# Prefer our freshly cross-compiled SDL-webOS (2.30.x) in deps-arm over older sysroot SDL2
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps-arm")
    list(PREPEND CMAKE_FIND_ROOT_PATH "${CMAKE_CURRENT_SOURCE_DIR}/deps-arm")
    set(SDL2_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps-arm/lib/cmake/SDL2" CACHE PATH "" FORCE)
endif ()

set(BOREALIS_LIBRARY "${CMAKE_CURRENT_SOURCE_DIR}/third_party/borealis/library")

# Borealis build options: SDL2 + OpenGL ES 2.0 + SIMPLE_HIGHLIGHT (PowerVR 60fps!)
set(PLATFORM_DESKTOP ON CACHE BOOL "" FORCE)
set(USE_SDL2 ON CACHE BOOL "" FORCE)
set(USE_GLFW OFF CACHE BOOL "" FORCE)
set(USE_GLES2 ON CACHE BOOL "" FORCE)
set(USE_GLES3 OFF CACHE BOOL "" FORCE)
set(USE_GL2 OFF CACHE BOOL "" FORCE)
set(USE_GL3 OFF CACHE BOOL "" FORCE)
set(USE_SYSTEM_SDL2 ON CACHE BOOL "" FORCE)
set(USE_SHARED_LIB OFF CACHE BOOL "" FORCE)
set(USE_SYSTEM_FMT OFF CACHE BOOL "" FORCE)
set(USE_SYSTEM_TINYXML2 OFF CACHE BOOL "" FORCE)
set(USE_SYSTEM_TWEENY OFF CACHE BOOL "" FORCE)
set(USE_LIBROMFS OFF CACHE BOOL "" FORCE)
set(SIMPLE_HIGHLIGHT ON CACHE BOOL "" FORCE)
set(BRLS_RESOURCES_DIR "." CACHE STRING "" FORCE)

include(${BOREALIS_LIBRARY}/cmake/commonOption.cmake)
include(${BOREALIS_LIBRARY}/cmake/toolchain.cmake)

project(stremio-native VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_definitions(-D__WEBOS__)

add_subdirectory(${BOREALIS_LIBRARY} ${CMAKE_BINARY_DIR}/borealis)

if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/deps-arm/include")
    target_include_directories(borealis BEFORE PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/deps-arm/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/deps-arm/include/SDL2"
    )
endif ()

find_package(Threads REQUIRED)
find_package(CURL REQUIRED)

add_executable(stremio-native
    src/main.cpp
    src/core/control_api.cpp
    src/core/http_client.cpp
    src/core/i18n.cpp
    src/core/image_cache.cpp
    src/core/settings.cpp
    src/stremio/client.cpp
    src/player/starfish_player.cpp
    src/player/subtitle_parser.cpp
    src/ui/poster_card.cpp
    src/ui/detail_activity.cpp
    src/ui/streams_activity.cpp
    src/ui/home_activity.cpp
    src/ui/player_activity.cpp
    third_party/qrcodegen/qrcodegen.cpp
)

target_include_directories(stremio-native PRIVATE
    src
    third_party/qrcodegen
)

target_compile_options(stremio-native PRIVATE
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wextra
    -Wno-unused-parameter
)

target_link_libraries(stremio-native PRIVATE
    borealis
    CURL::libcurl
    Threads::Threads
    z
    dl
    m
)

set_target_properties(stremio-native PROPERTIES
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "\$ORIGIN/../lib:\$ORIGIN/lib"
)

target_link_options(stremio-native PRIVATE
    "-Wl,--as-needed"
    "-Wl,--disable-new-dtags"
    "-Wl,--gc-sections"
    "-static-libstdc++"
    "-static-libgcc"
)
