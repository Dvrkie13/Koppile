# Koppile runtime: our own reimplementation of the Switch system services.
# For now it is an empty program that starts SDL3 and exits, so later
# milestones (recompiled code, services, graphics) have a place to land.

configure_file(src/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/koppile_version.h" @ONLY)

add_executable(koppile
    src/main.cpp)

target_include_directories(koppile PRIVATE
    src
    "${CMAKE_CURRENT_BINARY_DIR}/generated")

target_link_libraries(koppile PRIVATE SDL3::SDL3-static)

target_compile_definitions(koppile PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS)

if(MSVC)
    target_compile_options(koppile PRIVATE /W4 /utf-8)
else()
    target_compile_options(koppile PRIVATE -Wall -Wextra)
endif()

set_target_properties(koppile PROPERTIES
    OUTPUT_NAME "Koppile"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
