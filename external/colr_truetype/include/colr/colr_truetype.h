//
// colr_truetype.h
//
// colr_truetype is an extension library to stb_truetype.h which adds support for rasterization of COLRv0/1 fonts (aka emoji fonts).
//
// The returned image is premultiplied RGBA image.
//
// Usage:
//		// Define vertex using float coordinates since color rasterization may need to transform the verts.
//		// The actual vertex type does not matter, we just need coords to be floats.
//		typedef struct colr_vertex {
//			float x,y,cx,cy,cx1,cy1;
//			unsigned char type;
//		} colr_vertex;
//		#define stbtt_vertex colr_vertex
//		#define stbtt_vertex_type float
//
//		#define STB_TRUETYPE_IMPLEMENTATION
//		#include "stb_truetype.h"
//		#define COLR_TRUETYPE_IMPLEMENTATION
//		#include "colr_truetype.h"
//
//		stbtt_fontinfo fontinfo = {0};
//		colr_fontinfo colrinfo = {0};
//
//		// Initialize stb_tt font, and related colr font info.
// 		stbtt_InitFont(&fontinfo, data, 0);
//		colr_InitFont(&colrinfo, &fontinfo);
//
//		// Calculate scale from pixel size.
//		float scale = stbtt_ScaleForPixelHeight(&fontinfo, 120);
//
//		// Find glyph index to draw.
//		int codepoint = 0x1F480; // skull
//		int glyph = stbtt_FindGlyphIndex(&fontinfo, codepoint);
//
//		// Rasterize
//		int width = 0, height = 0, xoff = 0, yoff = 0;
//		unsigned char *bmp = colr_GetGlyphBitmapSubpixel(&colrinfo, scale, scale, 0.f, 0.f, glyph, &width, &height, &xoff, &yoff);
//
//		...
//
//		stbtt_FreeBitmap(bmp, fontinfo.userdata);
//
// Note:
// The library uses stb_tt's internal types and functions, so the implementation (COLR_TRUETYPE_IMPLEMENTATION) should be defined in the same file as stbtt's implementation
//

#ifndef __INCLUDE_COLR_H__
#define __INCLUDE_COLR_H__

#ifdef __cplusplus
extern "C" {
#endif


typedef struct {
	const stbtt_fontinfo *stbttinfo;
	int colr;
	int cpal;
	// V0 tables
	int baseGlyphRecordsTable;
	int layerRecordsTable;
	// V1 tables
	int baseGlyphListTable;
	int layerListTable;
	int clipListTable;
} colr_fontinfo;

typedef struct {
	unsigned char r, g, b, a;
} colr_color;

typedef struct {
	float xx, yx, xy, yy, dx, dy;
} colr_transform;

enum {
	COLR_PUSH,
	COLR_POP,
};

typedef enum {
	COLR_COMPOSITE_CLEAR,
	COLR_COMPOSITE_SRC,
	COLR_COMPOSITE_DEST,
	COLR_COMPOSITE_SRC_OVER,
	COLR_COMPOSITE_DEST_OVER,
	COLR_COMPOSITE_SRC_IN,
	COLR_COMPOSITE_DEST_IN,
	COLR_COMPOSITE_SRC_OUT,
	COLR_COMPOSITE_DEST_OUT,
	COLR_COMPOSITE_SRC_ATOP,
	COLR_COMPOSITE_DEST_ATOP,
	COLR_COMPOSITE_XOR,
	COLR_COMPOSITE_PLUS,
	COLR_COMPOSITE_SCREEN,
	COLR_COMPOSITE_OVERLAY,
	COLR_COMPOSITE_DARKEN,
	COLR_COMPOSITE_LIGHTEN,
	COLR_COMPOSITE_COLOR_DODGE,
	COLR_COMPOSITE_COLOR_BURN,
	COLR_COMPOSITE_HARD_LIGHT,
	COLR_COMPOSITE_SOFT_LIGHT,
	COLR_COMPOSITE_DIFFERENCE,
	COLR_COMPOSITE_EXCLUSION,
	COLR_COMPOSITE_MULTIPLY,
	COLR_COMPOSITE_HSL_HUE,
	COLR_COMPOSITE_HSL_SATURATION,
	COLR_COMPOSITE_HSL_COLOR,
	COLR_COMPOSITE_HSL_LUMINOSITY,
} colr_composite;

typedef enum {
	COLR_EXTEND_PAD,
	COLR_EXTEND_REPEAT,
	COLR_EXTEND_REFLECT,
} colr_extend;

typedef struct colr_color_stop {
	colr_color color;
	float offset;
} colr_color_stop;

typedef void colr_clip_callback(int scope, int glyph, void* context);
typedef void colr_group_callback(int scope, colr_composite composite, void* context);
typedef void colr_transform_callback(int scope, colr_transform* transform, void* context);
typedef void colr_solid_color_callback(colr_color color, void* context);
typedef void colr_linear_gradient_callback(float x0, float y0, float x1, float y1, float x2, float y2, colr_extend extend, colr_color_stop* stops, int num_stops, void* context);
typedef void colr_radial_gradient_callback(float x0, float y0, float r0, float x1, float y1, float r1, colr_extend extend, colr_color_stop* stops, int num_stops, void* context);
typedef void colr_sweep_gradient_callback(float cx, float cy, float start_angle, float end_angle, colr_extend extend, colr_color_stop* stops, int num_stops, void* context);

typedef struct {
	colr_clip_callback* clip;
	colr_group_callback* group;
	colr_transform_callback* transform;
	colr_solid_color_callback* solid_color;
	colr_linear_gradient_callback* linear_gradient;
	colr_radial_gradient_callback* radial_gradient;
	colr_sweep_gradient_callback* sweep_gradient;
	void* context;
} colr_paint_callbacks;

// Initializes colr_fontinfo to be used with specific stbtt_fontinfo, retruns 1 if the font is a color font.
STBTT_DEF int colr_InitFont(colr_fontinfo* info, const stbtt_fontinfo *font_info);

// Returns the glyph box of specified glyph.
STBTT_DEF int colr_GetGlyphBox(const colr_fontinfo *info, int glyph, int* x0, int* y0, int* x1, int* y1);

// Rasterizes the specified glyph and returns premultiplied RGBA image representing the glyph.
STBTT_DEF unsigned char *colr_GetGlyphBitmapSubpixel(const colr_fontinfo *info, float scale_x, float scale_y, float shift_x, float shift_y, int glyph, int *width, int *height, int *xoff, int *yoff);

// Paints specified glyph, calling callbacks
STBTT_DEF int colr_PaintGlyph(const colr_fontinfo* info, int glyph, colr_paint_callbacks* cb);

// Debug function to iterate over all glyphs.
STBTT_DEF int colr_DebugGetNextGlyph(const colr_fontinfo* info, int* iter, int *glyph);

// Matrix helpers
STBTT_DEF colr_transform colr_TransformTranslation(float tx, float ty);
STBTT_DEF colr_transform colr_TransformScale(float sx, float sy, float cx, float cy);
STBTT_DEF colr_transform colr_TransformRotation(float a, float cx, float cy);
STBTT_DEF colr_transform colr_TransformSkew(float skew_x, float skew_y, float cx, float cy);
STBTT_DEF colr_transform colr_TransformIdentity(void);
STBTT_DEF colr_transform colr_TransformMult(colr_transform t, colr_transform s);
STBTT_DEF colr_transform colr_TransformInverse(colr_transform t);
STBTT_DEF stbtt_vertex colr_TransformVertex(colr_transform *t, stbtt_vertex v);

#ifdef __cplusplus
}
#endif

#endif // __INCLUDE_COLR_H__


///////////////////////////////////////////////////////////////////////////////
//
//   IMPLEMENTATION
//

#ifdef COLR_TRUETYPE_IMPLEMENTATION

#ifndef STBTT_sin
#include <math.h>
#define STBTT_sin(x)       sin(x)
#endif

#ifndef STBTT_tan
#include <math.h>
#define STBTT_tan(x)       tan(x)
#endif


static stbtt_uint32 ttOFFSET24(stbtt_uint8 *p)  { return (p[0]<<16) + (p[1]<<8) + p[2]; }

static float colr__2f14ToFloat(stbtt_int16 v)
{
	return (float)v / (float)(1<<14);
}

static float colr__16f16ToFloat(stbtt_int32 v)
{
	return (float)((double)v / (double)(1<<16));
}

STBTT_DEF colr_transform colr_TransformTranslation(float tx, float ty)
{
	colr_transform res = { 1, 0, 0, 1, tx, ty };
	return res;
}

