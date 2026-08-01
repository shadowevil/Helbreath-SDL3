#pragma once

// The stb_truetype configuration EVERY translation unit that includes <stb/stb_truetype.h> must
// apply, byte for byte. It lives here rather than being repeated so the two consumers
// (truetype_implementation.c - the one stb_truetype implementation TU - and font.cpp) cannot drift:
// stb_truetype's vertex type is baked into its public header, so two TUs disagreeing about it is a
// silent ODR violation that links fine and then misbehaves at runtime.
//
// WHY the override: colr_truetype (external/colr_truetype) rasterizes COLRv0/v1 colour glyphs by
// TRANSFORMING glyph outlines (COLR layers carry affine transforms), which the stock 16-bit integer
// vertex cannot express. Its documented usage is to pre-define the vertex as float coordinates
// before stb_truetype is compiled; stb explicitly supports this ("#ifndef stbtt_vertex - you can
// predefine this to use different values", stb_truetype.h). The struct name and the two macros
// below are verbatim from colr_truetype.h's own usage block - do not rename them.
//
// Include this BEFORE <stb/stb_truetype.h>, never after.

typedef struct colr_vertex
{
	float x, y, cx, cy, cx1, cy1;
	unsigned char type;
} colr_vertex;

#define stbtt_vertex colr_vertex
#define stbtt_vertex_type float
