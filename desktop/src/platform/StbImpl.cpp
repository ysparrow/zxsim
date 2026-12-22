// The single translation unit holding the stb implementations (third_party/stb, zx::stb).
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBIW_WINDOWS_UTF8
#include "stb_image.h"
#include "stb_image_write.h"
