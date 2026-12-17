cmake_minimum_required(VERSION 3.20)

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
    src/hooks.cpp
    third_party/onion_detour/source/detour.cpp
    third_party/onion_detour/source/hde64.cpp
    third_party/onion_detour/source/x64_relocator.cpp
    third_party/onion_detour/source/hotpatch.cpp
    third_party/onion_detour/source/trampoline_arena.cpp
)

add_executable(PkgPathFinder ${PKP_SOURCES})
set_target_properties(PkgPathFinder PROPERTIES OUTPUT_NAME "PkgPathFinder.elf")

target_include_directories(PkgPathFinder PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onion_detour/include"
)

target_compile_options(PkgPathFinder PRIVATE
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

target_link_libraries(PkgPathFinder PRIVATE kernel_sys)
target_link_options(PkgPathFinder PRIVATE -Wl,--gc-sections)
