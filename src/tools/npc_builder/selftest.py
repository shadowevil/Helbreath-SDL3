"""Self-checks for the compositor (no game client needed).

  python selftest.py

1. The numpy tint port against a scalar, line-by-line port of tint_recolor.cpp on real item frames.
2. A body-only composite equals the body frame placed at its own pivot (the pivot convention).
3. The draw-depth tables: behind-body facings and cape ranks, against the values in player_renderer.h.
"""

import math
import sys

import numpy as np

import bake
import compositor as compositor_module
import npc_config as cfg
import tint_recolor

MAX_CHANNEL_DIFF = 1      # float32 pow/log may differ from the C++ by one step
SAMPLE_TINTS = ((140, 104, 61), (13, 87, 12), (200, 30, 30))
SAMPLE_MODELS = (("platemail", 0), ("longsword", 0), ("cape", 0))


def scalar_recolor(pixels, tint):
	"""tint_recolor.cpp recolor_frame, one pixel at a time, in float64 (the reference)."""
	def lum(c):
		return cfg.LUMA_RED * c[0] + cfg.LUMA_GREEN * c[1] + cfg.LUMA_BLUE * c[2]

	def with_lum(c, target):
		shift = target - lum(c)
		out = [v + shift for v in c]
		l = lum(out)
		low, high = min(out), max(out)
		if low < 0:
			out = [l + (v - l) * l / (l - low) for v in out]
		if high > 1:
			out = [l + (v - l) * (1 - l) / (high - l) for v in out]
		return out

	height, width = pixels.shape[:2]
	tint_f = [c / 255.0 for c in tint]
	total = weight = 0.0
	for y in range(height):
		for x in range(width):
			if pixels[y, x, 3] > 0:
				total += lum([pixels[y, x, i] / 255.0 for i in range(3)])
				weight += 1
	exponent = 1.0
	if weight:
		low, high = cfg.LUMA_EPSILON, 1 - cfg.LUMA_EPSILON
		source = min(max(total / weight, low), high)
		target = min(max(lum(tint_f), low), high)
		exponent = min(max(math.log(target) / math.log(source), cfg.MIN_LUMA_EXPONENT), cfg.MAX_LUMA_EXPONENT)
	out = pixels.copy()
	for y in range(height):
		for x in range(width):
			if pixels[y, x, 3] > 0:
				b = [pixels[y, x, i] / 255.0 for i in range(3)]
				toned = with_lum(tint_f, lum(b) ** exponent)
				for i in range(3):
					out[y, x, i] = int(min(max(toned[i], 0.0), 1.0) * 255.0 + 0.5)
	return out


