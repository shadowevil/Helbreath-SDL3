// The stb image codecs in one translation unit; relaxed warnings come from client.vcxproj, never pragmas.
#include "shared/util/claude_testing.h"

// stb_truetype's implementation is in truetype_implementation.c, the TU it shares with colr_truetype.
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>

// PNG writing exists only for the screenshot test hook; release builds ship no encoder
#ifdef DEF_CLAUDE_TESTING
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>
#endif
