#pragma once

// The float stb_truetype vertex colr_truetype needs, shared by every TU that includes <stb/stb_truetype.h>
// (one copy, or the ODR breaks). Names are verbatim from colr_truetype.h. Include BEFORE stb_truetype.h.

typedef struct colr_vertex
{
	float x, y, cx, cy, cx1, cy1;
	unsigned char type;
} colr_vertex;

#define stbtt_vertex colr_vertex
#define stbtt_vertex_type float
