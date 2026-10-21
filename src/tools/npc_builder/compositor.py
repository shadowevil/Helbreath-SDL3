"""The one compositor: player body layers plus worn item art, composed frame by frame at each layer's own pivot.

Mirrors client/player_renderer.cpp:
  pass 1  pieces that hide behind the body at this facing (cape/weapon/bow)  - draw_equipment_under_body
  pass 2  body (skin) -> underwear -> hair, each a per-channel multiply by its tint - draw_character_layers
  pass 3  the remaining pieces sorted by layer rank (cape rank depends on facing)  - draw_equipment
Frame index = direction * frames_per_direction + step (shared/game/animation.h frame_index); a frame draws at
dest = anchor + pivot, so a layer's top-left lands at (pivot_x, pivot_y) from the anchor.
"""

import numpy as np

import npc_config as cfg
import tint_recolor

F32 = np.float32


class layer:
	def __init__(self, pixels, pivot_x, pivot_y):
		self.pixels = pixels
		self.x = pivot_x
		self.y = pivot_y


def facing_rank(position, facing):
	"""player_renderer.cpp over_body_order piece_rank: a cape's rank follows the facing."""
	if position == cfg.EP_BACK:
		frontmost = cfg.CAPE_DEPTH_BY_FACING[facing] == cfg.CAPE_FRONTMOST
		return cfg.CAPE_FRONTMOST_RANK if frontmost else cfg.CAPE_OVER_HEAD_RANK
	return cfg.LAYER_RANK.get(position, cfg.DEFAULT_LAYER_RANK)


def behind_body(position, facing):
	"""player_renderer.cpp piece_behind_body."""
	if position == cfg.EP_BACK:
		return cfg.CAPE_DEPTH_BY_FACING[facing] == cfg.CAPE_BEHIND
	if position in (cfg.EP_RIGHT_HAND, cfg.EP_TWO_HAND):
		return cfg.WEAPON_BEHIND_BY_FACING[facing]
	if position == cfg.EP_BOW:
		return cfg.BOW_BEHIND_BY_FACING[facing]
	return False


def modulate(pixels, tint):
	"""draw_tinted: colour * tint / 255 per channel, alpha kept (the GPU modulate, rounded to nearest)."""
	if tuple(tint) == (cfg.CHANNEL_MAX,) * 3:
		return pixels
	out = pixels.copy()
	scale = np.array(tint, dtype=F32) / F32(cfg.CHANNEL_MAX)
	out[..., :3] = np.floor(pixels[..., :3].astype(F32) * scale + F32(0.5)).astype(np.uint8)
	return out