STBTT_DEF colr_transform colr_TransformScale(float sx, float sy, float cx, float cy)
{
	colr_transform res = {
		sx, 0, 0, sy,
		(1.f - sx) * cx, (1.f - sy) * cy
	};
	return res;
}

STBTT_DEF colr_transform colr_TransformRotation(float a, float cx, float cy)
{
	const float cs = STBTT_cos(a), sn = STBTT_sin(a);
	colr_transform res = {
		cs, sn, -sn, cs,
		(1.f - cs) * cx + sn * cy, -sn * cx +  (1.f - cs) * cy
	};
	return res;
}

STBTT_DEF colr_transform colr_TransformSkew(float skew_x, float skew_y, float cx, float cy)
{
	const float sx = STBTT_tan(skew_x), sy = STBTT_tan(skew_y);
	colr_transform res = {
		1, sy, sx, 1,
		-sy * cy, -sx * cx
	};
	return res;
}

STBTT_DEF colr_transform colr_TransformIdentity(void)
{
	colr_transform res = { 1, 0,0,1, 0,0 };
	return res;
}

STBTT_DEF colr_transform colr_TransformMult(colr_transform t, colr_transform s)
{
	colr_transform res;
	res.xx = t.xx * s.xx + t.yx * s.xy;
	res.yx = t.xx * s.yx + t.yx * s.yy;
	res.xy = t.xy * s.xx + t.yy * s.xy;
	res.yy = t.xy * s.yx + t.yy * s.yy;
	res.dx = t.dx * s.xx + t.dy * s.xy + s.dx;
	res.dy = t.dx * s.yx + t.dy * s.yy + s.dy;
	return res;
}

STBTT_DEF colr_transform colr_TransformInverse(colr_transform t)
{
	const double det = (double)t.xx * t.yy - (double)t.xy * t.yx;
	if (det > -1e-6 && det < 1e-6)
		return colr_TransformIdentity();
	const double inv_det = 1. / det;
	colr_transform r;
	r.xx = (float)(t.yy * inv_det);
	r.xy = (float)(-t.xy * inv_det);
	r.dx = (float)(((double)t.xy * t.dy - (double)t.yy * t.dx) * inv_det);
	r.yx = (float)(-t.yx * inv_det);
	r.yy = (float)(t.xx * inv_det);
	r.dy = (float)(((double)t.yx * t.dx - (double)t.xx * t.dy) * inv_det);
	return r;
}

STBTT_DEF stbtt_vertex colr_TransformVertex(colr_transform *t, stbtt_vertex v)
{
	stbtt_vertex r = v;
	r.x = v.x * t->xx + v.y * t->xy + t->dx;
	r.y = v.x * t->yx + v.y * t->yy + t->dy;
	if (v.type == STBTT_vcurve || v.type == STBTT_vcubic) {
		r.cx = v.cx * t->xx + v.cy * t->xy + t->dx;
		r.cy = v.cx * t->yx + v.cy * t->yy + t->dy;
	}
	if (v.type == STBTT_vcubic) {
		r.cx1 = v.cx1 * t->xx + v.cy1 * t->xy + t->dx;
		r.cy1 = v.cx1 * t->yx + v.cy1 * t->yy + t->dy;
	}
	return r;
}

STBTT_DEF int colr_InitFont(colr_fontinfo* info, const stbtt_fontinfo *font_info)
{
	stbtt_uint32 colrOffset = stbtt__find_table(font_info->data, font_info->fontstart, "COLR");
	if (!colrOffset) return 0;

	stbtt_uint32 cpalOffset = stbtt__find_table(font_info->data, font_info->fontstart, "CPAL");
	if (!cpalOffset) return 0;

	info->stbttinfo = font_info;
	info->colr = (int)colrOffset;
	info->cpal = (int)cpalOffset;

	stbtt_uint8 *colrTable = info->stbttinfo->data + info->colr;
	// V0
	stbtt_uint16 version = ttUSHORT(colrTable);
	info->baseGlyphRecordsTable = ttLONG(colrTable + 4);
	info->layerRecordsTable = ttLONG(colrTable + 8);

	if (version >= 1) {
		// V1
		info->baseGlyphListTable = ttLONG(colrTable + 14);
		info->layerListTable = ttLONG(colrTable + 18);
		info->clipListTable = ttLONG(colrTable + 22);
	}

	return 1;
}

STBTT_DEF int colr_GetGlyphBox(const colr_fontinfo *info, int glyph, int* x0, int* y0, int* x1, int* y1)
{
	if (!info->clipListTable) {
		return stbtt_GetGlyphBox(info->stbttinfo, glyph, x0, y0, x1, y1);
	}

	stbtt_uint8 *colrTable = info->stbttinfo->data + info->colr;
	stbtt_uint8 *clipListTable = colrTable + info->clipListTable;
	stbtt_uint32 numClips = ttULONG(clipListTable+1);
	stbtt_uint8 *clipRecordsTable = clipListTable + 5;

	int p = 0;
	for (stbtt_uint32 i = 0; i < numClips; i++) {
		stbtt_uint8 *clipRecord = clipRecordsTable + 7 * i;
		int startGlyphID = ttUSHORT(clipRecord);
		int endGlyphID = ttUSHORT(clipRecord + 2);
		if (startGlyphID <= p) {
			int a = 0;
		}
		if (glyph >= startGlyphID && glyph <= endGlyphID) {
			stbtt_uint32 clipOffset = ttOFFSET24(clipRecord + 4);
			break;
		}
		p = endGlyphID;
	}

	// Binary search.
	stbtt_uint32 clipOffset = 0;
	stbtt_int32 l=0, r=numClips-1;
	int needle=glyph;

	while (l <= r) {
		int m = (l + r) >> 1;
		stbtt_uint8 *clipRecord = clipRecordsTable + 7 * m;
		int strawStart = ttUSHORT(clipRecord);
		int strawEnd = ttUSHORT(clipRecord + 2);
		if (needle < strawStart)
			r = m - 1;
		else if (needle > strawEnd)
			l = m + 1;
		else {
			clipOffset = ttOFFSET24(clipRecord + 4);
			break;
		}
	}

	if (!clipOffset)
		return 0;

	stbtt_uint8 *clipBox = clipListTable + clipOffset;
	stbtt_uint8 format = ttBYTE(clipBox);
	if (format != 1 && format != 2)
		return 0;

	*x0 = ttSHORT(clipBox+1);
	*y0 = ttSHORT(clipBox+3);
	*x1 = ttSHORT(clipBox+5);
	*y1 = ttSHORT(clipBox+7);

	return 1;
}

static int colr__findBaseGlyphPaintOffset(const colr_fontinfo* info, int glyph)
{
	stbtt_uint8 *colrTable = info->stbttinfo->data + info->colr;
	stbtt_uint8 *baseGlyphListTable = colrTable + info->baseGlyphListTable;
	stbtt_uint32 numBaseGlyphPaintRecords = ttULONG(baseGlyphListTable);
	stbtt_uint8 *baseGlyphPaintRecords = baseGlyphListTable + 4;

	// Binary search.
	stbtt_int32 l=0, r=(stbtt_int32)numBaseGlyphPaintRecords-1, m;
	int straw, needle=glyph;
	while (l <= r) {
		stbtt_uint16 glyphID;
		m = (l + r) >> 1;
		glyphID = ttUSHORT(baseGlyphPaintRecords + 6 * m);
		straw = (int)glyphID;
		if (needle < straw)
			r = m - 1;
		else if (needle > straw)
			l = m + 1;
		else {
			return ttLONG(baseGlyphPaintRecords + 6 * m + 2);
		}
	}

	return 0;
}

static int colr__findBaseGlyphLayers(const colr_fontinfo* info, int glyph, int* firstLayerIndex)
{
	stbtt_uint8 *colrTable = info->stbttinfo->data + info->colr;

	stbtt_uint16 numBaseGlyphRecords = ttUSHORT(colrTable + 2);
	if (!numBaseGlyphRecords)
		return 0;

	stbtt_uint8 *baseGlyphRecords = colrTable + info->baseGlyphRecordsTable;

	// Binary search.
	stbtt_int32 l=0, r=(stbtt_int32)numBaseGlyphRecords-1, m;
	int straw, needle=glyph;
	while (l <= r) {
		m = (l + r) >> 1;
		stbtt_uint8* baseGlyph = baseGlyphRecords + 6 * m;
		straw = (int)ttUSHORT(baseGlyph);
		if (needle < straw)
			r = m - 1;
		else if (needle > straw)
			l = m + 1;
		else {
			*firstLayerIndex = ttUSHORT(baseGlyph+2); // first layer
			return ttUSHORT(baseGlyph+4); // num layers
		}
	}

	return 0;
}

