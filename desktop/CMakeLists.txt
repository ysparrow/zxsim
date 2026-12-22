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
target_link_libraries(ZXSim PRIVATE zx::zxmachine zx::nesmachine zx::zxarchive SDL3::SDL3 zx_imgui_backends nlohmann_json::nlohmann_json)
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

# Shaders and skins are loaded at run time from <exe dir>/shaders and <exe dir>/skins (editable without
# rebuilding). The skins are the Mac app's. A change to any of these files links ZXSim again, so that they
# are copied; the old skins are removed first, as one may have been deleted.
file(GLOB ZX_APP_DATA CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.glsl" "${PROJECT_SOURCE_DIR}/Sources/ZXSim/Resources/Skins/*")
set_property(TARGET ZXSim APPEND PROPERTY LINK_DEPENDS ${ZX_APP_DATA})
add_custom_command(TARGET ZXSim POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:ZXSim>/skins"
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_CURRENT_SOURCE_DIR}/shaders" "$<TARGET_FILE_DIR:ZXSim>/shaders"
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${PROJECT_SOURCE_DIR}/Sources/ZXSim/Resources/Skins" "$<TARGET_FILE_DIR:ZXSim>/skins"
  COMMENT "Copying shaders and skins")

# ---- save states (emu/StateCodec, ui/StatesWindow): PNG thumbnails through stb ------------------------
if(NOT TARGET zx::stb)
  add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/stb ${CMAKE_BINARY_DIR}/third_party/stb)
endif()
target_link_libraries(ZXSim PRIVATE zx::stb)

# Logic tests of the front end (ports of Tests/ZXSimTests); no window or GL context needed.
if(ZX_BUILD_TESTS)
  zx_fetch_doctest()
  function(zx_add_desktop_test name)
    add_executable(${name} ${ARGN} src/emu/StateCodec.cpp src/platform/StbImpl.cpp ${PROJECT_SOURCE_DIR}/Tests/c/test_main.cpp)
    target_include_directories(${name} PRIVATE src ${PROJECT_SOURCE_DIR}/Tests/c)
    target_link_libraries(${name} PRIVATE zx::zxmachine zx::nesmachine zx::zxarchive zx::stb doctest::doctest)
    target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS ZX_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    if(MSVC)
      target_compile_options(${name} PRIVATE /W3 /utf-8 /bigobj)
      target_compile_definitions(${name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    set_target_properties(${name} PROPERTIES FOLDER tests)
    add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY ${PROJECT_SOURCE_DIR})
  endfunction()

  zx_add_desktop_test(state_store_tests tests/state_store_tests.cpp)   # no SDL either

  # The emulation layer with both machines: battery saves, states, routing, switching.
  zx_add_desktop_test(desktop_nes_tests tests/nes_tests.cpp
    src/emu/EmuTypes.cpp src/emu/Emulator.cpp src/emu/FrameMailbox.cpp src/emu/NesCore.cpp src/emu/NesSaves.cpp
    src/emu/NesSupport.cpp src/emu/SpectrumCore.cpp src/audio/AudioOut.cpp src/platform/Log.cpp)
  # Input, settings, looks per machine, skins, the composite filter.
  zx_add_desktop_test(desktop_settings_tests tests/settings_tests.cpp
    src/emu/EmuTypes.cpp src/input/InputManager.cpp src/input/KeyMap.cpp src/input/NesControls.cpp
    src/input/NesControlsEditor.cpp src/input/PadButtons.cpp src/settings/CrtSettings.cpp
    src/settings/DisplayProfiles.cpp src/settings/MachineDisplay.cpp src/settings/Settings.cpp src/settings/Skin.cpp
    src/video/FrameBlend.cpp src/video/NesComposite.cpp src/emu/NesSupport.cpp
    src/platform/Log.cpp src/platform/Paths.cpp src/platform/Png.cpp)
  # The renderer in a hidden window; the cases are skipped where there is no OpenGL 3.3.
  zx_add_desktop_test(desktop_render_tests tests/render_tests.cpp
    src/emu/FrameMailbox.cpp src/emu/NesSupport.cpp src/input/NesControls.cpp src/input/PadButtons.cpp
    src/settings/CrtSettings.cpp src/settings/Settings.cpp src/settings/Skin.cpp
    src/video/CrtPipeline.cpp src/video/FrameBlend.cpp src/video/GL.cpp src/video/GLUtil.cpp
    src/video/NesComposite.cpp src/video/Palette.cpp src/video/Renderer.cpp
    src/platform/Log.cpp src/platform/Paths.cpp src/platform/Png.cpp)
  foreach(t desktop_nes_tests desktop_settings_tests desktop_render_tests)
    target_link_libraries(${t} PRIVATE SDL3::SDL3 nlohmann_json::nlohmann_json)
  endforeach()
endif()
