# zx::stb - header-only stb_image / stb_image_write (public domain / MIT, see LICENSE).
# Consumers define STB_IMAGE_IMPLEMENTATION / STB_IMAGE_WRITE_IMPLEMENTATION in exactly one .cpp each.
if(NOT TARGET zx::stb)
  add_library(zx_stb INTERFACE)
  add_library(zx::stb ALIAS zx_stb)
  target_include_directories(zx_stb INTERFACE "${CMAKE_CURRENT_LIST_DIR}")
endif()
