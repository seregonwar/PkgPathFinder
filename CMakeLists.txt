cmake_minimum_required(VERSION 3.20)

# NOTE: on Windows the easiest build is build.ps1, which compiles both
# PkgPathFinderShellUI.elf and the PkgPathFinder.elf launcher with the
# embedded ShellUI module. This CMake target builds the ShellUI module only;
# `build.ps1` also assembles/embeds it for the launcher.

project(PkgPathFinder CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)

set(PKP_SOURCES
    src/main.cpp
    src/logging.cpp
    src/paths.cpp
    src/resources.cpp
    src/pkginstaller_xml.cpp
    src/mono_api.cpp
    src/internal_pages.cpp
    src/installer.cpp
    src/navigation.cpp
    src/hooks.cpp
    third_party/onion_detour/source/detour.cpp
    third_party/onion_detour/source/hde64.cpp
    third_party/onion_detour/source/x64_relocator.cpp
    third_party/onion_detour/source/hotpatch.cpp
    third_party/onion_detour/source/trampoline_arena.cpp
)

add_executable(PkgPathFinderShellUI ${PKP_SOURCES})
set_target_properties(PkgPathFinderShellUI PROPERTIES OUTPUT_NAME "PkgPathFinderShellUI.elf")

target_include_directories(PkgPathFinderShellUI PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onion_detour/include"
)

target_compile_options(PkgPathFinderShellUI PRIVATE
    -O2
    -fPIC
    -fPIE
    -fno-stack-protector
    -fno-plt
    -femulated-tls
    -frtti
    -fexceptions
    -Wall
    -Wextra
    -Wno-unused-parameter
)

target_link_libraries(PkgPathFinderShellUI PRIVATE kernel_sys)
target_link_options(PkgPathFinderShellUI PRIVATE -Wl,--gc-sections)
