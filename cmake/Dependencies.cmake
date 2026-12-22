# Third-party dependency helpers (FetchContent, pinned tags). Defined only;
# call the zx_fetch_* function you need from the subproject that uses it.
include_guard(GLOBAL)
include(FetchContent)

set(ZX_SDL3_TAG     "release-3.2.28" CACHE STRING "SDL3 release tag")
set(ZX_IMGUI_TAG    "v1.91.9"        CACHE STRING "Dear ImGui tag")
set(ZX_JSON_TAG     "v3.11.3"        CACHE STRING "nlohmann/json tag")
set(ZX_DOCTEST_TAG  "v2.4.11"        CACHE STRING "doctest tag")

macro(zx_fetch_sdl3)
  # Static SDL3 (no DLL to deploy). Target: SDL3::SDL3 (alias of SDL3-static).
  string(REPLACE "release-" "" ZX_SDL3_VERSION "${ZX_SDL3_TAG}")
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/${ZX_SDL3_TAG}/SDL3-${ZX_SDL3_VERSION}.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(SDL3)
  if(NOT TARGET SDL3::SDL3 AND TARGET SDL3-static)
    add_library(SDL3::SDL3 ALIAS SDL3-static)
  endif()
endmacro()

# Dear ImGui has no CMake build: this creates target `imgui` (core only).
# Backends (imgui_impl_sdl3/opengl3) are added by the caller from
# ${imgui_SOURCE_DIR}/backends.
macro(zx_fetch_imgui)
  FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/${ZX_IMGUI_TAG}.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(imgui)
  if(NOT TARGET imgui)
    add_library(imgui STATIC
      ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp
      ${imgui_SOURCE_DIR}/imgui_tables.cpp ${imgui_SOURCE_DIR}/imgui_widgets.cpp
      ${imgui_SOURCE_DIR}/imgui_demo.cpp)
    target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
  endif()
endmacro()

macro(zx_fetch_json)
  set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
  set(JSON_Install OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/${ZX_JSON_TAG}/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(nlohmann_json)   # target: nlohmann_json::nlohmann_json
endmacro()

macro(zx_fetch_doctest)
  set(DOCTEST_NO_INSTALL ON CACHE BOOL "" FORCE)   # keep doctest out of cmake --install / cpack
  FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG ${ZX_DOCTEST_TAG} GIT_SHALLOW TRUE)
  # doctest 2.4.11 declares CMake < 3.5, which CMake 4 refuses.
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
  FetchContent_MakeAvailable(doctest)   # target: doctest::doctest
endmacro()
