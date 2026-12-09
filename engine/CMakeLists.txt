# Koppile engine: our own recompiler output + runtime (MIT). Built with clang (llvm-mingw on Windows), separate from
# the SwitchRECOMP build at the repo root. engine/build.py configures and builds it into build/engine/.
cmake_minimum_required(VERSION 3.20)
project(koppile_engine C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "The engine needs clang (generated code uses musttail and GNU extensions). Use engine/build.py.")
endif()

# Guest FP must stay IEEE: no fast-math, rounding-mode aware (a32fp.h switches modes around rare ops).
set(KOPPILE_C_FLAGS -O2 -frounding-math -fno-strict-aliasing -mavx2 -mfma
    -Wall -Wno-unused-variable -Wno-unused-function -Wno-unused-label -Wno-unused-but-set-variable)

option(KOPPILE_GAMECODE "Link the generated game code (build/engine/gen/*.c)" OFF)
set(KOPPILE_GEN_DIR "${CMAKE_BINARY_DIR}/gen" CACHE PATH "Generated C (engine/tools/gen.py output)")

add_library(koppile_rt STATIC
  runtime/main_rt.c
  runtime/dispatch.c
  runtime/memory.c
  runtime/log.c
  runtime/kmem.c
  runtime/loader.c
  runtime/kernel.c
  runtime/ipc.c
  runtime/services.c
  runtime/hooks.c
  runtime/romfs_build.c
  runtime/fs.c
  runtime/am.c
  runtime/misc.c
  runtime/vi.c
  runtime/nvn_stub.c
  runtime/hid.c
  runtime/acc.c
  runtime/time.c
  runtime/audio.c
  runtime/input.c
  runtime/fnrec.c
  runtime/nvn/formats.c
  runtime/nvn/tegra.c
  runtime/nvn/abi.c
  runtime/nvn/objects.c
  runtime/nvn/cmdbuf.c
  runtime/nvn/exec.c
)
target_include_directories(koppile_rt PUBLIC runtime)
target_compile_options(koppile_rt PRIVATE ${KOPPILE_C_FLAGS})

# The window and Vulkan (runtime/gfx/): SDL3 (zlib), the static build the old build's tools make in build/deps, and
# the Vulkan headers SDL carries; Vulkan itself is loaded at run time. An object library, so its functions replace
# the weak stand-ins in koppile_rt; the test hosts don't link it.
set(KOPPILE_SDL3_DIR "${CMAKE_SOURCE_DIR}/../build/deps/sdl3-mingw" CACHE PATH "SDL3 build tree (SDL3Config.cmake)")
set(KOPPILE_SDL3_SRC "${CMAKE_SOURCE_DIR}/../build/deps/SDL" CACHE PATH "SDL3 source (for its Vulkan headers)")
find_package(SDL3 CONFIG REQUIRED PATHS "${KOPPILE_SDL3_DIR}" NO_DEFAULT_PATH)
add_library(koppile_gfx OBJECT runtime/gfx/gfx.c runtime/nvn/vk.c runtime/nvn/vkshader.c runtime/nvn/maxwell/translate.c)
target_include_directories(koppile_gfx PRIVATE runtime "${KOPPILE_SDL3_SRC}/src/video/khronos")
target_compile_options(koppile_gfx PRIVATE ${KOPPILE_C_FLAGS})
target_link_libraries(koppile_gfx PRIVATE SDL3::SDL3-static)

add_executable(koppile_engine runtime/main.c)
target_compile_options(koppile_engine PRIVATE ${KOPPILE_C_FLAGS})
target_link_libraries(koppile_engine PRIVATE koppile_rt koppile_gfx SDL3::SDL3-static)
if(WIN32)   # Koppile's icon (art/icon.ico) on the exe; SDL puts the exe's first icon on the window
  enable_language(RC)
  file(WRITE "${CMAKE_BINARY_DIR}/icon.rc" "1 ICON \"${CMAKE_SOURCE_DIR}/../art/icon.ico\"\n")
  target_sources(koppile_engine PRIVATE "${CMAKE_BINARY_DIR}/icon.rc")
endif()

if(KOPPILE_GAMECODE)
  file(GLOB KOPPILE_GEN_SOURCES "${KOPPILE_GEN_DIR}/*.c")
  # (an object library: koppile_modules.c must replace dispatch.c's weak empty list, which a static archive would not)
  add_library(koppile_game OBJECT ${KOPPILE_GEN_SOURCES})
  target_include_directories(koppile_game PRIVATE runtime)
  target_compile_options(koppile_game PRIVATE ${KOPPILE_C_FLAGS} -O1 -Wno-everything)
  target_link_libraries(koppile_engine PRIVATE koppile_game)
  target_compile_definitions(koppile_engine PRIVATE KOPPILE_HAVE_GAMECODE=1)

  # whole-function differential test host (engine/tests/fntest.py)
  add_executable(koppile_fntest tests/fntest_host.c)
  target_compile_options(koppile_fntest PRIVATE ${KOPPILE_C_FLAGS})
  target_link_libraries(koppile_fntest PRIVATE koppile_rt koppile_game)
endif()
