"""Bake the snow painter's caps for the game client (HB-0905, snow.md sect. 4 and 8 phase 5).

Reads painted_snow_caps.json and each capped object's art from tiles.hba, runs every part of the painter's cap look that
depends only on the art and the painted mask (snow_layer.js: smoothValues, rimCover, faceMap + softenFace, the dusting
relief, capHeight), and writes one binary entry, data/snow_caps.bin, for general.hba. The client then only thresholds
those fields against the snow depth and composites (src/client/snow_caps.*). Format: the README's "client export"
section and snow_caps.h.

It also bakes the art half of the drifts against objects (snow_layer.js baseOf and baseLip, snow.md sect. 4 "drifts
against objects") for every object display id that is not only a decal: per art column its lowest opaque px and a strip
of the wall's light round it, into data/snow_bases.bin (src/client/snow_bases.h). The footprint test stays in the
client, which owns the footprints.

usage:
	python src/tools/snow_painter/export_caps.py [--out build/snow_painter/export/snow_caps.bin]
		[--bases-out build/snow_painter/export/snow_bases.bin] [--check-face <id>]

Needs numpy and Pillow (as the painter does). Prints each cap's bake cost (ms, bytes) and the bases' total.
"""

import argparse
import base64
import json
import math
import os
import struct
import sys
import time

try:
	sys.stdout.reconfigure(encoding="ascii", errors="replace")
except Exception:  # noqa: BLE001 - keep going on a stream that cannot be reconfigured
	pass

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import numpy  # noqa: E402
from PIL import Image  # noqa: E402

import snow_data as sd  # noqa: E402 - the painter's paths, caps file and hbacli resolver

EXPORT_DIR = os.path.join(sd.CACHE_DIR, "export")
DEFAULT_OUT = os.path.join(EXPORT_DIR, "snow_caps.bin")
# the art cache is the footprint editor's frame extractor pointed at its own folder, so the painter's index is never
# rewritten with only the capped ids
sd.fd.CACHE_DIR = EXPORT_DIR
sd.fd.FRAMES_DIR = os.path.join(EXPORT_DIR, "frames")
sd.fd.FRAMES_INDEX = os.path.join(EXPORT_DIR, "frames.json")

# ---- the format (snow_caps.h reads it; bump FORMAT_VERSION on any change) ----
MAGIC = b"HBSC"
FORMAT_VERSION = 1
HEADER = struct.Struct("<4sHH")                 # magic, version, entry count
ENTRY = struct.Struct("<HHHhhHHBBI")            # display id, art w, art h, rect left, rect top, rect w, rect h,
                                                # bank shade x255, flags (0), capped px count
RELIEF_SCALE = 127 / 0.06                       # the dusting relief, +-CAP_RELIEF_MAX, as int8
SLOPE_SCALE = 127 / 0.25                        # the height field's slopes (px / px, +-0.25; 1028 peaks at 0.1) as int8
EAVE_SLOPE_SCALE = 127 / 1.0                    # the eave roll's vertical slope (+-1.0) as int8
UNIT_BYTE = 255
BANK_SHADE_DEFAULT = 0.2                        # snow_layer.js: a cap entry without its own bank shade

# ---- the bases format (snow_bases.h reads it; bump BASES_VERSION on any change) ----
DEFAULT_BASES_OUT = os.path.join(EXPORT_DIR, "snow_bases.bin")
BASES_MAGIC = b"HBSB"
BASES_VERSION = 1
BASES_HEADER = struct.Struct("<4sHHBB")         # magic, version, entry count, strip rows above and below a base px
BASES_ENTRY = struct.Struct("<HHHBBH")          # display id, art w, art h, bank shade x255, flags (0), base columns
BASES_COLUMN = struct.Struct("<Hh")             # art column, its lowest opaque row
DECAL_CATEGORY = 4                              # snow_layer.js: flat ground decals stand in nothing
BASE_ALPHA = 128                                # snow_layer.js: an opaque px
# the strip reaches the tallest mound the look allows (MOUND_MAX_PX x the edge_height top 2 x MOUND_OVER_CAP 1.3, 37 px)
# plus its contact line (EDGE_CONTACT_PX x 2) above a base px, and the mound's feathered foot (MOUND_FOOT_PX) below it
STRIP_UP = 41
STRIP_DOWN = 2
CAP_REF_PERCENTILE, CAP_REF_MIN = 0.9, 0.08     # snow_layer.js globalRef
TONE_LEVELS = 254                               # a strip byte: 0 = no art, else 1 + wall light (mean / ref, at most 1) x 254

