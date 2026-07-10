// Builds the stb single-header library implementation in one translation unit.
// Third-party code - this file compiles at a relaxed warning level via per-file
// settings in assetpack.vcxproj (never via in-source pragmas, per coding standards).
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>
