cmake_minimum_required(VERSION 3.25)
project(ZXSim VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

option(ZX_BUILD_APP   "Build the SDL3 desktop app (desktop/)" ON)
option(ZX_BUILD_TOOLS "Build command-line tools (tools/zxrun-cli, tools/nesrun)" ON)
option(ZX_BUILD_TESTS "Build the core tests (Tests/c)" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Warnings)
include(Dependencies)

# --- Core libraries (plain C11) ---------------------------------------------
function(zx_add_core_library name dir)
  file(GLOB srcs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/*.c")
  add_library(${name} STATIC ${srcs})
  add_library(zx::${name} ALIAS ${name})
  target_include_directories(${name}
    PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${dir}")
  zx_set_warnings(${name})
  if(NOT WIN32)
    target_link_libraries(${name} PUBLIC m)
  endif()
  set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE ON FOLDER core)
endfunction()

zx_add_core_library(z80       Sources/Z80)
zx_add_core_library(zxarchive Sources/ZXArchive)
zx_add_core_library(zxtape    Sources/ZXTape)
target_link_libraries(zxtape PUBLIC zxarchive)
zx_add_core_library(zxbeta    Sources/ZXBeta)
zx_add_core_library(zxmachine Sources/ZXMachine)
target_link_libraries(zxmachine PUBLIC z80 zxtape zxbeta zxarchive)
zx_add_core_library(m6502      Sources/M6502)
zx_add_core_library(nesmachine Sources/NESMachine)
target_link_libraries(nesmachine PUBLIC m6502 zxarchive)

# --- Optional parts (created by later work; no edits needed here) -----------
if(ZX_BUILD_TESTS)
  enable_testing()
  # The repository folder is "Tests" (capital T, shared with the SwiftPM suites);
  # spell it exactly so case-sensitive file systems (Linux, macOS) find it.
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Tests/c/CMakeLists.txt")
    add_subdirectory(Tests/c)
  endif()
endif()
if(ZX_BUILD_TOOLS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/zxrun-cli/CMakeLists.txt")
  add_subdirectory(tools/zxrun-cli)
endif()
if(ZX_BUILD_TOOLS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/nesrun/CMakeLists.txt")
  add_subdirectory(tools/nesrun)
endif()
if(ZX_BUILD_APP AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/desktop/CMakeLists.txt")
  add_subdirectory(desktop)
endif()

# --- Install + package (cmake --install, cpack) ----------------------------
include(Packaging)
