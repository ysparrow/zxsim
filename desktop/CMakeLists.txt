# ZXSim desktop front end: SDL3 + Dear ImGui + OpenGL 3.3 core (C++17).
zx_fetch_sdl3()
zx_fetch_imgui()
zx_fetch_json()

# Dear ImGui SDL3 + OpenGL3 backends (imgui core target comes from zx_fetch_imgui).
add_library(zx_imgui_backends STATIC
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(zx_imgui_backends PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(zx_imgui_backends PUBLIC imgui SDL3::SDL3)
set_target_properties(imgui zx_imgui_backends PROPERTIES FOLDER third_party)

file(GLOB_RECURSE ZXSIM_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
file(GLOB_RECURSE ZXSIM_HEADERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h")

# Release builds use the GUI subsystem; turn this on for a console exe (logs in the terminal).
option(ZXSIM_CONSOLE "Build ZXSim with the console subsystem" OFF)
if(WIN32 AND NOT ZXSIM_CONSOLE)
  set(ZXSIM_WIN32 WIN32)
endif()

add_executable(ZXSim ${ZXSIM_WIN32} ${ZXSIM_SOURCES} ${ZXSIM_HEADERS})
target_include_directories(ZXSim PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ZXSim PRIVATE zx::zxmachine SDL3::SDL3 zx_imgui_backends nlohmann_json::nlohmann_json)
zx_set_warnings(ZXSim)

# Windows: icon + version info (.rc) and the manifest (PerMonitorV2 DPI, UTF-8 code page).
if(WIN32)
  set(ZX_RES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/res")
  string(REPLACE "." "," ZX_VER_COMMA "${PROJECT_VERSION}.0")
  configure_file(res/zxsim.rc.in "${CMAKE_CURRENT_BINARY_DIR}/zxsim.rc" @ONLY)
  target_sources(ZXSim PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/zxsim.rc")
  if(MSVC)
    target_sources(ZXSim PRIVATE res/zxsim.manifest)   # CMake merges it with the linker manifest
  endif()
endif()
set_target_properties(ZXSim PROPERTIES FOLDER app)
if(MSVC)
  target_compile_definitions(ZXSim PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# Shaders are loaded at run time from <exe dir>/shaders (editable without rebuilding).
add_custom_command(TARGET ZXSim POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_CURRENT_SOURCE_DIR}/shaders" "$<TARGET_FILE_DIR:ZXSim>/shaders"
  COMMENT "Copying shaders")

# ---- save states (emu/StateCodec, ui/StatesWindow): PNG thumbnails through stb ------------------------
if(NOT TARGET zx::stb)
  add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/stb ${CMAKE_BINARY_DIR}/third_party/stb)
endif()
target_link_libraries(ZXSim PRIVATE zx::stb)

# Logic tests for the States folder / codec (port of StateStoreTests.swift); no SDL needed.
if(ZX_BUILD_TESTS)
  zx_fetch_doctest()
  add_executable(state_store_tests
    tests/state_store_tests.cpp src/emu/StateCodec.cpp src/platform/StbImpl.cpp ${PROJECT_SOURCE_DIR}/Tests/c/test_main.cpp)
  target_include_directories(state_store_tests PRIVATE src)
  target_link_libraries(state_store_tests PRIVATE zx::zxmachine zx::stb doctest::doctest)
  target_compile_definitions(state_store_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
  if(MSVC)
    target_compile_options(state_store_tests PRIVATE /W3 /utf-8)
  endif()
  set_target_properties(state_store_tests PROPERTIES FOLDER tests)
  add_test(NAME state_store_tests COMMAND state_store_tests)
endif()
