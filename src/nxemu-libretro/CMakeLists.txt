if(NOT WIN32)
    message(FATAL_ERROR "NxEmu's libretro host-window bridge currently requires Windows")
endif()
add_library(nxemu_libretro SHARED core.cpp)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB_RECURSE _option_sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/nxemu-*/*settings*.cpp" "${CMAKE_SOURCE_DIR}/src/nxemu-*/*identifiers.h" "${CMAKE_SOURCE_DIR}/src/nxemu-*/*enum_strings.cpp")
add_custom_target(nxemu_libretro_options
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/generate_options.py"
    BYPRODUCTS "${CMAKE_CURRENT_SOURCE_DIR}/generated_options.h"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/generate_options.py" ${_option_sources}
    VERBATIM)
add_dependencies(nxemu_libretro nxemu_libretro_options nxemu-cpu nxemu-input nxemu-loader nxemu-os nxemu-video)
target_compile_features(nxemu_libretro PRIVATE cxx_std_20)
target_compile_definitions(nxemu_libretro PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_include_directories(nxemu_libretro PRIVATE "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/src/3rd_party" "${CMAKE_SOURCE_DIR}/external/fmt/include" "${CMAKE_SOURCE_DIR}/external/boost")
target_link_libraries(nxemu_libretro PRIVATE nxemu_core common yuzu_common fmt::fmt user32 shell32 ole32 advapi32 ws2_32 shlwapi)
set_target_properties(nxemu_libretro PROPERTIES PREFIX "" OUTPUT_NAME "nxemu_libretro")
add_custom_command(TARGET nxemu_libretro POST_BUILD
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/package.ps1"
        -Package "$<TARGET_FILE_DIR:nxemu_libretro>" -Configuration "$<CONFIG>"
    VERBATIM)