# ---- snow_layer.js constants (keep in step; the names are its own) ----
CAP_PAD = 8
RECT_MARGIN = 16                                # px past the capped px a cap's rect reaches: the raised top (cap_thickness
                                                # x edge_height, at most 16 px) and the overhang plus contact (12 px)
CAP_VALUE_SMOOTH = 2
RIM_FROM, RIM_SPAN = 0.25, 0.6
CAP_RELIEF_RADIUS, CAP_RELIEF_GAIN, CAP_RELIEF_MAX = 3, 0.9, 0.06
FACE_MIN_CAP_PX = 1200
FACE_CELL = 2
FACE_LOG_FLOOR = 0.01
FACE_RANGE_LO, FACE_RANGE_HI = 0.05, 0.99
FACE_MEDIAN_RADIUS, FACE_MEDIAN_PASSES, FACE_MEDIAN_BINS = 5, 2, 128
FACE_SMOOTH_RADIUS, FACE_SMOOTH_PASSES = 8, 4
FACE_SIGMA_LOG = 0.15
FACE_LO, FACE_HI = 0.03, 0.85
FACE_SPAN_MIN = 0.02
FACE_SOFT_RADIUS, FACE_SOFT_PASSES = 2, 2
BILATERAL_LUT_SIZE, BILATERAL_LUT_SIGMAS = 256, 3
CAP_RELIEF_PX = 1.2
CAP_ROUND_PX = 24
CAP_DOWNSLOPE_LIFT = 0.35
CAP_WAVE_PX, CAP_WAVE_STRETCH, CAP_WAVE_AMP = 70, 1.8, 0.12
CAP_WAVE_SALT = 917
CAP_EAVE_ROLL_PX, CAP_EAVE_ROLL_SPAN_PX = 6, 12
CAP_HEIGHT_SMOOTH, CAP_HEIGHT_PASSES = 4, 2
LUM_R, LUM_G, LUM_B = 0.3, 0.59, 0.11
# grass_core.js hash
HASH_X, HASH_Y, HASH_SALT, HASH_MIX = 374761393, 668265263, 2147483647, 1274126177
WORD = 0xFFFFFFFF
WORD_SCALE = 4294967296.0

F32 = numpy.float32


def clamp01(v):
	return numpy.clip(v, 0.0, 1.0)


def ease(v):
	u = clamp01(v)
	return u * u * (3 - 2 * u)


def hash_grid(x, y, salt):
	"""grass_core.js hash over int64 arrays."""
	m = (x * HASH_X + y * HASH_Y + salt * HASH_SALT) & WORD
	m = ((m ^ (m >> 13)) * HASH_MIX) & WORD
	m ^= m >> 16
	return m.astype(numpy.float64) / WORD_SCALE


def value_noise(x, y, seed):
	ix, iy = numpy.floor(x), numpy.floor(y)
	fx, fy = x - ix, y - iy
	sx, sy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
	ix, iy = ix.astype(numpy.int64), iy.astype(numpy.int64)
	a, b = hash_grid(ix, iy, seed), hash_grid(ix + 1, iy, seed)
	c, d = hash_grid(ix, iy + 1, seed), hash_grid(ix + 1, iy + 1, seed)
	top, bottom = a + (b - a) * sx, c + (d - c) * sx
	return top + (bottom - top) * sy


