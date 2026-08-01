/* Builds the TrueType rasterizer implementations: stb_truetype plus its colour-glyph (COLRv0/v1)
   extension, colr_truetype.

   WHY this is a C file and not part of stb_implementation.cpp: colr_truetype's implementation is
   plain C - it relies on implicit void* conversions, implicit int-to-enum conversions and
   out-of-order designated initializers, none of which a C++ compiler accepts. It also has to live
   in the SAME translation unit as stb_truetype's implementation (it uses stb's internal types and
   static helpers - upstream states this explicitly), so stb_truetype's implementation moved here
   with it rather than staying alongside stb_image's. Same third-party convention as
   external/stb/include/stb/stb_vorbis.c: its own C TU behind relaxed warnings, never in-source
   pragmas.

   Both stb single-header implementations are still compiled exactly once across the client:
   stb_image / stb_image_write in stb_implementation.cpp, stb_truetype / colr_truetype here. */
#include "stb_config.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb/stb_truetype.h>

#define COLR_TRUETYPE_IMPLEMENTATION
#include <colr/colr_truetype.h>
