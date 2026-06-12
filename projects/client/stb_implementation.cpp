// Builds the stb single-header library implementations in one translation unit.
// Third-party code - this file compiles at a relaxed warning level via per-file
// settings in client.vcxproj (never via in-source pragmas, per coding standards).
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb/stb_image.h>
#include <stb/stb_image_write.h>
#include <stb/stb_truetype.h>