def box_blur(src, r):
	"""boxBlurWH: separable box blur, edges clamp, Float32 out."""
	k = 1.0 / (2 * r + 1)
	out = src.astype(numpy.float64)
	for axis in (1, 0):
		pad = [(0, 0), (0, 0)]
		pad[axis] = (r, r)
		p = numpy.pad(out, pad, mode="edge")
		c = numpy.cumsum(p, axis=axis, dtype=numpy.float64)
		c = numpy.concatenate([numpy.zeros_like(numpy.take(c, [0], axis=axis)), c], axis=axis)
		n = out.shape[axis]
		hi = numpy.take(c, numpy.arange(2 * r + 1, 2 * r + 1 + n), axis=axis)
		lo = numpy.take(c, numpy.arange(0, n), axis=axis)
		out = ((hi - lo) * k).astype(F32).astype(numpy.float64)
	return out.astype(F32)


def window_sum(src, r, fill=0.0):
	"""Sum over the (2r+1)^2 window, out-of-range px counting as fill."""
	p = numpy.pad(src.astype(numpy.float64), r, mode="constant", constant_values=fill)
	c = p.cumsum(0).cumsum(1)
	c = numpy.pad(c, ((1, 0), (1, 0)))
	h, w = src.shape
	s = 2 * r + 1
	return c[s:s + h, s:s + w] - c[0:h, s:s + w] - c[s:s + h, 0:w] + c[0:h, 0:w]


def percentiles_of(src, mask, ps):
	v = numpy.sort(src[mask].astype(F32))
	n = v.size
	if not n:
		return [0.0 for _ in ps]
	return [float(v[min(n - 1, int(math.floor(p * n)))]) for p in ps]


def masked_median(src, mask, r, bins):
	"""maskedMedian (Huang's histogram): per masked px, the bin holding the half count of its window's masked px."""
	h, w = src.shape
	q = numpy.clip(numpy.floor(src.astype(numpy.float64) * bins), 0, bins - 1).astype(numpy.uint8)
	sentinel = numpy.uint8(255)
	padded = numpy.pad(numpy.where(mask, q, sentinel), r, mode="constant", constant_values=sentinel)
	windows = numpy.lib.stride_tricks.sliding_window_view(padded, (2 * r + 1, 2 * r + 1))
	ys, xs = numpy.nonzero(mask)
	out = src.astype(F32).copy()
	chunk = 65536
	for s in range(0, ys.size, chunk):
		wv = windows[ys[s:s + chunk], xs[s:s + chunk]].reshape(-1, (2 * r + 1) ** 2)
		count = (wv != sentinel).sum(axis=1)
		wv = numpy.sort(wv, axis=1)
		k = numpy.ceil(count / 2.0).astype(numpy.int64) - 1
		b = wv[numpy.arange(wv.shape[0]), k].astype(numpy.float64)
		out[ys[s:s + chunk], xs[s:s + chunk]] = ((b + 0.5) / bins).astype(F32)
	return out


def masked_bilateral(src, mask, r, sigma, passes):
	"""maskedBilateral: separable, each axis steered by the values it starts from; unmasked px neither count nor change."""
	span = BILATERAL_LUT_SIGMAS * sigma
	scale = BILATERAL_LUT_SIZE / span
	d = (numpy.arange(BILATERAL_LUT_SIZE) + 0.5) / scale
	lut = numpy.exp(-d * d / (2 * sigma * sigma)).astype(F32).astype(numpy.float64)
	cur = src.astype(F32)
	h, w = cur.shape
	for _ in range(passes):
		for axis in (1, 0):
			g = cur.astype(numpy.float64)
			s = numpy.zeros_like(g)
			ws = numpy.zeros_like(g)
			n = w if axis == 1 else h
			for t in range(-r, r + 1):
				shifted = numpy.zeros_like(g)
				valid = numpy.zeros(g.shape, bool)
				if axis == 1:
					if t >= 0:
						shifted[:, :n - t] = g[:, t:]
						valid[:, :n - t] = mask[:, t:]
					else:
						shifted[:, -t:] = g[:, :n + t]
						valid[:, -t:] = mask[:, :n + t]
				else:
					if t >= 0:
						shifted[:n - t, :] = g[t:, :]
						valid[:n - t, :] = mask[t:, :]
					else:
						shifted[-t:, :] = g[:n + t, :]
						valid[-t:, :] = mask[:n + t, :]
				qi = numpy.floor(numpy.abs(shifted - g) * scale)
				ok = valid & (qi < BILATERAL_LUT_SIZE)
				wt = numpy.where(ok, lut[numpy.clip(qi, 0, BILATERAL_LUT_SIZE - 1).astype(numpy.int64)], 0.0)
				s += wt * shifted
				ws += wt
			nxt = numpy.where(mask, s / numpy.where(ws > 0, ws, 1.0), g)
			cur = nxt.astype(F32)
	return cur


