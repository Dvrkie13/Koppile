cmake_minimum_required(VERSION 3.24)

project(Koppile
    VERSION 0.1.0
    DESCRIPTION "Unofficial static PC recompilation of Pikmin 3 Deluxe (update 1.1.3)"
    LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32)
    message(FATAL_ERROR "Koppile targets Windows first (Linux comes later).")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Koppile is 64-bit only.")
endif()

# --- SDL3 (zlib license) ---------------------------------------------------
# By default it is fetched from libsdl-org at a pinned release into the build
# folder. Set KOPPILE_SDL3_SOURCE to an existing SDL3 checkout to build offline.
set(KOPPILE_SDL3_TAG "release-3.4.20" CACHE STRING "SDL3 git tag to fetch")
set(KOPPILE_SDL3_SOURCE "" CACHE PATH "Local SDL3 source folder (skips the download)")

set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)

if(KOPPILE_SDL3_SOURCE)
    add_subdirectory("${KOPPILE_SDL3_SOURCE}" "${CMAKE_BINARY_DIR}/_deps/sdl3" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(SDL3
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG        ${KOPPILE_SDL3_TAG}
        GIT_SHALLOW    TRUE
        EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(SDL3)
endif()

# --- Runtime -----------------------------------------------------------------
add_subdirectory(runtime)