def check_tint(store):
	worst = 0
	for model, slot in SAMPLE_MODELS:
		sheet = store.sheet(cfg.ITEMS_HBA, "sprites/items/{}/{:02d}".format(model, slot))
		for frame in (0, len(sheet.frames) // 2):
			pixels = sheet.frame_image(frame)
			for tint in SAMPLE_TINTS:
				diff = np.abs(tint_recolor.recolor_frame(pixels, tint).astype(int) -
					scalar_recolor(pixels, tint).astype(int)).max()
				worst = max(worst, int(diff))
	print("tint port: worst channel difference vs scalar reference = {} (limit {})".format(worst, MAX_CHANNEL_DIFF))
	return worst <= MAX_CHANNEL_DIFF


def check_pivot(comp, store):
	recipe = {"name": "t", "sex": "male", "skin": [255, 255, 255], "hair_style": 0, "hair_color": [255, 255, 255],
		"underwear_color": [255, 255, 255], "underwear": False, "items": [],
		"actions": dict(cfg.DEFAULT_ACTION_MAP)}
	body = store.sheet(cfg.ENTITIES_HBA, "sprites/body_male/00")
	hair = comp.sheet(cfg.ENTITIES_HBA, "sprites/hair_male", 0)
	frame = 5
	f = body.frames[frame]
	image, pivot_x, pivot_y = comp.compose_frame(recipe, 0, 0, 5 - 0)
	# hair is composited too, so compare only where the hair frame has no pixel
	ok = True
	own = body.frame_image(frame)
	rows, cols = np.where(own[..., 3] > 0)
	hair_f = hair.frames[frame]
	hair_img = hair.frame_image(frame)
	for r, c in zip(rows[::7], cols[::7]):
		wx, wy = f["pivot_x"] + c, f["pivot_y"] + r
		hx, hy = wx - hair_f["pivot_x"], wy - hair_f["pivot_y"]
		if 0 <= hy < hair_img.shape[0] and 0 <= hx < hair_img.shape[1] and hair_img[hy, hx, 3] > 0:
			continue
		got = image[wy - pivot_y, wx - pivot_x]
		if tuple(got[:3]) != tuple(own[r, c, :3]):
			ok = False
	print("pivot check: body-only pixels land at their own pivot: {}".format("ok" if ok else "FAILED"))
	return ok


def check_depth():
	behind = {facing: [p for p in (cfg.EP_BACK, cfg.EP_RIGHT_HAND, cfg.EP_BOW)
		if compositor_module.behind_body(p, facing)] for facing in range(cfg.DIRECTION_COUNT)}
	expected = {0: [cfg.EP_RIGHT_HAND, cfg.EP_BOW], 1: [cfg.EP_BOW], 2: [cfg.EP_BOW], 3: [cfg.EP_BACK],
		4: [cfg.EP_BACK], 5: [cfg.EP_BACK], 6: [cfg.EP_RIGHT_HAND], 7: [cfg.EP_RIGHT_HAND]}
	ranks = [compositor_module.facing_rank(cfg.EP_BACK, f) for f in (0, 6)]
	ok = behind == expected and ranks == [cfg.CAPE_FRONTMOST_RANK, cfg.CAPE_OVER_HEAD_RANK]
	print("depth tables: {}".format("ok" if ok else "FAILED {} {}".format(behind, ranks)))
	return ok


def check_doll(comp, store):
	"""A bare doll equals the equip_doll body at its pivot; plate armour adds pixels at the chest overlay anchor."""
	recipe = {"name": "t", "sex": "male", "skin": [255, 255, 255], "hair_style": 0, "hair_color": [255, 255, 255],
		"underwear_color": [255, 255, 255], "underwear": False, "items": [], "actions": dict(cfg.DEFAULT_ACTION_MAP)}
	body = store.sheet(cfg.ENTITIES_HBA, "sprites/equip_doll_male/00")
	hair = store.sheet(cfg.ENTITIES_HBA, "sprites/equip_doll_male/02")
	bare, x, y, _ = comp.compose_doll(recipe)
	f = body.frames[0]
	own = body.frame_image(0)
	opaque = own[..., 3] == 255
	hair_f = hair.frames[0]
	ok = True
	for r, c in zip(*np.where(opaque)):
		wx, wy = f["pivot_x"] + c, f["pivot_y"] + r
		hx, hy = wx - hair_f["pivot_x"], wy - hair_f["pivot_y"]
		hair_img = hair.frame_image(0)
		if 0 <= hy < hair_img.shape[0] and 0 <= hx < hair_img.shape[1] and hair_img[hy, hx, 3] > 0:
			continue
		ok &= tuple(bare[wy - y, wx - x, :3]) == tuple(own[r, c, :3])
	recipe["items"] = [{"display_id": 149, "color_id": 0, "equip_position": cfg.EP_BODY}]
	plated, _, _, _ = comp.compose_doll(recipe)
	ok &= int((plated[..., 3] > 0).sum()) > int((bare[..., 3] > 0).sum())
	ok &= [cfg.DOLL_LAYER_ORDER[p] for p in (cfg.EP_PANTS, cfg.EP_BODY, cfg.EP_HEAD, cfg.EP_BACK, cfg.EP_LEFT_HAND)] == [3, 5, 6, 2, 8]
	print("doll check: {}".format("ok" if ok else "FAILED"))
	return ok


def main():
	store, catalog, comp = bake.build_context()
	results = [check_tint(store), check_pivot(comp, store), check_depth(), check_doll(comp, store)]
	sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
	main()
