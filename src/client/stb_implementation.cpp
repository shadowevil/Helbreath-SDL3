// Builds the stb single-header library implementations in one translation unit.
// Third-party code - this file compiles at a relaxed warning level via per-file
// settings in client.vcxproj (never via in-source pragmas, per coding standards).
#include "shared/util/claude_testing.h"

// NOTE: stb_truetype's implementation is NOT here - it moved to truetype_implementation.c, which it
// now shares with colr_truetype (C-only code that must compile in stb_truetype's own TU). This file
// keeps the image codecs.
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

// PNG writing exists only for the screenshot test hook; release builds ship no encoder
#ifdef DEF_CLAUDE_TESTING
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>
#endif
