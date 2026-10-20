"""Self-checks for the compositor (no game client needed).

  python selftest.py

1. The numpy tint port against a scalar, line-by-line port of tint_recolor.cpp on real item frames.
2. A body-only composite equals the body frame placed at its own pivot (the pivot convention).
3. The draw-depth tables: behind-body facings and cape ranks, against the values in player_renderer.h.
4. The doll compose.
5. Draft tints: save/load, id allocation, export, and the preview recolour with a draft id.
"""

import math
import os
import shutil
import sys
import tempfile

import numpy as np

import bake
import compositor as compositor_module
import npc_config as cfg
import serve
import tint_drafts
import tint_recolor

MAX_CHANNEL_DIFF = 1      # float32 pow/log may differ from the C++ by one step
SAMPLE_TINTS = ((140, 104, 61), (13, 87, 12), (200, 30, 30))
DRAFT_RGB = [200, 30, 30]
DRAFT_RGB_B = [30, 60, 220]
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


def scalar_add(pixels, offsets):
	"""tint_recolor.cpp add path, one pixel at a time: clamp(base + round(offset * 1.0), 0, 255) where alpha > 0."""
	out = pixels.astype(int).copy()
	for y in range(pixels.shape[0]):
		for x in range(pixels.shape[1]):
			if pixels[y, x, 3] > 0:
				for c in range(3):
					out[y, x, c] = min(255, max(0, int(pixels[y, x, c]) + int(round(offsets[c] * 1.0))))
	return out