class compositor:
	def __init__(self, store, catalog):
		self.store = store
		self.catalog = catalog
		self.tinted = {}
		self.notes = set()

	def sheet(self, archive, group, index):
		return self.store.sheet(archive, "{}/{}".format(group, cfg.SHEET_NAME.format(index)))

	def tint_rgb(self, usage, value):
		return tuple(value) if isinstance(value, list) else self.catalog.color_of(usage, value)

	def frames_per_direction(self, recipe, player_action):
		body = self.sheet(cfg.ENTITIES_HBA, cfg.BODY_GROUP.format(recipe["sex"]), player_action)
		return len(body.frames) // cfg.DIRECTION_COUNT

	def layer_from(self, sheet, frame, tint):
		if sheet is None or frame >= len(sheet.frames):
			return None
		f = sheet.frames[frame]
		return layer(modulate(sheet.frame_image(frame), tint), f["pivot_x"], f["pivot_y"])

	def piece_spec(self, piece):
		"""(blend_mode, rgb) of a worn piece's colour. The game resolves a worn item's colour as usage 6 (the item
		definition's color_id), so that is the default; a colour authored from the armour or weapon palette keeps its
		usage in piece["color_usage"]."""
		return self.catalog.spec_of(piece.get("color_usage", cfg.USAGE_ITEM), piece["color_id"])

	def piece_layer(self, recipe, piece, player_action, frame):
		"""One worn piece's frame, recoloured when its color_id is non-zero (item_art::tint_for)."""
		model = self.catalog.model_of(piece["display_id"])
		slot = player_action + (cfg.PLAYER_ACTION_COUNT if recipe["sex"] == "female" else 0)
		sheet = self.sheet(cfg.ITEMS_HBA, cfg.ITEM_GROUP.format(model), slot)
		if sheet is None or len(sheet.frames) < cfg.MIN_ITEM_SHEET_FRAMES:
			self.notes.add("{}: no {} art for {} (skipped)".format(model, cfg.PLAYER_ACTIONS[player_action],
				recipe["sex"]))
			return None
		if frame >= len(sheet.frames):
			self.notes.add("{}: sheet {} has {} frames, frame {} skipped".format(model, slot, len(sheet.frames),
				frame))
			return None
		f = sheet.frames[frame]
		pixels = sheet.frame_image(frame)
		if piece["color_id"] != 0:
			mode, tint = self.piece_spec(piece)
			key = (model, slot, frame, mode, tint)
			if key not in self.tinted:
				self.tinted[key] = tint_recolor.recolor_frame(pixels, tint, mode)
			pixels = self.tinted[key]
		return layer(pixels, f["pivot_x"], f["pivot_y"])

	def layers_for(self, recipe, player_action, facing, step):
		"""Layers back to front for one frame, in the client's three passes."""
		sex = recipe["sex"]
		frame = facing * self.frames_per_direction(recipe, player_action) + step
		worn = recipe["items"]
		ordered = []
		for piece in worn:
			if behind_body(piece["equip_position"], facing):
				ordered.append(self.piece_layer(recipe, piece, player_action, frame))
		body = self.sheet(cfg.ENTITIES_HBA, cfg.BODY_GROUP.format(sex), player_action)
		ordered.append(self.layer_from(body, frame, self.tint_rgb(cfg.USAGE_SKIN, recipe["skin"])))
		if recipe["underwear"]:
			under = self.sheet(cfg.ENTITIES_HBA, cfg.UNDERWEAR_GROUP.format(sex), player_action)
			ordered.append(self.layer_from(under, frame,
				self.tint_rgb(cfg.USAGE_UNDERWEAR, recipe["underwear_color"])))
		hair_slot = (recipe["hair_style"] % cfg.HAIR_STYLE_COUNT) * cfg.PLAYER_ACTION_COUNT + player_action
		hair = self.sheet(cfg.ENTITIES_HBA, cfg.HAIR_GROUP.format(sex), hair_slot)
		ordered.append(self.layer_from(hair, frame, self.tint_rgb(cfg.USAGE_HAIR, recipe["hair_color"])))
		over = [p for p in worn if not behind_body(p["equip_position"], facing)]
		over.sort(key=lambda p: facing_rank(p["equip_position"], facing))   # stable, like the worn order
		for piece in over:
			ordered.append(self.piece_layer(recipe, piece, player_action, frame))
		return [item for item in ordered if item is not None]

	def compose_frame(self, recipe, player_action, facing, step):
		"""(RGBA uint8 image tight to its opaque pixels, pivot_x, pivot_y); a blank frame is 1x1 at pivot 0,0."""
		return self.flatten(self.layers_for(recipe, player_action, facing, step))

	def flatten(self, layers):
		"""Alpha-over the layers (back to front) at their pivots; returns the tight crop and its pivot."""
		left = min(item.x for item in layers)
		top = min(item.y for item in layers)
		right = max(item.x + item.pixels.shape[1] for item in layers)
		bottom = max(item.y + item.pixels.shape[0] for item in layers)
		canvas = np.zeros((bottom - top, right - left, 4), dtype=F32)     # premultiplied, 0-1
		for item in layers:
			src = item.pixels.astype(F32) / F32(cfg.CHANNEL_MAX)
			alpha = src[..., 3:4]
			premultiplied = np.concatenate([src[..., :3] * alpha, alpha], axis=2)
			y0, x0 = item.y - top, item.x - left
			region = canvas[y0:y0 + src.shape[0], x0:x0 + src.shape[1]]
			region[...] = premultiplied + region * (F32(1) - alpha)
		alpha = canvas[..., 3]
		rows = np.where(alpha.max(axis=1) > 0)[0]
		cols = np.where(alpha.max(axis=0) > 0)[0]
		if rows.size == 0:
			return np.zeros((1, 1, 4), dtype=np.uint8), 0, 0
		canvas = canvas[rows[0]:rows[-1] + 1, cols[0]:cols[-1] + 1]
		a = canvas[..., 3:4]
		rgb = np.where(a > 0, canvas[..., :3] / np.where(a > 0, a, F32(1)), F32(0))
		out = np.concatenate([rgb, a], axis=2)
		image = np.floor(np.clip(out, 0, 1) * F32(cfg.CHANNEL_MAX) + F32(0.5)).astype(np.uint8)
		return image, left + int(cols[0]), top + int(rows[0])

	def doll_equip_layer(self, recipe, piece):
		"""One worn piece's equip-atlas overlay (frame_for(display_id, sex, true); item_art::resolve tint).

		The equip_mask sheet is a 1x1 placeholder in the shipped archive, so every opaque pixel recolours.
		"""
		display = self.catalog.displays.get(piece["display_id"]) or {}
		primary, fallback = ("female", "male") if recipe["sex"] == "female" else ("male", "female")
		view = display.get(primary) or display.get(fallback)     # item_display::view_for
		frame = (view or {}).get("equip_frame")
		reference, anchors = self.store.doll_layout()
		offset = anchors.get(piece["equip_position"])
		sheet = self.store.sheet(cfg.ITEMS_HBA, cfg.ITEM_ATLAS_GROUP + cfg.EQUIP_ATLAS)
		if not isinstance(frame, int) or frame < 0 or offset is None or sheet is None or frame >= len(sheet.frames):
			self.notes.add("{}: no doll art (skipped)".format(self.catalog.model_of(piece["display_id"])))
			return None
		dx, dy = (offset[2] - reference[0], offset[3] - reference[1]) if recipe["sex"] == "female" else (
			offset[0] - reference[0], offset[1] - reference[1])
		f = sheet.frames[frame]
		pixels = sheet.frame_image(frame)
		if piece["color_id"] != 0:
			mode, tint = self.piece_spec(piece)
			key = ("doll", frame, mode, tint, piece["display_id"])
			if key not in self.tinted:
				self.tinted[key] = tint_recolor.recolor_frame(pixels, tint, mode)
			pixels = self.tinted[key]
		return layer(pixels, dx + f["pivot_x"], dy + f["pivot_y"])

	def compose_doll(self, recipe):
		"""The front-facing paper doll of the Character window (character_sheet_dialog.cpp draw_doll, ~489-520).

		Body, underwear and hair (frame hair_style % count) of sprites/equip_doll_<sex>/00..02, each multiplied by its
		tint, then the equip overlays sorted by equip_layer_order (stable, worn order on ties). A full_body suit
		replaces the slots covered_by_full_body names (the dialog refuses to wear both), except body.
		Returns (RGBA image, pivot_x, pivot_y, info).
		"""
		sex = recipe["sex"]
		group = cfg.DOLL_GROUP.format(sex)
		parts = [self.sheet(cfg.ENTITIES_HBA, group, index) for index in range(3)]
		if any(part is None for part in parts):
			raise RuntimeError("doll sheets missing under " + group)
		hair = recipe["hair_style"] % cfg.HAIR_STYLE_COUNT
		tints = (self.tint_rgb(cfg.USAGE_SKIN, recipe["skin"]),
			self.tint_rgb(cfg.USAGE_UNDERWEAR, recipe["underwear_color"]),
			self.tint_rgb(cfg.USAGE_HAIR, recipe["hair_color"]))
		layers = [self.layer_from(parts[0], 0, tints[0])]
		if recipe["underwear"]:
			layers.append(self.layer_from(parts[1], 0, tints[1]))
		layers.append(self.layer_from(parts[2], hair, tints[2]))
		worn = recipe["items"]
		suit = any(p["equip_position"] == cfg.EP_FULL_BODY for p in worn)
		pieces = [p for p in worn if not (suit and p["equip_position"] != cfg.EP_BODY and
			p["equip_position"] in cfg.FULL_BODY_COVERED)]
		pieces.sort(key=lambda p: cfg.DOLL_LAYER_ORDER.get(p["equip_position"], cfg.DOLL_UNDRAWN_ORDER))
		layers += [self.doll_equip_layer(recipe, p) for p in pieces]
		image, x, y = self.flatten([item for item in layers if item is not None])
		return image, x, y, {"width": image.shape[1], "height": image.shape[0], "pivot_x": x, "pivot_y": y}

	def render_action(self, recipe, creature_action):
		"""Compose every direction x step of one creature action and pack it direction-major.

		Returns (RGBA uint8 sheet, frames[{x,y,w,h,pivot_x,pivot_y}], info). Rows are directions; frames within a row
		are steps, so list index = direction * frames_per_direction + step as the client expects.
		"""
		player_action = cfg.PLAYER_ACTIONS.index(recipe["actions"][creature_action])
		fpd = self.frames_per_direction(recipe, player_action)
		rows = [[self.compose_frame(recipe, player_action, facing, step) for step in range(fpd)]
			for facing in range(cfg.DIRECTION_COUNT)]
		width = max(sum(f[0].shape[1] + cfg.FRAME_GAP for f in row) for row in rows)
		height = sum(max(f[0].shape[0] for f in row) + cfg.FRAME_GAP for row in rows)
		sheet = np.zeros((height, width, 4), dtype=np.uint8)
		frames = []
		y = 0
		for row in rows:
			x = 0
			for image, pivot_x, pivot_y in row:
				h, w = image.shape[:2]
				sheet[y:y + h, x:x + w] = image
				frames.append({"x": x, "y": y, "w": w, "h": h, "pivot_x": pivot_x, "pivot_y": pivot_y})
				x += w + cfg.FRAME_GAP
			y += max(f[0].shape[0] for f in row) + cfg.FRAME_GAP
		info = {"creature_action": creature_action, "player_action": cfg.PLAYER_ACTIONS[player_action],
			"frames_per_direction": fpd, "frame_count": len(frames), "sheet_w": width, "sheet_h": height}
		return sheet, frames, info