static colr_color colr__getPaletteColor(const colr_fontinfo* info, int paletteIndex)
{
	stbtt_uint8 *cpal = info->stbttinfo->data + info->cpal;
	stbtt_int32 colorRecordsArrayOffset = ttLONG(cpal + 8);
	stbtt_uint8* colorRecords = cpal + colorRecordsArrayOffset;
	colr_color col;
	col.r = *(colorRecords + paletteIndex * 4 + 2);
	col.g = *(colorRecords + paletteIndex * 4 + 1);
	col.b = *(colorRecords + paletteIndex * 4 + 0);
	col.a = *(colorRecords + paletteIndex * 4 + 3);
	return  col;
}

static colr_color colr__applyAlpha(colr_color col, float a)
{
	colr_color ret = col;
	ret.a = (unsigned char)((float)ret.a * a);
	return ret;
}

static int colr__getColorLine(const colr_fontinfo* info, stbtt_uint8* colorLineTable, int isVar, colr_color_stop* stops, int max_stops, colr_extend* extend)
{
	*extend = ttBYTE(colorLineTable);
	int numStops = (int)ttUSHORT(colorLineTable + 1);
	if (numStops > max_stops) numStops = max_stops;
	stbtt_uint8 *colorStop = colorLineTable + 3;
	for (int i = 0; i < numStops; i++) {
		stbtt_int16 stopOffset = ttSHORT(colorStop);
		stbtt_uint16 paletteIndex = ttUSHORT(colorStop + 2);
		stbtt_int16 alpha = ttSHORT(colorStop + 4);

		colr_color_stop* stop = &stops[i];
		stop->offset = colr__2f14ToFloat(stopOffset);
		stop->color = colr__getPaletteColor(info, paletteIndex);
		stop->color = colr__applyAlpha(stop->color, colr__2f14ToFloat(alpha));

		colorStop += isVar ? 10 : 6;
	}
	return numStops;
}

static colr_transform colr__getAffine23(const colr_fontinfo* info, stbtt_uint8* affine23Table)
{
	colr_transform t;
	t.xx = colr__16f16ToFloat(ttLONG(affine23Table+0));
	t.yx = colr__16f16ToFloat(ttLONG(affine23Table+4));
	t.xy = colr__16f16ToFloat(ttLONG(affine23Table+8));
	t.yy = colr__16f16ToFloat(ttLONG(affine23Table+12));
	t.dx = colr__16f16ToFloat(ttLONG(affine23Table+16));
	t.dy = colr__16f16ToFloat(ttLONG(affine23Table+20));
	return t;
}