def check_add(store):
	worst = 0
	for model, slot in SAMPLE_MODELS:
		sheet = store.sheet(cfg.ITEMS_HBA, "sprites/items/{}/{:02d}".format(model, slot))
		pixels = sheet.frame_image(len(sheet.frames) // 2)
		for offsets in ((33, 4, -74), (-255, 255, 0), (0, 0, 0), (-58, -61, 0)):
			got = tint_recolor.recolor_frame(pixels, offsets, cfg.BLEND_ADD).astype(int)
			worst = max(worst, int(np.abs(got - scalar_add(pixels, offsets)).max()))
			worst = max(worst, int(np.abs(got[..., 3] - pixels[..., 3].astype(int)).max()))      # alpha unchanged
			clear = pixels[..., 3] == 0
			worst = max(worst, int(np.abs(got[clear] - pixels[clear].astype(int)).max()) if clear.any() else 0)
	print("add port: worst channel difference vs scalar reference = {} (limit 0)".format(worst))
	return worst == 0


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


def check_tint_drafts(comp, catalog):
	"""Drafts round-trip through drafts.json, take the next free ids, export a proposal and recolour like a live id."""
	root = os.path.join(cfg.REPO, ".claude", "scratch", "npc_builder_selftest")
	os.makedirs(root, exist_ok=True)
	scratch = tempfile.mkdtemp(prefix="selftest_tints_", dir=root)
	try:
		live_max = max(catalog.palette.get(cfg.USAGE_ARMOR, {0: 0}))
		drafts = tint_drafts.tint_drafts(catalog, scratch)
		first = drafts.create(DRAFT_RGB, "red")
		second = drafts.create(DRAFT_RGB_B, blend_mode=cfg.BLEND_LUMINANCE)
		ok = first["id"] == live_max + 1 and second["id"] == live_max + 2
		drafts.delete(first["id"])
		ok &= drafts.create(DRAFT_RGB_B)["id"] == live_max + 3
		again = tint_drafts.tint_drafts(catalog, scratch)       # load from disk
		ok &= [d["id"] for d in again.drafts] == [second["id"], live_max + 3] and again.drafts[0]["rgb"] == DRAFT_RGB_B
		ok &= catalog.color_of(cfg.USAGE_ARMOR, second["id"]) == tuple(DRAFT_RGB_B)
		ok &= catalog.spec_of(cfg.USAGE_ARMOR, second["id"])[0] == cfg.BLEND_LUMINANCE and catalog.spec_of(cfg.USAGE_ARMOR, first["id"] + 0)[0] in (cfg.BLEND_ADD, cfg.BLEND_LUMINANCE)
		for bad in ([1, 2], [1, 2, 256], [1, 2, "x"], [-256, 0, 0]):
			try:
				drafts.create(bad)
				ok = False
			except ValueError:
				pass
		drafts.create([-255, 0, 255], "signed")      # add mode takes signed offsets
		try:
			drafts.create([-1, 0, 0], blend_mode=cfg.BLEND_LUMINANCE)      # a recolour colour cannot be negative
			ok = False
		except ValueError:
			pass
		drafts.delete(live_max + 4)
		ok &= again.status_of(again.drafts[0]) == tint_drafts.STATUS_DRAFT
		exported = again.export()
		ok &= len(exported["document"]["rows"]) == 2 and all("blend_mode" in r for r in exported["document"]["rows"]) and os.path.isfile(os.path.join(scratch, tint_drafts.PROPOSAL_JSON))
		ok &= os.path.isfile(os.path.join(scratch, tint_drafts.PROPOSAL_TEXT))
		# the preview path: a worn piece with a draft color_id equals recolor_frame with that rgb
		draft = again.create(DRAFT_RGB)
		piece = {"display_id": 149, "color_id": draft["id"], "color_usage": cfg.USAGE_ARMOR, "equip_position": cfg.EP_BODY}
		recipe = {"sex": "male"}
		model = catalog.model_of(149)
		sheet = comp.sheet(cfg.ITEMS_HBA, cfg.ITEM_GROUP.format(model), 0)
		got = comp.piece_layer(recipe, piece, 0, 0).pixels
		ok &= bool((got == tint_recolor.recolor_frame(sheet.frame_image(0), DRAFT_RGB, cfg.BLEND_ADD)).all())
		ok &= not (got == sheet.frame_image(0)).all()
		knights = {"display_id": 153, "color_id": 6, "equip_position": cfg.EP_PANTS}      # default = definition colour, usage 6
		ok &= comp.piece_spec(knights) == catalog.spec_of(cfg.USAGE_ITEM, 6) == (cfg.BLEND_ADD, tuple(catalog.palette[cfg.USAGE_ITEM][6]))
		ok &= comp.piece_spec(dict(knights, color_usage=cfg.USAGE_ARMOR)) == catalog.spec_of(cfg.USAGE_ARMOR, 6)
		print("knights default colour: {}".format(comp.piece_spec(knights)))
		ok &= again.create(DRAFT_RGB, "a\r\nb\tc")["label"] == "abc" and exported["document"]["verified"] == (catalog.source == "hb_world")
		for bad_id in (True, "1", 1.0):
			try:
				again.delete(bad_id)
				ok = False
			except ValueError:
				pass
		real_source, catalog.source = catalog.source, "migrations"
		unverified = again.export()
		catalog.source = real_source
		ok &= unverified["document"]["verified"] is False and "UNVERIFIED" in unverified["summary"]
		with open(again.path, "w", encoding="utf-8") as handle:
			handle.write("{not json")
		broken = tint_drafts.tint_drafts(catalog, scratch)
		ok &= broken.drafts == [] and os.path.isfile(again.path + tint_drafts.CORRUPT_SUFFIX)
		# transient form preview: tints only the listed items, allocates nothing, leaves no trace
		stub = type("stub", (), {"catalog": catalog})()
		pair = {"items": [{"color_id": 0}, {"color_id": 0}]}
		ids_before = [d["id"] for d in again.drafts]
		ok &= serve.app_state.apply_preview(stub, pair, {"preview": {"rgb": DRAFT_RGB, "indices": [1, 9]}})
		ok &= pair["items"][0]["color_id"] == 0 and pair["items"][1]["color_id"] == serve.PREVIEW_COLOR_ID
		ok &= catalog.color_of(cfg.USAGE_ARMOR, serve.PREVIEW_COLOR_ID) == tuple(DRAFT_RGB)
		serve.app_state.end_preview(stub)
		ok &= serve.PREVIEW_COLOR_ID not in catalog.drafts.get(cfg.USAGE_ARMOR, {})
		ok &= [d["id"] for d in again.drafts] == ids_before and again.next_id(cfg.USAGE_ARMOR) == max(ids_before) + 1
		ok &= not serve.app_state.apply_preview(stub, pair, {})
		for bad_preview in ("x", {"rgb": DRAFT_RGB, "indices": "1"}, {"rgb": DRAFT_RGB, "indices": [True]}, {"rgb": [1], "indices": [0]}):
			try:
				serve.app_state.apply_preview(stub, pair, {"preview": bad_preview})
				ok = False
			except ValueError:
				pass
		ok &= serve.PREVIEW_COLOR_ID < tint_drafts.MIN_DRAFT_ID and serve.PREVIEW_COLOR_ID not in catalog.drafts.get(cfg.USAGE_ITEM, {})
		# an exception inside render must not leave the preview behind (render's finally calls end_preview)
		try:
			serve.app_state.apply_preview(stub, pair, {"preview": {"rgb": DRAFT_RGB, "indices": [0]}})
			raise RuntimeError("render failed")
		except RuntimeError:
			pass
		finally:
			serve.app_state.end_preview(stub)
		ok &= serve.PREVIEW_COLOR_ID not in catalog.drafts.get(cfg.USAGE_ARMOR, {})
		same = catalog.drafts
		again.save()
		ok &= catalog.drafts is same       # publish mutates in place
	finally:
		catalog.drafts = {}
		shutil.rmtree(scratch, ignore_errors=True)
	print("tint drafts: {}".format("ok" if ok else "FAILED"))
	return ok


def main():
	store, catalog, comp = bake.build_context()
	results = [check_tint(store), check_add(store), check_pivot(comp, store), check_depth(), check_doll(comp, store), check_tint_drafts(comp, catalog)]
	sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
	main()
