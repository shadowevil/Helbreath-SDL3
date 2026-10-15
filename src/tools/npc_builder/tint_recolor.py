"""Python port of client/tint_recolor.cpp, as used for worn pieces (no mask: every pixel with alpha > 0 recolours).

Source map (src/client/tint_recolor.cpp):
  luminance / with_luminance   lines 26-60   W3C "color" blend: SetLum then ClipColor
  luma_exponent                lines 67-73   HB-0474: maps the frame's mean luma onto the tint's
  recolor_pixel                lines 75-83   strength 1 for a worn piece, base alpha kept
  recolor_frame                lines 98-155  per-frame mean luma over alpha > 0, then every pixel
  add path                     lines 122-148 HB-0569: out = clamp(base + round(offset * strength), 0, 255) where
                                             alpha > 0, alpha unchanged (strength 1 here: no mask)
Float32 throughout, as the C++ does; pow/log may differ from it by one ulp, so a channel can differ by 1.
"""

import math

import numpy as np

import npc_config as cfg

F32 = np.float32
LUMA = (F32(cfg.LUMA_RED), F32(cfg.LUMA_GREEN), F32(cfg.LUMA_BLUE))
MAX = F32(cfg.CHANNEL_MAX)
ROUND_HALF = F32(0.5)


def luminance(r, g, b):
	return LUMA[0] * r + LUMA[1] * g + LUMA[2] * b


def with_luminance(tint, target):
	"""tint: three scalars; target: per-pixel luminance array. Mirrors with_luminance, including the stale
	`high` (taken before the low clip), which the C++ also reuses for its second test."""
	shift = target - luminance(*tint)
	out = [c + shift for c in tint]
	lum = luminance(*out)
	low = np.minimum(np.minimum(out[0], out[1]), out[2])
	high = np.maximum(np.maximum(out[0], out[1]), out[2])
	below = low < 0
	span = np.where(below, lum - low, F32(1))
	out = [np.where(below, lum + (c - lum) * lum / span, c) for c in out]
	above = high > 1
	span = np.where(above, high - lum, F32(1))
	return [np.where(above, lum + (c - lum) * (F32(1) - lum) / span, c) for c in out]


def luma_exponent(frame_luma, tint):
	t = luminance(*[F32(c) / MAX for c in tint])
	low, high = cfg.LUMA_EPSILON, 1.0 - cfg.LUMA_EPSILON
	source = min(max(float(frame_luma), low), high)
	target = min(max(float(t), low), high)
	return min(max(math.log(target) / math.log(source), cfg.MIN_LUMA_EXPONENT), cfg.MAX_LUMA_EXPONENT)


def to_channel(value):
	return np.floor(np.clip(value, F32(0), F32(1)) * MAX + ROUND_HALF).astype(np.uint8)


def add_frame(pixels, offsets):
	"""blend_mode 0: offsets are signed (-255..255); only pixels with alpha > 0 move. Integer maths, exact."""
	out = pixels.copy()
	opaque = pixels[..., 3] > 0
	for channel in range(3):
		moved = np.clip(pixels[..., channel].astype(np.int32) + int(offsets[channel]), 0, cfg.CHANNEL_MAX)
		out[..., channel] = np.where(opaque, moved, pixels[..., channel]).astype(np.uint8)
	return out


def recolor_frame(pixels, tint, mode=cfg.BLEND_LUMINANCE):
	"""pixels: HxWx4 uint8 RGBA; tint: (r, g, b) - 0-255 colour, or signed offsets when mode is BLEND_ADD.
	Returns a new HxWx4 uint8 array, alpha untouched."""
	if mode == cfg.BLEND_ADD:
		return add_frame(pixels, tint)
	rgb = pixels[..., :3].astype(F32) / MAX
	opaque = pixels[..., 3] > 0
	count = int(opaque.sum())
	if count == 0:
		return pixels.copy()
	base_luma = luminance(rgb[..., 0], rgb[..., 1], rgb[..., 2])
	exponent = luma_exponent(base_luma[opaque].sum(dtype=np.float64) / count, tint)
	tone = np.power(base_luma, F32(exponent)).astype(F32)
	toned = with_luminance([F32(c) / MAX for c in tint], tone)
	out = pixels.copy()
	for channel in range(3):
		made = to_channel(rgb[..., channel] + (toned[channel] - rgb[..., channel]))
		out[..., channel] = np.where(opaque, made, pixels[..., channel])
	return out