static void colr__handlePaint(colr_paint_callbacks* cb, const colr_fontinfo* info, stbtt_uint8* paintTable, int depth)
{
	if (depth > 32) // prevent very deep recursion.
		return;

	stbtt_uint8 format = *(paintTable + 0);
	if (format == 1) {
		// PaintColrLayers
		stbtt_uint8 numLayers = ttBYTE(paintTable + 1);
		stbtt_uint32 firstLayerIndex = ttULONG(paintTable+2);
		stbtt_uint8 *layerListTable = info->stbttinfo->data + info->colr + info->layerListTable;
		for (stbtt_uint32 i = 0; i < numLayers; i++) {
			stbtt_int32 paintOffset = ttLONG(layerListTable + 4 + (firstLayerIndex + i) * 4);
			colr__handlePaint(cb, info, layerListTable + paintOffset, depth+1);
		}
	} else if (format == 2 || format == 3) {
		// PaintSolid & PaintVarSolid
		stbtt_uint16 paletteIndex = ttUSHORT(paintTable+1);
		stbtt_int16 alpha = ttSHORT(paintTable+3); // 2f14
		colr_color color = colr__getPaletteColor(info, paletteIndex);
		color = colr__applyAlpha(color, colr__2f14ToFloat(alpha)); // premult instead?
		cb->solid_color(color, cb->context);
	} else if (format == 4 || format == 5) {
		// PaintLinearGradient & PaintVarLinearGradient
		stbtt_uint32 colorLineOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 x0 = ttSHORT(paintTable+4);
		stbtt_int16 y0 = ttSHORT(paintTable+6);
		stbtt_int16 x1 = ttSHORT(paintTable+8);
		stbtt_int16 y1 = ttSHORT(paintTable+10);
		stbtt_int16 x2 = ttSHORT(paintTable+12);
		stbtt_int16 y2 = ttSHORT(paintTable+14);
		colr_extend extend = 0;
		colr_color_stop stops[32];
		int numStops = colr__getColorLine(info, paintTable + colorLineOffset, format == 5, stops, 32, &extend);
		cb->linear_gradient(x0,y0, x1,y1, x2,y2, extend, stops, numStops, cb->context);
	} else if (format == 6 || format == 7) {
		// PaintRadialGradient & PaintVarRadialGradient
		stbtt_uint32 colorLineOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 x0 = ttSHORT(paintTable+4);
		stbtt_int16 y0 = ttSHORT(paintTable+6);
		stbtt_uint16 r0 = ttUSHORT(paintTable+8);
		stbtt_int16 x1 = ttSHORT(paintTable+10);
		stbtt_int16 y1 = ttSHORT(paintTable+12);
		stbtt_uint16 r1 = ttUSHORT(paintTable+14);
		colr_extend extend = 0;
		colr_color_stop stops[32];
		int numStops = colr__getColorLine(info, paintTable + colorLineOffset, format == 7, stops, 32, &extend);
		cb->radial_gradient(x0,y0,r0, x1,y1,r1, extend, stops, numStops, cb->context);
	} else if (format == 8 || format == 9) {
		// PaintSweepGradient & PaintVarSweepGradient
		stbtt_uint32 colorLineOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 cx = ttSHORT(paintTable+4);
		stbtt_int16 cy = ttSHORT(paintTable+6);
		float start_angle = (colr__2f14ToFloat(ttSHORT(paintTable+8)) + 1) * 3.1415927f;
		float end_angle = (colr__2f14ToFloat(ttSHORT(paintTable+10)) + 1) * 3.1415927f;
		colr_extend extend = 0;
		colr_color_stop stops[32];
		int numStops = colr__getColorLine(info, paintTable + colorLineOffset, format == 9, stops, 32, &extend);
		cb->sweep_gradient(cx,cy, start_angle,end_angle, extend, stops, numStops, cb->context);
	} else if (format == 10) {
		// PaintGlyph
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_uint16 glyphID = ttUSHORT(paintTable+4);
		cb->clip(COLR_PUSH, glyphID, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->clip(COLR_POP, 0, cb->context);
	} else if (format == 11) {
		// PaintColrGlyph
		stbtt_uint16 glyphID = ttUSHORT(paintTable+1);
		stbtt_uint32 paintOffset = colr__findBaseGlyphPaintOffset(info, glyphID);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
	} else if (format == 12 || format == 13) {
		// PaintTransform & PaintVarTransform
		stbtt_uint32 transformOffset = ttOFFSET24(paintTable+4);
		colr_transform t = colr__getAffine23(info, paintTable + transformOffset);
		cb->transform(COLR_PUSH, &t, cb->context);
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 14 || format == 15) {
		// PaintTranslate
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 dx = ttSHORT(paintTable+4);
		stbtt_int16 dy = ttSHORT(paintTable+6);
		colr_transform t = colr_TransformTranslation(dx, dy);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 16 || format == 17) {
		// PaintScale & PaintVarScale
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 sx = ttSHORT(paintTable+4);
		stbtt_int16 sy = ttSHORT(paintTable+6);
		colr_transform t = colr_TransformScale(colr__2f14ToFloat(sx), colr__2f14ToFloat(sy), 0, 0);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 18 || format == 19) {
		// PaintScaleAroundCenter & PaintVarScaleAroundCenter
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 sx = ttSHORT(paintTable+4);
		stbtt_int16 sy = ttSHORT(paintTable+6);
		stbtt_int16 cx = ttSHORT(paintTable+8);
		stbtt_int16 cy = ttSHORT(paintTable+10);
		colr_transform t = colr_TransformScale(colr__2f14ToFloat(sx), colr__2f14ToFloat(sy), cx, cy);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 20 || format == 21) {
		// PaintScaleUniform & PaintVarScaleUniform
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 scale = ttSHORT(paintTable+4);
		colr_transform t = colr_TransformScale(colr__2f14ToFloat(scale), colr__2f14ToFloat(scale), 0, 0);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 22 || format == 23) {
		// PaintScaleUniformAroundCenter & PaintVarScaleUniformAroundCenter
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 scale = ttSHORT(paintTable+4);
		stbtt_int16 cx = ttSHORT(paintTable+6);
		stbtt_int16 cy = ttSHORT(paintTable+8);
		colr_transform t = colr_TransformScale(colr__2f14ToFloat(scale), colr__2f14ToFloat(scale), cx, cy);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 24 || format == 25) {
		// PaintRotate & PaintVarRotate
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 angle = ttSHORT(paintTable+4);
		colr_transform t = colr_TransformRotation(colr__2f14ToFloat(angle) * 3.1415927f, 0, 0);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 26 || format == 27) {
		// PaintRotateAroundCenter & PaintVarRotateAroundCenter
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 angle = ttSHORT(paintTable+4);
		stbtt_int16 cx = ttSHORT(paintTable+6);
		stbtt_int16 cy = ttSHORT(paintTable+8);
		colr_transform t = colr_TransformRotation(colr__2f14ToFloat(angle) * 3.1415927f, cx, cy);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 28 || format == 29) {
		// PaintSkew & PaintVarSkew
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 xSkewAngle = ttSHORT(paintTable+4);
		stbtt_int16 ySkewAngle = ttSHORT(paintTable+6);
		colr_transform t = colr_TransformSkew(colr__2f14ToFloat(xSkewAngle) * 3.1415927f, colr__2f14ToFloat(ySkewAngle) * 3.1415927f, 0, 0);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 30 || format == 31) {
		// PaintSkewAroundCenter & PaintVarSkewAroundCenter
		stbtt_uint32 paintOffset = ttOFFSET24(paintTable+1);
		stbtt_int16 xSkewAngle = ttSHORT(paintTable+4);
		stbtt_int16 ySkewAngle = ttSHORT(paintTable+6);
		stbtt_int16 cx = ttSHORT(paintTable+8);
		stbtt_int16 cy = ttSHORT(paintTable+10);
		colr_transform t = colr_TransformSkew(colr__2f14ToFloat(xSkewAngle) * 3.1415927f, colr__2f14ToFloat(ySkewAngle) * 3.1415927f, cx, cy);
		cb->transform(COLR_PUSH, &t, cb->context);
		colr__handlePaint(cb, info, paintTable + paintOffset, depth+1);
		cb->transform(COLR_POP, NULL, cb->context);
	} else if (format == 32) {
		// PaintComposite
		stbtt_uint32 sourcePaintOffset = ttOFFSET24(paintTable+1);
		colr_composite composite = ttBYTE(paintTable+4);
		stbtt_uint32 backDropPaintOffset = ttOFFSET24(paintTable+5);
		cb->group(COLR_PUSH, 0, cb->context);
		colr__handlePaint(cb, info, paintTable + sourcePaintOffset, depth+1);
		cb->group(COLR_PUSH, 0, cb->context);
		colr__handlePaint(cb, info, paintTable + backDropPaintOffset, depth+1);
		cb->group(COLR_POP, composite, cb->context);
		cb->group(COLR_POP, COLR_COMPOSITE_SRC_OVER, cb->context);
	}
}

STBTT_DEF int colr_DebugGetNextGlyph(const colr_fontinfo* info, int* iter, int *glyph)
{
	if (info->baseGlyphListTable && info->clipListTable) {
		// V1
		stbtt_uint8 *colrTable = info->stbttinfo->data + info->colr;
		stbtt_uint8 *baseGlyphListTable = colrTable + info->baseGlyphListTable;

		stbtt_uint32 numBaseGlyphPaintRecords = ttULONG(baseGlyphListTable);
		if ((*iter) >= (int)numBaseGlyphPaintRecords)
			return 0;

		stbtt_uint8 *baseGlyphPaintRecords = baseGlyphListTable + 4;
		*glyph = ttUSHORT(baseGlyphPaintRecords + 6 * (*iter));
		*iter = *iter + 1;

		return 1;
	}

	if (info->baseGlyphRecordsTable && info->layerRecordsTable) {
		// V0
		stbtt_uint8 *colrTable = info->stbttinfo->data + info->colr;
		stbtt_uint16 numBaseGlyphRecords = ttUSHORT(colrTable + 2);
		if ((*iter) >= (int)numBaseGlyphRecords)
			return 0;

		stbtt_uint8 *baseGlyphRecords = colrTable + info->baseGlyphRecordsTable;
		*glyph = ttUSHORT(baseGlyphRecords + 6 * (*iter));
		*iter = *iter + 1;

		return 1;
	}
	return 0;
}

STBTT_DEF int colr_PaintGlyph(const colr_fontinfo* info, int glyph, colr_paint_callbacks* cb)
{
	if (info->baseGlyphListTable && info->clipListTable) {
		// V1
		int paintTableOffset = colr__findBaseGlyphPaintOffset(info, glyph);
		if (paintTableOffset != 0) {
			stbtt_uint8 *colrTable = info->stbttinfo->data + info->colr;
			stbtt_uint8 *baseGlyphListTable = colrTable + info->baseGlyphListTable;
			colr__handlePaint(cb, info, baseGlyphListTable + paintTableOffset, 0);
			return 1;
		}
	}

	if (info->baseGlyphRecordsTable && info->layerRecordsTable) {
		// V0
		int firstLayerIdx = 0;
		int layerCount = colr__findBaseGlyphLayers(info, glyph, &firstLayerIdx);
		if (layerCount) {
			stbtt_uint8 *layerRecordsTable = info->stbttinfo->data + info->colr + info->layerRecordsTable;
			for (int i = 0; i < layerCount; i++) {
				stbtt_uint8* layerRecord = layerRecordsTable + (firstLayerIdx+i) * 4;
				stbtt_uint16 layerGlyphId = ttUSHORT(layerRecord);
				stbtt_uint16 paletteIndex = ttUSHORT(layerRecord+2);
				colr_color color = colr__getPaletteColor(info, paletteIndex);
				cb->clip(COLR_PUSH, layerGlyphId, cb->context);
				cb->solid_color(color, cb->context);
				cb->clip(COLR_POP, layerGlyphId, cb->context);
			}
			return 1;
		}
	}

	return 0;
}

STBTT_DEF void colr_GetGlyphBitmapBoxSubpixel(const colr_fontinfo *font, int glyph, float scale_x, float scale_y,float shift_x, float shift_y, int *ix0, int *iy0, int *ix1, int *iy1)
{
	int x0=0,y0=0,x1,y1; // =0 suppresses compiler warning
	if (!colr_GetGlyphBox(font, glyph, &x0,&y0,&x1,&y1)) {
		// e.g. space character
		if (ix0) *ix0 = 0;
		if (iy0) *iy0 = 0;
		if (ix1) *ix1 = 0;
		if (iy1) *iy1 = 0;
	} else {
		// move to integral bboxes (treating pixels as little squares, what pixels get touched)?
		if (ix0) *ix0 = STBTT_ifloor( x0 * scale_x + shift_x);
		if (iy0) *iy0 = STBTT_ifloor(-y1 * scale_y + shift_y);
		if (ix1) *ix1 = STBTT_iceil ( x1 * scale_x + shift_x);
		if (iy1) *iy1 = STBTT_iceil (-y0 * scale_y + shift_y);
	}
}

// Multiplies color with alpha per component
static inline colr_color colr__colorMulAlpha(colr_color col, stbtt_uint8 alpha)
{
	const stbtt_uint32 u = *(stbtt_uint32*)&col;
	stbtt_uint32 rb = u & 0x00ff00ff;
	rb *= (stbtt_uint32)alpha;
	rb += 0x00800080;
	rb += (rb >> 8) & 0x00ff00ff;
	rb &= 0xff00ff00;

	stbtt_uint32 ga = (u >> 8) & 0x00ff00ff;
	ga *= (stbtt_uint32)alpha;
	ga += 0x00800080;
	ga += (ga >> 8) & 0x00ff00ff;
	ga &= 0xff00ff00;

	const stbtt_uint32 r = ga | (rb >> 8);
	return *(const colr_color*)&r;
}

// Adds A to B per component
static inline colr_color colr__colorAdd(colr_color a, colr_color b)
{
	const stbtt_uint32 au = *(stbtt_uint32*)&a;
	const stbtt_uint32 bu = *(stbtt_uint32*)&b;

	stbtt_uint32 rb = au & 0x00ff00ff;
	rb += bu & 0x00ff00ff;
	rb &= 0x00ff00ff;

	stbtt_uint32 ga = (au >> 8) & 0x00ff00ff;
	ga += (bu >> 8) & 0x00ff00ff;
	ga &= 0x00ff00ff;

	const stbtt_uint32 r = (ga << 8) | rb;
	return *(const colr_color*)&r;
}

// Blends A over B using mask t (premultiplied colors)
static inline colr_color colr__colorBlendWithMask(colr_color a, colr_color b, stbtt_uint8 t)
{
	b = colr__colorMulAlpha(b, t);
	if (b.a == 255)
		return b;
	if (b.a == 0)
		return a;
	a = colr__colorMulAlpha(a, 255 - b.a);
	return colr__colorAdd(a, b);
}

// Interpolates from A to B (premultiplied colors)
static inline colr_color colr__colorLerpf(colr_color a, colr_color b, float t)
{
	const int ti = (int)(t * 255.0f);
	a = colr__colorMulAlpha(a, (stbtt_uint8)(255 - ti));
	b = colr__colorMulAlpha(b, (stbtt_uint8)ti);
	return colr__colorAdd(a, b);
}

static inline stbtt_int32 colr__mul255(stbtt_int32 a, stbtt_int32 b)
{
	a *= b;
	a += 0x80;
	a += a >> 8;
	return a >> 8;
}

static inline colr_color colr__colorPremult(colr_color col)
{
	const stbtt_int32 a = col.a;
	const stbtt_int32 r = colr__mul255(col.r, a);
	const stbtt_int32 g = colr__mul255(col.g, a);
	const stbtt_int32 b = colr__mul255(col.b, a);
	colr_color res;
	res.r = (stbtt_uint8)r;
	res.g = (stbtt_uint8)g;
	res.b = (stbtt_uint8)b;
	res.a = (stbtt_uint8)a;
	return res;
}

static inline colr_color colr__colorUnpremult(colr_color col)
{
	stbtt_int32 r = 0, g = 0, b = 0, a = 0;
	a = col.a;
	if (a > 0) {
		r = ((stbtt_int32)col.r * 255) / a;
		g = ((stbtt_int32)col.g * 255) / a;
		b = ((stbtt_int32)col.b * 255) / a;
	}
	colr_color res;
	res.r = (stbtt_uint8)r;
	res.g = (stbtt_uint8)g;
	res.b = (stbtt_uint8)b;
	res.a = (stbtt_uint8)a;
	return res;
}

#ifndef COLR_MAX_TRANSFORM_STACK
#define COLR_MAX_TRANSFORM_STACK 16
#endif

#ifndef COLR_MAX_MASK_STACK
#define COLR_MAX_MASK_STACK 8
#endif

#ifndef COLR_MAX_GROUP_STACK
#define COLR_MAX_GROUP_STACK 8
#endif

typedef struct {
	stbtt__bitmap bmp;
	int minx, miny, maxx, maxy;
} colr__draw_mask;

typedef struct {
	const colr_fontinfo* info;
	int width;
	int height;
	int ix0;
	int iy0;
	float scale_x;
	float scale_y;
	float shift_x;
	float shift_y;
	colr_transform transforms[COLR_MAX_TRANSFORM_STACK];
	int num_transforms;
	colr__draw_mask masks[COLR_MAX_MASK_STACK];
	int num_masks;
	stbtt__bitmap groups[COLR_MAX_GROUP_STACK];
	int num_groups;
} colr__draw_context_t;

static void colr__rasterizeMask(colr__draw_context_t *ctx, int glyph)
{
	if (!ctx->num_masks) return;

	const colr_fontinfo *info = ctx->info;
	colr__draw_mask* mask = &ctx->masks[ctx->num_masks-1];

	stbtt_vertex *vertices;
	int num_verts = stbtt_GetGlyphShape(info->stbttinfo, glyph, &vertices);
	if (!num_verts) {
		mask->minx = 0;
		mask->miny = 0;
		mask->maxx = 0;
		mask->maxy = 0;
		return;
	}

	// Transform vertices
	colr_transform t = ctx->num_transforms > 0 ? ctx->transforms[ctx->num_transforms-1] : colr_TransformIdentity();

	float x0 = 65536.f;
	float y0 = 65536.f;
	float x1 = -65536.f;
	float y1 = -65536.f;
	for (int i = 0; i < num_verts; i++) {
		stbtt_vertex* v = &vertices[i];
		*v = colr_TransformVertex(&t, *v);
		x0 = STBTT_min(x0, v->x);
		y0 = STBTT_min(y0, v->y);
		x1 = STBTT_max(x1, v->x);
		y1 = STBTT_max(y1, v->y);
		if (v->type == STBTT_vcurve || v->type == STBTT_vcubic) {
			x0 = STBTT_min(x0, v->cx);
			y0 = STBTT_min(y0, v->cy);
			x1 = STBTT_max(x1, v->cx);
			y1 = STBTT_max(y1, v->cy);
		}
		if (v->type == STBTT_vcubic) {
			x0 = STBTT_min(x0, v->cx1);
			y0 = STBTT_min(y0, v->cy1);
			x1 = STBTT_max(x1, v->cx1);
			y1 = STBTT_max(y1, v->cy1);
		}
	}

	int ix0 = STBTT_ifloor( x0 * ctx->scale_x + ctx->shift_x);
	int iy0 = STBTT_ifloor(-y1 * ctx->scale_y + ctx->shift_y);
	int ix1 = STBTT_iceil ( x1 * ctx->scale_x + ctx->shift_x);
	int iy1 = STBTT_iceil (-y0 * ctx->scale_y + ctx->shift_y);

	mask->minx = STBTT_max(mask->minx, ix0 - ctx->ix0);
	mask->miny = STBTT_max(mask->miny, iy0 - ctx->iy0);
	mask->maxx = STBTT_min(mask->maxx, ix1 - ctx->ix0);
	mask->maxy = STBTT_min(mask->maxy, iy1 - ctx->iy0);

	if (mask->minx < mask->maxx && mask->miny < mask->maxy)
		stbtt_Rasterize(&mask->bmp, 0.35f, vertices, num_verts, ctx->scale_x, ctx->scale_y, ctx->shift_x, ctx->shift_y, ctx->ix0, ctx->iy0, 1, info->stbttinfo->userdata);

	STBTT_free(vertices, info->stbttinfo->userdata);
}

static void colr__drawClip(int scope, int glyph, void* context)
{
	colr__draw_context_t *ctx = context;
	if (scope == COLR_PUSH) {
		// Rasterize new mask
		if (ctx->num_masks+1 <= COLR_MAX_MASK_STACK) {
			if (!ctx->masks[ctx->num_masks].bmp.pixels) {
				ctx->masks[ctx->num_masks].bmp.w = ctx->width;
				ctx->masks[ctx->num_masks].bmp.h = ctx->height;
				ctx->masks[ctx->num_masks].bmp.stride = ctx->width;
				ctx->masks[ctx->num_masks].bmp.pixels = (unsigned char *)STBTT_malloc(ctx->width * ctx->height, ctx->info->stbttinfo->userdata);
				memset(ctx->masks[ctx->num_masks].bmp.pixels, 0xff, ctx->width * ctx->height);
			}

			if (ctx->num_masks > 1) {
				ctx->masks[ctx->num_masks].minx = ctx->masks[ctx->num_masks-1].minx;
				ctx->masks[ctx->num_masks].miny = ctx->masks[ctx->num_masks-1].miny;
				ctx->masks[ctx->num_masks].maxx = ctx->masks[ctx->num_masks-1].maxx;
				ctx->masks[ctx->num_masks].maxy = ctx->masks[ctx->num_masks-1].maxy;
			} else {
				ctx->masks[ctx->num_masks].minx = 0;
				ctx->masks[ctx->num_masks].miny = 0;
				ctx->masks[ctx->num_masks].maxx = ctx->width;
				ctx->masks[ctx->num_masks].maxy = ctx->height;
			}

			ctx->num_masks++;
			colr__rasterizeMask(ctx, glyph);

			// Combine with previous mask
			if (ctx->num_masks > 1) {
				colr__draw_mask* prev_mask = &ctx->masks[ctx->num_masks-2];
				colr__draw_mask* cur_mask = &ctx->masks[ctx->num_masks-1];
				for (int y = cur_mask->miny; y < cur_mask->maxy; y++) {
					unsigned char* pm = prev_mask->bmp.pixels + prev_mask->bmp.stride * y;
					unsigned char* cm = cur_mask->bmp.pixels + cur_mask->bmp.stride * y;
					for (int x = cur_mask->minx; x < cur_mask->maxx; x++) {
						*cm = STBTT_min(*cm, *pm);
						cm++;
						pm++;
					}
				}
			}
		}
	}
	if (scope == COLR_POP) {
		if (ctx->num_masks > 0)
			ctx->num_masks--;
	}
}


static inline colr_color colr_colorBlend(colr_color dst, colr_color src)
{
	dst = colr__colorMulAlpha(dst, 255 - src.a);
	return colr__colorAdd(dst, src);
}

typedef void colr__line_blend_func(const colr_color* x_src, colr_color* x_dst, int blend_w);

static void colr__lineBlendDest(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	// Nop
}

static void colr__lineBlendClear(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	memset(x_dst, 0, blend_w * sizeof(colr_color));
}

static void colr__lineBlendSrc(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	memcpy(x_dst, x_src, blend_w * sizeof(colr_color));
}

static void colr__lineBlendSrcOver(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	for (int x = 0; x < blend_w; x++) {
		if (x_src->a == 255)
			*x_dst = *x_src;
		else if (x_src->a > 0)
			*x_dst = colr_colorBlend(*x_dst, *x_src);
		x_src++;
		x_dst++;
	}
}

static void colr__lineBlendDestOver(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	for (int x = 0; x < blend_w; x++) {
		if (x_dst->a == 255)
			*x_dst = *x_src;
		else if (x_dst->a > 0)
			*x_dst = colr_colorBlend(*x_src, *x_dst);
		x_src++;
		x_dst++;
	}
}

static void colr__lineBlendSrcIn(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	for (int x = 0; x < blend_w; x++) {
		*x_dst = colr__colorMulAlpha(*x_src, x_dst->a);
		x_src++;
		x_dst++;
	}
}

static void colr__lineBlendDestIn(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	for (int x = 0; x < blend_w; x++) {
		*x_dst = colr__colorMulAlpha(*x_dst, x_src->a);
		x_src++;
		x_dst++;
	}
}

static void colr__lineBlendSrcOut(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	for (int x = 0; x < blend_w; x++) {
		*x_dst = colr__colorMulAlpha(*x_src, 255 - x_dst->a);
		x_src++;
		x_dst++;
	}
}

static void colr__lineBlendDestOut(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	for (int x = 0; x < blend_w; x++) {
		*x_dst = colr__colorMulAlpha(*x_dst, 255 - x_src->a);
		x_src++;
		x_dst++;
	}
}

// Soft light D(Cb)
// if(Cb <= 0.25)
//	 D(Cb) = ((16 * Cb - 12) x Cb + 4) x Cb
// else
//	 D(Cb) = sqrt(Cb)
static const stbtt_uint8 g_softlight_sqrt_lut[256] = {
	0,   3,   7,  11,  15,  18,  22,  25,  29,  32,  35,  38,  41,  44,  47,  50,
   52,  55,  58,  60,  63,  65,  67,  70,  72,  74,  76,  78,  80,  82,  84,  86,
   87,  89,  91,  92,  94,  96,  97,  99, 100, 101, 103, 104, 105, 107, 108, 109,
  110, 111, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126,
  127, 128, 129, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 141,
  142, 143, 144, 145, 146, 147, 148, 148, 149, 150, 151, 152, 153, 153, 154, 155,
  156, 157, 158, 158, 159, 160, 161, 162, 162, 163, 164, 165, 165, 166, 167, 168,
  168, 169, 170, 171, 171, 172, 173, 174, 174, 175, 176, 177, 177, 178, 179, 179,
  180, 181, 182, 182, 183, 184, 184, 185, 186, 186, 187, 188, 188, 189, 190, 190,
  191, 192, 192, 193, 194, 194, 195, 196, 196, 197, 198, 198, 199, 200, 200, 201,
  201, 202, 203, 203, 204, 205, 205, 206, 206, 207, 208, 208, 209, 210, 210, 211,
  211, 212, 213, 213, 214, 214, 215, 216, 216, 217, 217, 218, 218, 219, 220, 220,
  221, 221, 222, 222, 223, 224, 224, 225, 225, 226, 226, 227, 228, 228, 229, 229,
  230, 230, 231, 231, 232, 233, 233, 234, 234, 235, 235, 236, 236, 237, 237, 238,
  238, 239, 240, 240, 241, 241, 242, 242, 243, 243, 244, 244, 245, 245, 246, 246,
  247, 247, 248, 248, 249, 249, 250, 250, 251, 251, 252, 252, 253, 253, 254, 255,
};

static inline stbtt_uint8 colr__softlight(int cb, int cs)
{
	int res = 0;
	if (cs <= 127) {
		// Cb - (1 - 2*Cs) * Cb * (1 - Cb)
		res = cb - ((255 - 2*cs) * cb * (255 - cb)) / (255*255);
	} else {
		// Cb + (2*Cs - 1) * (D(Cb) - Cb)
		int d_cb = g_softlight_sqrt_lut[cb];
		res = cb + ((2*cb - 255) * (d_cb - cb)) / 255;
	}
	return res < 0 ? 0 : res > 255 ? 255 : (stbtt_uint8)res;
}

static colr_color colr__blendSoftLight(colr_color a, colr_color b) {
	if (a.r != 0 || a.g != 0 || a.b != 0) {
		int asd = 0;
	}
	colr_color ua = colr__colorUnpremult(a);
	colr_color ub = colr__colorUnpremult(b);
	colr_color bc;
	bc.r = colr__softlight((int)ua.r, (int)ub.r);
	bc.g = colr__softlight((int)ua.g, (int)ub.g);
	bc.b = colr__softlight((int)ua.b, (int)ub.b);
	bc.a = b.a;
	bc = colr__colorPremult(bc);
	return colr_colorBlend(a, bc);
}

static void colr__lineBlendSoftLight(const colr_color* x_src, colr_color* x_dst, int blend_w)
{
	for (int x = 0; x < blend_w; x++) {
		*x_dst = colr__blendSoftLight(*x_dst, *x_src);
		x_src++;
		x_dst++;
	}
}

static void colr__bitmapBlend(const stbtt__bitmap* src, stbtt__bitmap* dst, int minx, int miny, int maxx, int maxy, colr__line_blend_func* blend_line)
{
	const int src_stride = src->stride;
	const int dst_stride = dst->stride;
	const int blend_w = maxx - minx;

	for (int y = miny; y < maxy; y++) {
		const colr_color* x_src = (colr_color*)(src->pixels + (y * src_stride)) + minx;
		colr_color* x_dst = (colr_color*)(dst->pixels + (y * dst_stride)) + minx;
		blend_line(x_src, x_dst, blend_w);
	}
}

// blend functions in order of colr_composite
static colr__line_blend_func* g_blend_funcs[] = {
	&colr__lineBlendClear,		// clear
	&colr__lineBlendSrc,		// src
	&colr__lineBlendDest,		// dest
	&colr__lineBlendSrcOver,	// src over
	&colr__lineBlendDestOver,	// dest over
	&colr__lineBlendSrcIn,		// src in
	&colr__lineBlendDestIn,		// dest in
	&colr__lineBlendSrcOut,		// src out
	&colr__lineBlendDestOut,	// dest out
	&colr__lineBlendClear,		// src atop (unsupported)
	&colr__lineBlendClear,		// dest atop (unsupported)
	&colr__lineBlendClear,		// xor (unsupported)
	&colr__lineBlendClear,		// plus (unsupported)
	&colr__lineBlendClear,		// screen (unsupported)
	&colr__lineBlendClear,		// overlay (unsupported)
	&colr__lineBlendClear,		// darken (unsupported)
	&colr__lineBlendClear,		// lighten (unsupported)
	&colr__lineBlendClear,		// color dodge (unsupported)
	&colr__lineBlendClear,		// color burn (unsupported)
	&colr__lineBlendClear,		// hard light (unsupported)
	&colr__lineBlendSoftLight,	// soft light (unsupported)
	&colr__lineBlendClear,		// difference (unsupported)
	&colr__lineBlendClear,		// exclusion (unsupported)
	&colr__lineBlendClear,		// multiply (unsupported)
	&colr__lineBlendClear,		// hue (unsupported)
	&colr__lineBlendClear,		// color (unsupported)
	&colr__lineBlendClear,		// luminosity (unsupported)
};

static void colr__drawGroup(int scope, colr_composite composite, void* context)
{
	colr__draw_context_t *ctx = context;

	if (scope == COLR_PUSH) {
		if (ctx->num_groups+1 < COLR_MAX_GROUP_STACK) {
			ctx->num_groups++;
			stbtt__bitmap* bmp = &ctx->groups[ctx->num_groups-1];
			if (!bmp->pixels) {
				bmp->w = ctx->width;
				bmp->h = ctx->height;
				bmp->stride = ctx->width*4;
				bmp->pixels = (unsigned char *)STBTT_malloc(bmp->w * bmp->h * 4, ctx->info->stbttinfo->userdata);
			}
			STBTT_memset(bmp->pixels, 0, bmp->w * bmp->h * 4);
		}
	} else {
		if (ctx->num_groups > 0) {
			ctx->num_groups--;
			if (ctx->num_groups > 0) {
				stbtt__bitmap* bg = &ctx->groups[ctx->num_groups-1];
				stbtt__bitmap* fg = &ctx->groups[ctx->num_groups];
				int minx = 0;
				int miny = 0;
				int maxx = ctx->width;
				int maxy = ctx->height;
				if (ctx->num_masks > 0) {
					colr__draw_mask* mask = &ctx->masks[ctx->num_masks-1];
					minx = mask->minx;
					miny = mask->miny;
					maxx = mask->maxx;
					maxy = mask->maxy;
				}

				colr__line_blend_func* blend_line = g_blend_funcs[composite];
				colr__bitmapBlend(fg, bg, minx, miny, maxx, maxy, blend_line);
			}
		}
	}
}

static void colr__drawTransform(int scope, colr_transform* transform, void* context)
{
	colr__draw_context_t *ctx = context;
	if (scope == COLR_PUSH) {
		if (ctx->num_transforms+1 < COLR_MAX_TRANSFORM_STACK) {
			if (ctx->num_transforms > 0)
				ctx->transforms[ctx->num_transforms] = colr_TransformMult(*transform, ctx->transforms[ctx->num_transforms-1]);
			else
				ctx->transforms[ctx->num_transforms] = *transform;
			ctx->num_transforms++;
		}
	}
	if (scope == COLR_POP) {
		if(ctx->num_transforms > 0)
			ctx->num_transforms--;
	}
}

static void colr__drawSolidColor(colr_color color, void* context)
{
	colr__draw_context_t *ctx = context;
	if (!ctx->num_groups || !ctx->num_masks)
		return;

	color = colr__colorPremult(color);

	stbtt__bitmap* group = &ctx->groups[ctx->num_groups - 1];
	colr__draw_mask* mask = &ctx->masks[ctx->num_masks - 1];
	const int group_stride = group->stride;
	const int mask_stride = mask->bmp.stride;
	const int fill_w = mask->maxx - mask->minx;

	for (int y = mask->miny; y < mask->maxy; y++) {
		const unsigned char* x_mask = mask->bmp.pixels + (y * mask_stride) + mask->minx;
		colr_color* x_layer = (colr_color*)(group->pixels + (y * group_stride)) + mask->minx;
		for (int x = 0; x < fill_w; x++) {
			if (*x_mask > 0)
				*x_layer = colr__colorBlendWithMask(*x_layer, color, *x_mask);
			x_mask++;
			x_layer++;
		}
	}
}


static void colr__sortStops(colr_color_stop* stops, int n)
{
	for (int i=1; i < n; ++i) {
		colr_color_stop x = stops[i];
		int j = i;
		while (j > 0 && stops[j-1].offset > x.offset) {
			stops[j] = stops[j-1];
			--j;
		}
		if (i != j)
			stops[j] = x;
	}
}

static void colr__prepareColorStops(colr_color_stop* stops, int num_stops, float* offset_min, float* offset_max)
{
	if (num_stops == 0)
		return;

	colr__sortStops(stops, num_stops);

	float omin = stops[0].offset;
	float omax = stops[num_stops-1].offset;
	float orange = omax - omin;
	float oscale = orange > 0.f ? 1.f / orange : 0.f;

	*offset_min = omin;
	*offset_max = omax;

	for (int i = 0; i < num_stops; i++) {
		stops[i].offset = (stops[i].offset - omin) * oscale;
		stops[i].color = colr__colorPremult(stops[i].color);
	}
}


#define COLR_GRADIENT_CACHE_SIZE 128	// Must be power of 2

static int colr__clampi(int x, int mn, int mx) { return x < mn ? mn : (x > mx ? mx : x); }
static int colr__absi(int x) { return x < 0 ? -x : x; }

static void colr__initGradient(colr_color* colors, const colr_color_stop* stops, int num_stops)
{
	if (num_stops == 0) {
		colr_color black = {0};
		for (int i = 0; i <= COLR_GRADIENT_CACHE_SIZE; i++)
			colors[i] = black;
	} else if (num_stops == 1) {
		for (int i = 0; i <= COLR_GRADIENT_CACHE_SIZE; i++)
			colors[i] = stops[0].color;
	} else {
		// Colors before the first stop.
		int idx = colr__clampi((int)(stops[0].offset * COLR_GRADIENT_CACHE_SIZE), 0, COLR_GRADIENT_CACHE_SIZE);
		colr_color color = stops[0].color;
		for (int i = 0; i < idx; i++)
			colors[i] = color;
		// Colors in-between
		for (int stop_idx = 1; stop_idx < num_stops; stop_idx++) {
			int prev_idx = idx;
			colr_color prev_color = color;
			idx = colr__clampi((int)(stops[stop_idx].offset * COLR_GRADIENT_CACHE_SIZE), 0, COLR_GRADIENT_CACHE_SIZE);
			color = stops[stop_idx].color;
			const int count = idx - prev_idx;
			if (count > 0) {
				float t = 0.f;
				const float dt = count > 0 ? 1.f / (float)(count-1) : 0.f;
				for (int i = prev_idx; i < idx; i++) {
					colors[i] = colr__colorLerpf(prev_color, color, t);
					t += dt;
				}
			}
		}
		// Colors after the first stop.
		for (int i = idx; i <= COLR_GRADIENT_CACHE_SIZE; i++)
			colors[i] = color;
	}
}

static inline int colr__applyExtend(int index, colr_extend extend)
{
	if (extend == COLR_EXTEND_PAD)
		return colr__clampi(index, 0, COLR_GRADIENT_CACHE_SIZE);
	if (extend == COLR_EXTEND_REPEAT)
		// Sawtooth wave: mod(index, period)
		return (index & (COLR_GRADIENT_CACHE_SIZE-1));
	if (extend == COLR_EXTEND_REFLECT)
		// Triangle wave: period/2 - abs(mod(index, period) - period/2)
		return COLR_GRADIENT_CACHE_SIZE - colr__absi((index & (COLR_GRADIENT_CACHE_SIZE*2-1)) - COLR_GRADIENT_CACHE_SIZE);
	return colr__clampi(index, 0, COLR_GRADIENT_CACHE_SIZE);
}

static void colr__drawLinearGradient(float x0, float y0, float x1, float y1, float x2, float y2, colr_extend extend, colr_color_stop* stops, int num_stops, void* context)
{
	colr__draw_context_t *ctx = context;
	if (!ctx->num_groups || !ctx->num_masks || !num_stops)
		return;
	if (num_stops == 1) {
		colr__drawSolidColor(stops[0].color, context);
		return;
	}

	float offset_min = 0.f, offset_max = 0.f;
	colr__prepareColorStops(stops, num_stops, &offset_min, &offset_max);

	// Normalize gradient and convert to 2 point gradient.
	float q2_x = x2 - x0;
	float q2_y = y2 - y0;
	float q1_x = x1 - x0;
	float q1_y = y1 - y0;
	float s = q2_x*q2_x + q2_y*q2_y;
	float dx = 0, dy = 0;
	if (s < 1e-6f) {
		dx = x1 - x0;
		dx = y1 - y0;
	} else {
		float k = (q2_x * q1_x + q2_y * q1_y) / s;
		dx = x1 - k * q2_x - x0;
		dy = y1 - k * q2_y - y0;
	}
	float p0_x = x0 + dx * offset_min;
	float p0_y = y0 + dy * offset_min;
	float p1_x = x0 + dx * offset_max;
	float p1_y = y0 + dy * offset_max;

	{
		colr_transform trans = colr_TransformTranslation(-ctx->ix0 + ctx->shift_x, -ctx->iy0 + ctx->shift_y);
		colr_transform scale = colr_TransformScale(ctx->scale_x, -ctx->scale_y, 0.f, 0.f);
		colr_transform t = colr_TransformMult(scale, trans);

		if (ctx->num_transforms > 0)
			t = colr_TransformMult(ctx->transforms[ctx->num_transforms-1], t);

		colr_transform inv = colr_TransformInverse(t);

		colr_color gradient[COLR_GRADIENT_CACHE_SIZE+1];
		colr__initGradient(gradient, stops, num_stops);

		stbtt__bitmap* group = &ctx->groups[ctx->num_groups - 1];
		colr__draw_mask* mask = &ctx->masks[ctx->num_masks - 1];
		const int group_stride = group->stride;
		const int mask_stride = mask->bmp.stride;
		const int fill_w = mask->maxx - mask->minx;

		const float dir_x = p1_x - p0_x;
		const float dir_y = p1_y - p0_y;
		const float dir_d = dir_x*dir_x + dir_y*dir_y;
		const float dir_s = dir_d > 0.f ? 1.f / dir_d : 1.f;

		for (int y = mask->miny; y < mask->maxy; y++) {
			// Calculate gradient space location at the beginning of the line.
			const float px = (float)(mask->minx) + 0.5f;
			const float py = (float)y + 0.5f;
			float fx = px * inv.xx + py * inv.xy + inv.dx;
			float fy = px * inv.yx + py * inv.yy + inv.dy;
			// Offset to gradient start position.
			fx -= p0_x;
			fy -= p0_y;

			const unsigned char* x_mask = mask->bmp.pixels + (y * mask_stride) + mask->minx;
			colr_color* x_layer = (colr_color*)(group->pixels + (y * group_stride)) + mask->minx;

			for (int x = 0; x < fill_w; x++) {
				if (*x_mask > 0) {
					// Calculate gradient position
					const float u = (dir_x * fx + dir_y * fy) * dir_s;
					// Sample color
					const int ui = colr__applyExtend((int)(u * (COLR_GRADIENT_CACHE_SIZE)), extend);
					const colr_color col = gradient[ui];
					// Blend
					*x_layer = colr__colorBlendWithMask(*x_layer, col, *x_mask);
				}
				x_mask++;
				x_layer++;
				// Update gradient space position.
				fx += inv.xx;
				fy += inv.yx;
			}
		}
	}
}

static void colr__drawRadialGradient(float x0, float y0, float r0, float x1, float y1, float r1, colr_extend extend, colr_color_stop* stops, int num_stops, void* context)
{
	colr__draw_context_t *ctx = context;
	if (!ctx->num_groups || !ctx->num_masks || !num_stops)
		return;
	if (num_stops == 1 || r1 < 0.25f) {
		colr__drawSolidColor(stops[0].color, context);
		return;
	}

	float offset_min = 0.f, offset_max = 0.f;
	colr__prepareColorStops(stops, num_stops, &offset_min, &offset_max);

	// Normalize gradient
	float dx = x1 - x0;
	float dy = y1 - y0;
	float dr = r1 - r0;
	float p0_x = x0 + dx * offset_min;
	float p0_y = y0 + dy * offset_min;
	float p0_r = r0 + dr * offset_min;
	float p1_x = x0 + dx * offset_max;
	float p1_y = y0 + dy * offset_max;
	float p1_r = r0 + dr * offset_max;

	{
		colr_transform trans = colr_TransformTranslation(-ctx->ix0 + ctx->shift_x, -ctx->iy0 + ctx->shift_y);
		colr_transform scale = colr_TransformScale(ctx->scale_x, -ctx->scale_y, 0.f, 0.f);
		colr_transform t = colr_TransformMult(scale, trans);

		if (ctx->num_transforms > 0)
			t = colr_TransformMult(ctx->transforms[ctx->num_transforms-1], t);
		colr_transform inv = colr_TransformInverse(t);

		colr_color gradient[COLR_GRADIENT_CACHE_SIZE+1];
		colr__initGradient(gradient, stops, num_stops);

		stbtt__bitmap* group = &ctx->groups[ctx->num_groups - 1];
		colr__draw_mask* mask = &ctx->masks[ctx->num_masks - 1];
		const int group_stride = group->stride;
		const int mask_stride = mask->bmp.stride;
		const int fill_w = mask->maxx - mask->minx;

		// Clamp r0 to be inside the r1.
		if (p0_r >= p1_r - 0.25f)
			p0_r = p1_r - 0.25f;
		const float r_scale = 1.f / (p1_r - p0_r);

		for (int y = mask->miny; y < mask->maxy; y++) {
			// Calculate gradient space location at the beginning of the line.
			const float px = (float)mask->minx + 0.5f;
			const float py = (float)y + 0.5f;
			float fx = px * inv.xx + py * inv.xy + inv.dx;
			float fy = px * inv.yx + py * inv.yy + inv.dy;
			// Offset to gradient start position.
			fx -= p0_x;
			fy -= p0_y;

			const unsigned char* x_mask = mask->bmp.pixels + (y * mask_stride) + mask->minx;
			colr_color* x_group = (colr_color*)(group->pixels + (y * group_stride)) + mask->minx;

			for (int x = 0; x < fill_w; x++) {
				if (*x_mask > 0) {
					// Calculate gradient position
					const float u = (STBTT_sqrt(fx*fx + fy*fy) - p0_r) * r_scale;
					// Sample color
					const int ui = colr__applyExtend((int)(u * (COLR_GRADIENT_CACHE_SIZE)), extend);
					const colr_color col = gradient[ui];
					// Blend
					*x_group = colr__colorBlendWithMask(*x_group, col, *x_mask);
				}
				x_mask++;
				x_group++;
				// Update gradient space position.
				fx += inv.xx;
				fy += inv.yx;
			}
		}
	}
}

static void colr__drawSweepGradient(float cx, float cy, float start_angle, float end_angle, colr_extend extend, colr_color_stop* stops, int num_stops, void* context)
{
	colr__draw_context_t *ctx = context;
	if (!ctx->num_groups || !ctx->num_masks || !num_stops)
		return;
	// Not supported, just paint plain color.
	colr__drawSolidColor(stops[0].color, context);
}

STBTT_DEF unsigned char *colr_GetGlyphBitmapSubpixel(const colr_fontinfo *info, float scale_x, float scale_y, float shift_x, float shift_y, int glyph, int *width, int *height, int *xoff, int *yoff)
{
	if (scale_x == 0) scale_x = scale_y;
	if (scale_y == 0) {
		if (scale_x == 0)
			return NULL;
		scale_y = scale_x;
	}

	int ix0,iy0,ix1,iy1;
	colr_GetGlyphBitmapBoxSubpixel(info, glyph, scale_x, scale_y, shift_x, shift_y, &ix0,&iy0,&ix1,&iy1);

	int w = (ix1 - ix0);
	int h = (iy1 - iy0);

	if (width ) *width  = w;
	if (height) *height = h;
	if (xoff  ) *xoff   = ix0;
	if (yoff  ) *yoff   = iy0;

	if (w == 0 && h == 0)
		return NULL;

	colr__draw_context_t draw_ctx = {
		.width = w,
		.height = h,
		.ix0 = ix0,
		.iy0 = iy0,
		.scale_x = scale_x,
		.scale_y = scale_y,
		.shift_x = shift_x,
		.shift_y = shift_y,
		.info = info,
	};

	draw_ctx.num_groups = 1;
	draw_ctx.groups[0].w = w;
	draw_ctx.groups[0].h = h;
	draw_ctx.groups[0].stride = w*4;
	draw_ctx.groups[0].pixels = (unsigned char *)STBTT_malloc(w * h * 4, info->stbttinfo->userdata);
	STBTT_memset(draw_ctx.groups[0].pixels, 0, w * h * 4);

	// Initial clip
	draw_ctx.num_masks = 1;
	draw_ctx.masks[0].minx = 0;
	draw_ctx.masks[0].miny = 0;
	draw_ctx.masks[0].maxx = w;
	draw_ctx.masks[0].maxy = h;
	draw_ctx.masks[0].bmp.w = w;
	draw_ctx.masks[0].bmp.h = h;
	draw_ctx.masks[0].bmp.stride = w;
	draw_ctx.masks[0].bmp.pixels = (unsigned char *)STBTT_malloc(w * h * 4, info->stbttinfo->userdata);
	STBTT_memset(draw_ctx.masks[0].bmp.pixels, 255, w * h);

	colr_paint_callbacks draw = {
		.clip = colr__drawClip,
		.group = colr__drawGroup,
		.transform = colr__drawTransform,
		.solid_color = colr__drawSolidColor,
		.linear_gradient = colr__drawLinearGradient,
		.radial_gradient = colr__drawRadialGradient,
		.sweep_gradient = colr__drawSweepGradient,
		.context = &draw_ctx,
	};

	if (!colr_PaintGlyph(info, glyph, &draw)) {
		for (int i = 0; i < COLR_MAX_MASK_STACK; i++)
			STBTT_free(draw_ctx.masks[i].bmp.pixels, info->stbttinfo->userdata);
		for (int i = 0; i < COLR_MAX_GROUP_STACK; i++)
			STBTT_free(draw_ctx.groups[i].pixels, info->stbttinfo->userdata);
		return NULL;
	}

	for (int i = 0; i < COLR_MAX_MASK_STACK; i++)
		STBTT_free(draw_ctx.masks[i].bmp.pixels, info->stbttinfo->userdata);
	for (int i = 1; i < COLR_MAX_GROUP_STACK; i++)
		STBTT_free(draw_ctx.groups[i].pixels, info->stbttinfo->userdata);

	return draw_ctx.groups[0].pixels;
}


#endif // COLR_TRUETYPE_IMPLEMENTATION