def face_map(lum, capped):
	"""faceMap + softenFace: 0 shade .. 1 lit per capped px (1 everywhere for a cap under FACE_MIN_CAP_PX)."""
	h, w = lum.shape
	n = int(capped.sum())
	if n < FACE_MIN_CAP_PX:
		return numpy.where(capped, F32(1.0), F32(-1.0))
	C = FACE_CELL
	cw, ch = -(-w // C), -(-h // C)
	pw, ph = cw * C, ch * C
	lp = numpy.zeros((ph, pw), numpy.float64)
	cp = numpy.zeros((ph, pw), numpy.float64)
	lp[:h, :w] = numpy.where(capped, lum.astype(numpy.float64), 0.0)
	cp[:h, :w] = capped
	ssum = lp.reshape(ch, C, cw, C).sum(axis=(1, 3)).astype(F32).astype(numpy.float64)
	cnt = cp.reshape(ch, C, cw, C).sum(axis=(1, 3))
	cell = cnt > 0
	G = numpy.zeros((ch, cw), F32)
	G[cell] = numpy.log(ssum[cell] / cnt[cell] + FACE_LOG_FLOOR).astype(F32)
	glo, ghi = percentiles_of(G, cell, [FACE_RANGE_LO, FACE_RANGE_HI])
	gspan = max(FACE_SPAN_MIN, ghi - glo)
	G[cell] = clamp01((G[cell].astype(numpy.float64) - glo) / gspan).astype(F32)
	J = G
	for _ in range(FACE_MEDIAN_PASSES):
		J = masked_median(J, cell, FACE_MEDIAN_RADIUS, FACE_MEDIAN_BINS)
	J = masked_bilateral(J, cell, FACE_SMOOTH_RADIUS, FACE_SIGMA_LOG / gspan, FACE_SMOOTH_PASSES)
	lo, hi_raw = percentiles_of(J, cell, [FACE_LO, FACE_HI])
	hi = max(lo + FACE_SPAN_MIN, hi_raw)
	lit = numpy.zeros((ch, cw), F32)
	lit[cell] = ease((J[cell].astype(numpy.float64) - lo) / (hi - lo)).astype(F32)
	# per art px: bilinear over the capped cells round it
	fy = numpy.minimum(ch - 1, numpy.maximum(0.0, (numpy.arange(h) + 0.5) / C - 0.5))
	fx = numpy.minimum(cw - 1, numpy.maximum(0.0, (numpy.arange(w) + 0.5) / C - 0.5))
	y0 = numpy.floor(fy).astype(numpy.int64)
	x0 = numpy.floor(fx).astype(numpy.int64)
	y1 = numpy.minimum(ch - 1, y0 + 1)
	x1 = numpy.minimum(cw - 1, x0 + 1)
	ty = (fy - y0)[:, None]
	tx = (fx - x0)[None, :]
	litd = lit.astype(numpy.float64)
	s = numpy.zeros((h, w))
	ws = numpy.zeros((h, w))
	for yy, xx, wt in ((y0, x0, (1 - tx) * (1 - ty)), (y0, x1, tx * (1 - ty)), (y1, x0, (1 - tx) * ty), (y1, x1, tx * ty)):
		ok = cell[yy[:, None], xx[None, :]] & (wt > 0)
		s += numpy.where(ok, litd[yy[:, None], xx[None, :]] * wt, 0.0)
		ws += numpy.where(ok, wt, 0.0)
	own = litd[(numpy.arange(h) // C)[:, None], (numpy.arange(w) // C)[None, :]]
	face = numpy.where(ws > 0, s / numpy.where(ws > 0, ws, 1.0), own).astype(F32)
	face = numpy.where(capped, face, F32(-1.0))
	# softenFace over the capped px's bounding box
	ys, xs = numpy.nonzero(capped)
	by0, by1, bx0, bx1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
	sub = face[by0:by1, bx0:bx1]
	on = sub >= 0
	bl = numpy.where(on, sub, F32(0.0)).astype(F32)
	ba = on.astype(F32)
	for _ in range(FACE_SOFT_PASSES):
		bl = box_blur(bl, FACE_SOFT_RADIUS)
		ba = box_blur(ba, FACE_SOFT_RADIUS)
	soft = (bl.astype(numpy.float64) / numpy.where(ba > 0, ba, 1).astype(numpy.float64)).astype(F32)
	face[by0:by1, bx0:bx1] = numpy.where(on, soft, sub)
	return face


def chamfer(capped):
	"""capHeightRaw's two-pass 1 / sqrt 2 chamfer: distance to the nearest uncapped px, capped at CAP_ROUND_PX. The
	art's border counts as capped (no neighbour past it). Row by row: the row above / below is final, the run along the
	row is a running min of (u - x) + x."""
	h, w = capped.shape
	M = F32(CAP_ROUND_PX)
	diag = math.sqrt(2.0)
	d = numpy.where(capped, M, F32(0.0)).astype(F32)
	idx = numpy.arange(w, dtype=numpy.float64)
	inf = numpy.full(1, numpy.inf)
	for y in range(h):
		row = d[y].astype(numpy.float64)
		if y > 0:
			up = d[y - 1].astype(numpy.float64)
			row = numpy.minimum(row, up + 1)
			row = numpy.minimum(row, numpy.concatenate([inf, up[:-1]]) + diag)
			row = numpy.minimum(row, numpy.concatenate([up[1:], inf]) + diag)
		row = numpy.where(capped[y], row, 0.0)
		run = numpy.minimum.accumulate(row - idx) + idx
		d[y] = numpy.where(capped[y], numpy.minimum(row, run), 0.0).astype(F32)
	for y in range(h - 1, -1, -1):
		row = d[y].astype(numpy.float64)
		if y < h - 1:
			dn = d[y + 1].astype(numpy.float64)
			row = numpy.minimum(row, dn + 1)
			row = numpy.minimum(row, numpy.concatenate([dn[1:], inf]) + diag)
			row = numpy.minimum(row, numpy.concatenate([inf, dn[:-1]]) + diag)
		row = numpy.where(capped[y], row, 0.0)
		run = numpy.minimum.accumulate((row + idx)[::-1])[::-1] - idx
		d[y] = numpy.where(capped[y], numpy.minimum(row, run), 0.0).astype(F32)
	return d


def cap_height(capped):
	"""capHeightRaw over the whole art, blurred: (height, eave) per px."""
	h, w = capped.shape
	d = chamfer(capped).astype(numpy.float64)
	H = numpy.zeros((h, w))
	EV = numpy.zeros((h, w))
	for x in range(w):
		col = capped[:, x]
		if not col.any():
			continue
		edges = numpy.diff(numpy.concatenate([[0], col.astype(numpy.int8), [0]]))
		tops = numpy.nonzero(edges == 1)[0]
		bots = numpy.nonzero(edges == -1)[0] - 1
		for top, bot in zip(tops, bots):
			Y = numpy.arange(top, bot + 1)
			span = max(1, bot - top)
			s = (Y - top) / span
			rnd = ease(d[Y, x] / CAP_ROUND_PX)
			wave = 1 + CAP_WAVE_AMP * (value_noise(numpy.full(Y.size, x / CAP_WAVE_PX), Y / (CAP_WAVE_PX / CAP_WAVE_STRETCH),
				CAP_WAVE_SALT) * 2 - 1)
			H[Y, x] = CAP_RELIEF_PX * rnd * (1 + CAP_DOWNSLOPE_LIFT * ease(s)) * wave
			EV[Y, x] = CAP_EAVE_ROLL_PX * ease((bot - Y) / CAP_EAVE_ROLL_SPAN_PX)
	H = H.astype(F32)
	EV = EV.astype(F32)
	for _ in range(CAP_HEIGHT_PASSES):
		H = box_blur(H, CAP_HEIGHT_SMOOTH)
		EV = box_blur(EV, CAP_HEIGHT_SMOOTH)
	return H.astype(numpy.float64), EV.astype(numpy.float64)


def gradients(R):
	"""capRender's central differences (0 on the art's border rows and columns)."""
	gx = numpy.zeros_like(R)
	gy = numpy.zeros_like(R)
	gx[:, 1:-1] = (R[:, 2:] - R[:, :-2]) * 0.5
	gy[1:-1, :] = (R[2:, :] - R[:-2, :]) * 0.5
	return gx, gy


def to_int8(v, scale):
	return numpy.clip(numpy.rint(v * scale), -127, 127).astype(numpy.int8)


def bake(art, values):
	"""Every depth-independent field of one cap, over the art (h x w)."""
	h, w = values.shape
	rgba = art.astype(numpy.float64)
	alpha = art[..., 3]
	lum = ((LUM_R * rgba[..., 0] + LUM_G * rgba[..., 1] + LUM_B * rgba[..., 2]) / 255).astype(F32)
	capped = (values > 0) & (alpha > 0)
	# smoothValues: the painted values / 255 averaged over the painted px within +-CAP_VALUE_SMOOTH
	vsum = window_sum(values, CAP_VALUE_SMOOTH)
	vcnt = window_sum((values > 0).astype(numpy.float64), CAP_VALUE_SMOOTH)
	t = numpy.where(capped, vsum / numpy.where(vcnt > 0, vcnt, 1) / 255, 0.0)
	# rimCover: the 3 x 3 share of capped px (transparent or past the art counts as capped)
	solid = ((alpha == 0) | (values > 0)).astype(numpy.float64)
	share = window_sum(solid, 1, fill=1.0)
	rim = numpy.where(share >= 9, 1.0, clamp01((share / 9 - RIM_FROM) / RIM_SPAN))
	face = face_map(lum, capped)
	mean = box_blur(lum, CAP_RELIEF_RADIUS)
	relief = numpy.clip((lum.astype(numpy.float64) - mean.astype(numpy.float64)) * CAP_RELIEF_GAIN, -CAP_RELIEF_MAX, CAP_RELIEF_MAX)
	height, eave = cap_height(capped)
	hx, hy = gradients(height)
	_, ey = gradients(eave)
	return {"capped": capped, "alpha": alpha, "t": t, "rim": rim, "face": face, "relief": relief, "hx": hx, "hy": hy,
		"ey": ey}


def cap_rect(capped, w, h):
	"""The rect (art px, may start CAP_PAD before the art) the cap's snow can reach."""
	ys, xs = numpy.nonzero(capped)
	left = max(-CAP_PAD, int(xs.min()) - RECT_MARGIN)
	top = max(-CAP_PAD, int(ys.min()) - RECT_MARGIN)
	right = min(w + CAP_PAD, int(xs.max()) + 1 + RECT_MARGIN)
	bottom = min(h + CAP_PAD, int(ys.max()) + 1 + RECT_MARGIN)
	return left, top, right - left, bottom - top


def crop(plane, rect, w, h, dtype):
	"""plane (h x w) cut to rect, zero past the art."""
	left, top, rw, rh = rect
	out = numpy.zeros((rh, rw), dtype)
	x0, y0 = max(0, left), max(0, top)
	x1, y1 = min(w, left + rw), min(h, top + rh)
	out[y0 - top:y1 - top, x0 - left:x1 - left] = plane[y0:y1, x0:x1]
	return out


def encode(display_id, fields, w, h, bank_shade):
	rect = cap_rect(fields["capped"], w, h)
	capped = crop(fields["capped"], rect, w, h, bool)
	alpha = crop(fields["alpha"], rect, w, h, numpy.uint8)
	t = numpy.where(capped, numpy.clip(numpy.rint(crop(fields["t"], rect, w, h, numpy.float64) * UNIT_BYTE), 1, UNIT_BYTE), 0)
	planes = [alpha.tobytes(), t.astype(numpy.uint8).tobytes()]
	pick = lambda name: crop(fields[name], rect, w, h, numpy.float64)[capped]
	planes.append(numpy.clip(numpy.rint(pick("rim") * UNIT_BYTE), 0, UNIT_BYTE).astype(numpy.uint8).tobytes())
	planes.append(numpy.clip(numpy.rint(pick("face") * UNIT_BYTE), 0, UNIT_BYTE).astype(numpy.uint8).tobytes())
	planes.append(to_int8(pick("relief"), RELIEF_SCALE).tobytes())
	planes.append(to_int8(pick("hx"), SLOPE_SCALE).tobytes())
	planes.append(to_int8(pick("hy"), SLOPE_SCALE).tobytes())
	planes.append(to_int8(pick("ey"), EAVE_SLOPE_SCALE).tobytes())
	shade = int(round(min(1.0, max(0.0, bank_shade)) * UNIT_BYTE))
	head = ENTRY.pack(display_id, w, h, rect[0], rect[1], rect[2], rect[3], shade, 0, int(capped.sum()))
	ranges = {k: (float(pick(k).min()), float(pick(k).max())) for k in ("hx", "hy", "ey")}
	return head + b"".join(planes), rect, ranges


def decode_rle(text, n):
	raw = base64.b64decode(text)
	out = bytearray()
	for i in range(0, len(raw), 2):
		out += bytes([raw[i + 1]]) * raw[i]
	if len(out) != n:
		raise ValueError("rle holds {} px for a {} px frame".format(len(out), n))
	return numpy.frombuffer(bytes(out), numpy.uint8)


def load_frames(ids):
	frames = sd.fd.load_art(ids, sd.resolve_hbacli(os.environ.get(sd.pd.HBACLI_ENV, "")))
	out = {}
	for d in ids:
		key = sd.fd.frame_key(*sd.fd.sheet_cell(d))
		if key in frames:
			path = os.path.join(sd.fd.FRAMES_DIR, key + ".png")
			out[d] = numpy.asarray(Image.open(path).convert("RGBA"))
	return out


def encode_base(display_id, art, bank_shade):
	"""One display id's base table entry (baseOf's art half, baseLip's wall light), or None when no column is opaque."""
	h, w = art.shape[:2]
	alpha = art[..., 3]
	rgba = art.astype(numpy.float64)
	lum = ((LUM_R * rgba[..., 0] + LUM_G * rgba[..., 1] + LUM_B * rgba[..., 2]) / 255).astype(F32)
	mean = box_blur(lum, CAP_RELIEF_RADIUS).astype(numpy.float64)
	shown = numpy.sort(lum[alpha > 0].astype(F32))
	ref = max(CAP_REF_MIN, float(shown[int(math.floor(shown.size * CAP_REF_PERCENTILE))])) if shown.size else 1.0
	opaque = alpha >= BASE_ALPHA
	columns = numpy.nonzero(opaque.any(axis=0))[0]
	if not columns.size:
		return None
	# per column the lowest opaque row: the last True scanning down
	bottoms = h - 1 - numpy.argmax(opaque[::-1, columns], axis=0)
	tone = numpy.where(alpha > 0, 1 + numpy.rint(numpy.minimum(1.0, mean / ref) * TONE_LEVELS), 0).astype(numpy.uint8)
	rows = STRIP_UP + 1 + STRIP_DOWN
	strips = numpy.zeros((columns.size, rows), numpy.uint8)
	for k, (x, yb) in enumerate(zip(columns, bottoms)):
		y0 = int(yb) - STRIP_UP
		lo, hi = max(0, y0), min(h, y0 + rows)
		strips[k, lo - y0:hi - y0] = tone[lo:hi, x]
	shade = int(round(min(1.0, max(0.0, bank_shade)) * UNIT_BYTE))
	head = BASES_ENTRY.pack(display_id, w, h, shade, 0, columns.size)
	body = b"".join(BASES_COLUMN.pack(int(x), int(yb)) for x, yb in zip(columns, bottoms))
	return head + body + strips.tobytes()


def base_ids():
	"""Every object display id that is not only a decal (the painter skips decal objects)."""
	world = sd.fd.load_world("auto")
	kinds = {}
	for row in world.catalog.values():
		kinds.setdefault(row["display_id"], set()).add(row["category"])
	return sorted(d for d, k in kinds.items() if d > 0 and k != {DECAL_CATEGORY})


def write_bases(path, ids, frames, shades):
	begin = time.perf_counter()
	blobs = []
	for d in ids:
		art = frames.get(d)
		if art is None:
			continue
		blob = encode_base(d, art, shades.get(d, BANK_SHADE_DEFAULT))
		if blob is not None:
			blobs.append(blob)
	payload = BASES_HEADER.pack(BASES_MAGIC, BASES_VERSION, len(blobs), STRIP_UP, STRIP_DOWN) + b"".join(blobs)
	os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
	with open(path, "wb") as handle:
		handle.write(payload)
	print("export_caps: wrote {} ({} bytes, {} base(s) of {} id(s)) in {:.0f} ms".format(path, len(payload), len(blobs),
		len(ids), (time.perf_counter() - begin) * 1000))


def main():
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument("--out", default=DEFAULT_OUT)
	parser.add_argument("--bases-out", default=DEFAULT_BASES_OUT)
	parser.add_argument("--check-face", type=int, default=0, help="also write that id's face plane (float32 raw) beside --out")
	args = parser.parse_args()
	with open(sd.CAPS_PATH, encoding="utf-8") as handle:
		every_cap = json.load(handle).get("caps", [])
	# a cap entry may carry only a bank shade (no painted mask): the drifts still read it
	shades = {int(c["display_id"]): float(c["bank_shade"]) for c in every_cap if c.get("bank_shade") is not None}
	caps = [c for c in every_cap if c.get("rle")]
	os.makedirs(EXPORT_DIR, exist_ok=True)
	start = time.perf_counter()
	bases = base_ids()
	frames = load_frames(sorted({int(c["display_id"]) for c in caps} | set(bases)))
	print("export_caps: art for {} object(s) in {:.0f} ms".format(len(frames), (time.perf_counter() - start) * 1000))
	blobs = []
	for cap in sorted(caps, key=lambda c: int(c["display_id"])):
		d, w, h = int(cap["display_id"]), int(cap["w"]), int(cap["h"])
		art = frames.get(d)
		if art is None or art.shape[:2] != (h, w):
			print("export_caps: {} skipped - its art is {} but the cap is {}x{}".format(d, None if art is None else art.shape[1::-1], w, h))
			continue
		values = decode_rle(cap["rle"], w * h).reshape(h, w)
		begin = time.perf_counter()
		if not ((values > 0) & (art[..., 3] > 0)).any():
			print("export_caps: {} skipped - no painted px lies on the art".format(d))
			continue
		fields = bake(art, values)
		blob, rect, ranges = encode(d, fields, w, h, float(cap.get("bank_shade", BANK_SHADE_DEFAULT)))
		spent = (time.perf_counter() - begin) * 1000
		blobs.append(blob)
		print("export_caps: {} ({}x{}, {} capped px, rect {}): {:.0f} ms, {} bytes; slopes {}".format(d, w, h,
			int(fields["capped"].sum()), rect, spent, len(blob),
			" ".join("{} {:+.3f}..{:+.3f}".format(k, *v) for k, v in ranges.items())))
		if args.check_face == d:
			fields["face"].astype(numpy.float32).tofile(os.path.splitext(args.out)[0] + "_face_{}.f32".format(d))
	payload = HEADER.pack(MAGIC, FORMAT_VERSION, len(blobs)) + b"".join(blobs)
	os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
	with open(args.out, "wb") as handle:
		handle.write(payload)
	print("export_caps: wrote {} ({} bytes, {} cap(s)) in {:.0f} ms".format(args.out, len(payload), len(blobs),
		(time.perf_counter() - start) * 1000))
	write_bases(args.bases_out, bases, frames, shades)


if __name__ == "__main__":
	main()
