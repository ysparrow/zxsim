# zxrun-cli: portable C++17 port of Sources/zxrun/main.swift (see docs/ZXRUN.md).
if(NOT TARGET zx::stb)
  add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/stb ${CMAKE_BINARY_DIR}/third_party/stb)
endif()
add_executable(zxrun-cli main.cpp)
set_target_properties(zxrun-cli PROPERTIES OUTPUT_NAME zxrun FOLDER tools)
target_link_libraries(zxrun-cli PRIVATE zx::zxmachine zx::stb)
if(WIN32)
  target_link_libraries(zxrun-cli PRIVATE shell32)
endif()
zx_set_warnings(zxrun-cli)

# pnghash: decodes a PNG to raw RGBA; used by scripts/golden.* to compare screenshots by pixels.
add_executable(pnghash ${PROJECT_SOURCE_DIR}/scripts/pnghash.cpp)
set_target_properties(pnghash PROPERTIES FOLDER tools)
target_link_libraries(pnghash PRIVATE zx::stb)
zx_set_warnings(pnghash)
add_dependencies(zxrun-cli pnghash)
