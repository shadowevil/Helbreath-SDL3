"""Snowflake art generator (HB-0905): 6 designs x 3 sizes, atlas, contact sheet, fall GIF.

Run from anywhere:  python src/tools/snowflake_art/snowflake_art.py
Outputs (relative to the repo root): build/snowflakes/ and build/screenshots/.
Deterministic: every random draw comes from a seeded random.Random.
"""
import json
import math
import random
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

# ---- constants -------------------------------------------------------------------------------

SEED = 905                       # ticket number; one fixed seed for every draw
MASTER_SIZE = 256                # designs are drawn this large, then reduced
CENTRE = MASTER_SIZE / 2.0
RADIUS = 116.0                   # crystal reach inside the master canvas

SIZES = {"speck": 1, "small": 3, "medium": 6, "large": 12}   # output px (starting sizes, tuned in game)
STROKE_WEIGHT = {"speck": 2.4, "small": 2.4, "medium": 1.6, "large": 1.3}   # thicker strokes survive reduction
PEAK_ALPHA = {"speck": 0.6, "small": 0.45, "medium": 0.7, "large": 0.85}    # body peak; speck/small = faint specks
SINGLE_POINT_SIZES = ("speck", "small")   # these sizes carry one glint point instead of facet glints
# GIF: a flake steps down through the sprites as it nears the ground (ground units of height; snow.md sect. 6)
SIZE_ORDER = ("speck", "small", "medium", "large")   # smallest to largest
STEP_HEIGHT_LARGE = 90.0        # above this a flake may show its full (large) sprite
STEP_HEIGHT_MEDIUM = 45.0        # above this at most the medium sprite
STEP_HEIGHT_SMALL = 18.0         # above this at most the small sprite; below it the 1 px speck
BODY_FILL = 0.05                 # see-through ice: the body interior is mostly transparent
EDGE_GAIN = 1.3                  # bright edges and facet lines (high-pass of the mask)
EDGE_BLUR = 5.0
GLINT_GAIN = 3.0                 # glint = only the strongest facet lines
GLINT_BIAS = 0.15
GLINT_LIGHT_DIR = (-0.7, -0.7)   # facets toward the upper left light carry more glint
GLINT_FLOOR = 0.25
GLINT_SPARKLE_SIGMA = 4.0        # centre sparkle on medium and large flakes
GLINT_SPARKLE_GAIN = 0.6
GLINT_POINT_SIGMA = 9.0          # the single twinkle point of the 4 px size
GLINT_POINT_JITTER = 18.0
GLINT_SUFFIX = "_glint"
LIGHT_ANGLE = 30.0               # GIF: fixed light angle in degrees
GLINT_FLASH_POWER = 10.0         # GIF: flash sharpness as a facet crosses the light
FACET_SYMMETRY = 6               # six-fold: a facet faces the light every 60 degrees

COLOR_COOL = np.array([188.0, 214.0, 250.0])   # thin tips: faint cool blue
COLOR_WHITE = np.array([255.0, 255.0, 255.0])  # dense core: white
COLOR_DEFAULT = (210, 228, 255)                # RGB stored where alpha is 0 (avoids dark fringes)
HALO_STRENGTH = 0.28                           # soft rim added around strokes
HALO_BLUR = 6.0
CORE_BLUR = 14.0
CORE_GAIN = 2.0

DESIGNS = ["stellar_dendrite", "thin_star", "broad_dendrite", "fern_dendrite", "loose_clump", "dense_clump"]

# contact sheet
ZOOM = 8
BG_NIGHT = (12, 20, 40, 255)
BG_GREY = (128, 128, 128, 255)
PAD = 14
LABEL_W = 112
ROW_GAP = 16

# fall GIF
GIF_W, GIF_H = 480, 270
GIF_FPS = 20
GIF_SECONDS = 4.0
GIF_MARGIN = 24
GIF_FLAKES = 170
GIF_TIERS = [
	# nearer (lower on screen) flakes are larger; up to this fraction of the screen height, size key, alpha, soft blur
	(0.34, "small", 0.55, 0.0),
	(0.68, "medium", 0.8, 0.0),
	(9.99, "large", 1.0, 0.7),
]

# Camera projection: .claude/design/plans/snow.md sect. 6, "Camera angle" (measured from the user's
# snow/camera-axes.png): orthographic, looking down about 42.3 deg, turned 45 deg to the ground axes.
# screen_x = (x - z) * cos45 ; screen_y = (x + z) * sin45 * GROUND_FORESHORTEN - y * HEIGHT_SCALE
TURN_COS = math.cos(math.radians(45.0))
TURN_SIN = math.sin(math.radians(45.0))
GROUND_FORESHORTEN = 0.673       # sin 42.3 deg: ground depth foreshortening (both axes at ~34 deg)
HEIGHT_SCALE = 0.740             # cos 42.3 deg: height drawn per ground px
LEVEL_FLAKE_SQUASH = 0.673       # a flat crystal lying level is drawn at this height ratio; 1.0 when edge-on to view
ORIGIN_X, ORIGIN_Y = GIF_W / 2.0, GIF_H / 2.0   # screen position of the ground origin

# fall simulation (ground units; one unit is one ground px)
SPAWN_HEIGHT = (450.0, 600.0)    # flakes start above the screen top so they fall into view
FALL_FRACTION = 0.75             # of the clip a flake falls; the rest it lies on the ground and fades
WIND_BASE = 55.0                 # units/s along the +x ground axis (screen 34 deg down-right)
WIND_GUST = 25.0                 # units/s gust, one period per clip
SWAY_UNITS = 5.0                 # lateral sway along the other ground axis
SWAY_SETTLE_HEIGHT = 60.0        # sway and tumble die out below this height so flakes land flat
TUMBLE_SPIN_DEG = 360.0

# ground plane, reference style (red on one side of the x axis, green on the other, dim for a night scene)
GRID_TILE = 40.0                 # ground units per checker tile
GRID_LINE = 0.7                  # ground units: grid line half width
GROUND_GREEN = ((14, 40, 26), (19, 52, 33))
GROUND_RED = ((44, 18, 24), (56, 23, 30))
GRID_LINE_COLOR = (70, 96, 84)
AXIS_X_COLOR = (150, 50, 50)
AXIS_Z_COLOR = (50, 150, 60)
AXIS_HALF_WIDTH = 1.0


REPO = Path(__file__).resolve().parents[3]
OUT_DIR = REPO / "build" / "snowflakes"
SHOT_DIR = REPO / "build" / "screenshots"


# ---- drawing helpers ---------------------------------------------------------------------------

def polar(cx, cy, angle_deg, r):
	a = math.radians(angle_deg)
	return (cx + r * math.cos(a), cy - r * math.sin(a))


def stroke(d, p0, p1, w, fill=255):
	w = max(1.0, w)
	d.line([p0, p1], fill=fill, width=int(round(w)))
	rr = w / 2.0
	for p in (p0, p1):
		d.ellipse([p[0] - rr, p[1] - rr, p[0] + rr, p[1] + rr], fill=fill)


def hexagon(cx, cy, r, rot=0.0, rng=None, jitter=0.0):
	pts = []
	for k in range(6):
		rr = r * (1.0 + (rng.uniform(-jitter, jitter) if rng else 0.0))
		aa = 60 * k + rot + (rng.uniform(-jitter * 30, jitter * 30) if rng else 0.0)
		pts.append(polar(cx, cy, aa, rr))
	return pts


def outline(d, pts, w, fill=255):
	for i in range(len(pts)):
		stroke(d, pts[i], pts[(i + 1) % len(pts)], w, fill)


def dendrite(d, cx, cy, reach, w, rot, rng, branch_pos, branch_len, branch_ang=60.0, sub=False, arm_noise=0.05):
	"""Six arms with paired side branches; a little per-arm noise so it is not stamped."""
	for k in range(6):
		a = rot + 60 * k
		n = 1.0 + rng.uniform(-arm_noise, arm_noise)
		tip = polar(cx, cy, a, reach * n)
		stroke(d, (cx, cy), tip, w)
		for t, ln in zip(branch_pos, branch_len):
			base = polar(cx, cy, a, reach * n * t)
			length = reach * ln * (1.0 - 0.45 * t) * (1.0 + rng.uniform(-arm_noise, arm_noise))
			for sgn in (-1, 1):
				ba = a + sgn * branch_ang
				end = polar(base[0], base[1], ba, length)
				stroke(d, base, end, w * 0.72)
				if sub:
					for u in (0.45, 0.75):
						sb = (base[0] + (end[0] - base[0]) * u, base[1] + (end[1] - base[1]) * u)
						for s2 in (-1, 1):
							e2 = polar(sb[0], sb[1], ba + s2 * branch_ang, length * 0.38 * (1.2 - u))
							stroke(d, sb, e2, w * 0.5)


# ---- the six designs (each returns an L mask, 0..255, at MASTER_SIZE) ------------------------------
# All are branched-dendrite or aggregate forms: no plate bodies and no solid hexagonal outlines.

def new_canvas():
	img = Image.new("L", (MASTER_SIZE, MASTER_SIZE), 0)
	return img, ImageDraw.Draw(img)


def centre_dot(d, r):
	d.ellipse([CENTRE - r, CENTRE - r, CENTRE + r, CENTRE + r], fill=255)


def make_stellar_dendrite(weight, rng):
	img, d = new_canvas()
	dendrite(d, CENTRE, CENTRE, RADIUS, 5.5 * weight, 90 + rng.uniform(-6, 6),
		rng, (0.30, 0.52, 0.72), (0.44, 0.40, 0.30), branch_ang=55.0)
	centre_dot(d, 9 * weight ** 0.5)
	return img


def make_thin_star(weight, rng):
	"""Thin six-arm star, one pair of short side branches."""
	img, d = new_canvas()
	dendrite(d, CENTRE, CENTRE, RADIUS, 4.0 * weight ** 0.8, 90 + rng.uniform(-6, 6),
		rng, (0.62,), (0.26,), arm_noise=0.06)
	centre_dot(d, 6 * weight ** 0.5)
	return img


def make_broad_dendrite(weight, rng):
	"""Broad-branched dendrite: wide paddle tips on arms and branches, small round centre."""
	img, d = new_canvas()
	rot = 90 + rng.uniform(-6, 6)
	w = 6.0 * weight ** 0.8
	dendrite(d, CENTRE, CENTRE, RADIUS * 0.9, w, rot, rng, (0.38, 0.62), (0.40, 0.30), branch_ang=55.0)
	for k in range(6):
		a = rot + 60 * k
		tip = polar(CENTRE, CENTRE, a, RADIUS * 0.9)
		tr = 11 * weight ** 0.5
		d.ellipse([tip[0] - tr, tip[1] - tr, tip[0] + tr, tip[1] + tr], fill=255)
		for t, ln in ((0.38, 0.40), (0.62, 0.30)):
			base = polar(CENTRE, CENTRE, a, RADIUS * 0.9 * t)
			length = RADIUS * 0.9 * ln * (1.0 - 0.45 * t)
			for sgn in (-1, 1):
				e = polar(base[0], base[1], a + sgn * 55.0, length)
				br = 7 * weight ** 0.5
				d.ellipse([e[0] - br, e[1] - br, e[0] + br, e[1] + br], fill=255)
	centre_dot(d, 10 * weight ** 0.5)
	return img


def make_fern_dendrite(weight, rng):
	"""Fernlike: thin arms, few evenly spaced side branches with clear gaps between them."""
	img, d = new_canvas()
	dendrite(d, CENTRE, CENTRE, RADIUS, 2.8 * weight ** 0.5, 90 + rng.uniform(-6, 6),
		rng, (0.22, 0.40, 0.58, 0.76), (0.34, 0.34, 0.30, 0.22),
		branch_ang=48.0, sub=False, arm_noise=0.07)
	centre_dot(d, 5 * weight ** 0.5)
	return img


def fragment(d, p, reach, w, rot, rng):
	dendrite(d, p[0], p[1], reach, w, rot, rng, (0.5,), (0.38,), arm_noise=0.15)


def make_loose_clump(weight, rng):
	"""Two or three tangled dendrite fragments."""
	img, d = new_canvas()
	for i in range(3):
		p = polar(CENTRE, CENTRE, 120 * i + rng.uniform(-25, 25), rng.uniform(26, 44))
		fragment(d, p, rng.uniform(52, 68), 4.5 * weight ** 0.8, rng.uniform(0, 60), rng)
	return img


def make_dense_clump(weight, rng):
	"""Dense aggregate: many fused fragments with fused cores."""
	img, d = new_canvas()
	parts = []
	for i in range(9):
		parts.append((polar(CENTRE, CENTRE, rng.uniform(0, 360), rng.uniform(4, 50)),
			rng.uniform(34, 50), rng.uniform(0, 60)))
	for (p, r, rot) in parts:
		fragment(d, p, r * 1.05, 3.0 * weight ** 0.5, rot, rng)
	return img


MAKERS = {
	"stellar_dendrite": make_stellar_dendrite,
	"thin_star": make_thin_star,
	"broad_dendrite": make_broad_dendrite,
	"fern_dendrite": make_fern_dendrite,
	"loose_clump": make_loose_clump,
	"dense_clump": make_dense_clump,
}


# ---- mask -> body and glint RGBA at a target size ---------------------------------------------------

def blur_arr(arr, radius):
	im = Image.fromarray(np.clip(arr * 255.0, 0, 255).astype(np.uint8), "L")
	return np.asarray(im.filter(ImageFilter.GaussianBlur(radius)), dtype=np.float32) / 255.0


def reduce_layer(alpha, rgb, size, peak):
	"""Premultiplied Lanczos reduction of a float alpha plane + rgb to an RGBA image of size x size."""
	premult = rgb * alpha[..., None]
	chans = []
	for c in range(3):
		im = Image.fromarray(premult[..., c].astype(np.float32), "F")
		chans.append(np.asarray(im.resize((size, size), Image.LANCZOS), dtype=np.float32))
	a_small = np.asarray(Image.fromarray(alpha.astype(np.float32), "F").resize((size, size), Image.LANCZOS),
		dtype=np.float32)
	a_small = np.clip(a_small, 0.0, None)
	top = float(a_small.max())
	if top > 0.0:
		a_small = a_small * (peak / top)
		chans = [c * (peak / top) for c in chans]
	a_small = np.clip(a_small, 0.0, 1.0)
	out = np.zeros((size, size, 4), dtype=np.uint8)
	for y in range(size):
		for x in range(size):
			a = a_small[y, x]
			if a < 1.0 / 255.0:
				out[y, x] = (*COLOR_DEFAULT, 0)
				continue
			col = [min(255.0, chans[c][y, x] / a) for c in range(3)]
			out[y, x] = (int(round(col[0])), int(round(col[1])), int(round(col[2])), int(round(a * 255)))
	return Image.fromarray(out, "RGBA")


def gaussian_dot(cx, cy, sigma):
	ys, xs = np.mgrid[0:MASTER_SIZE, 0:MASTER_SIZE].astype(np.float32)
	return np.exp(-((xs - cx) ** 2 + (ys - cy) ** 2) / (2.0 * sigma * sigma)).astype(np.float32)


def shade_and_reduce(mask_img, size, size_name, rng):
	"""Returns (body, glint). Body: see-through ice, faint interior, bright edges and facet lines.
	Glint: only the brightest facet glints (white), flashed by the game as facets face the light."""
	m = np.asarray(mask_img, dtype=np.float32) / 255.0
	hp = np.clip(m - blur_arr(m, EDGE_BLUR), 0.0, 1.0)             # edges and facet lines
	halo = HALO_STRENGTH * blur_arr(m, HALO_BLUR)
	alpha = np.clip(BODY_FILL * m + EDGE_GAIN * hp + 0.5 * halo, 0.0, 1.0)
	core = np.clip(blur_arr(m, CORE_BLUR) * CORE_GAIN, 0.0, 1.0)[..., None]
	rgb = COLOR_COOL * (1.0 - core) + COLOR_WHITE * core
	body = reduce_layer(alpha, rgb, size, PEAK_ALPHA[size_name])

	if size_name in SINGLE_POINT_SIZES:
		jx = rng.uniform(-GLINT_POINT_JITTER, GLINT_POINT_JITTER)
		jy = rng.uniform(-GLINT_POINT_JITTER, GLINT_POINT_JITTER)
		g = gaussian_dot(CENTRE + jx, CENTRE + jy, GLINT_POINT_SIGMA)
	else:
		ys, xs = np.mgrid[0:MASTER_SIZE, 0:MASTER_SIZE].astype(np.float32)
		toward = ((xs - CENTRE) * GLINT_LIGHT_DIR[0] + (ys - CENTRE) * GLINT_LIGHT_DIR[1]) / (RADIUS * 1.4)
		ramp = GLINT_FLOOR + (1.0 - GLINT_FLOOR) * np.clip((toward + 1.0) / 2.0, 0.0, 1.0) ** 2
		g = np.clip(hp * GLINT_GAIN - GLINT_BIAS, 0.0, 1.0) * ramp
		g = np.maximum(g, GLINT_SPARKLE_GAIN * gaussian_dot(CENTRE, CENTRE, GLINT_SPARKLE_SIGMA))
	white = np.broadcast_to(COLOR_WHITE, (MASTER_SIZE, MASTER_SIZE, 3))
	glint = reduce_layer(np.clip(g, 0.0, 1.0), white, size, 1.0)
	return body, glint


def build_flakes():
	flakes = {}
	for di, design in enumerate(DESIGNS):
		for size_name, px in SIZES.items():
			rng = random.Random(SEED * 100 + di)      # same shape across sizes, only stroke weight differs
			mask = MAKERS[design](STROKE_WEIGHT[size_name], rng)
			body, glint = shade_and_reduce(mask, px, size_name, rng)
			flakes[(design, size_name)] = body
			flakes[(design, size_name + GLINT_SUFFIX)] = glint
	return flakes


# ---- outputs --------------------------------------------------------------------------------------

def write_pngs_and_atlas(flakes):
	OUT_DIR.mkdir(parents=True, exist_ok=True)
	for (design, key), img in flakes.items():
		img.save(OUT_DIR / f"flake_{design}_{key}.png")
	gap = 1
	row_h = max(SIZES.values()) + gap
	sheet_w = gap + 2 * (sum(SIZES.values()) + gap * len(SIZES))
	sheet = Image.new("RGBA", (sheet_w, gap + row_h * len(DESIGNS)), (*COLOR_DEFAULT, 0))
	frames = []
	for row, design in enumerate(DESIGNS):
		x = gap
		y = gap + row * row_h
		for suffix in ("", GLINT_SUFFIX):
			for size_name, px in SIZES.items():
				sheet.paste(flakes[(design, size_name + suffix)], (x, y))
				frames.append({"name": f"flake_{design}_{size_name}{suffix}", "design": design, "size": px,
					"layer": "glint" if suffix else "body",
					"x": x, "y": y, "w": px, "h": px, "pivot_x": px / 2.0, "pivot_y": px / 2.0})
				x += px + gap
	sheet.save(OUT_DIR / "snowflakes_sheet.png")
	text = json.dumps({"image": "snowflakes_sheet.png", "width": sheet.width, "height": sheet.height,
		"frames": frames}, indent="\t")
	with open(OUT_DIR / "snowflakes_sheet.json", "w", encoding="utf-8", newline="\n") as f:
		f.write(text + "\n")


def write_contact_sheet(flakes):
	SHOT_DIR.mkdir(parents=True, exist_ok=True)
	font = ImageFont.load_default()
	variants = (("body", ""), ("body+glint", GLINT_SUFFIX))
	cell_w = {n: 2 * (ZOOM * px + PAD) + 2 * (px + 4) + PAD for n, px in SIZES.items()}
	panel_w = PAD + LABEL_W + sum(cell_w.values())
	row_h = ZOOM * max(SIZES.values()) + ROW_GAP
	head_h = 34
	panel_h = head_h + row_h * len(DESIGNS) + PAD
	sheet = Image.new("RGBA", (panel_w * 2, panel_h), BG_NIGHT)
	for pi, (bg, fg, title) in enumerate(((BG_NIGHT, (230, 230, 230, 255), "night blue"),
			(BG_GREY, (10, 10, 10, 255), "mid grey"))):
		ox = pi * panel_w
		sheet.paste(Image.new("RGBA", (panel_w, panel_h), bg), (ox, 0))
		d = ImageDraw.Draw(sheet)
		d.text((ox + PAD, 8), f"snowflakes on {title}: {ZOOM}x nearest (body, body+glint) and native", fill=fg, font=font)
		for row, design in enumerate(DESIGNS):
			y = head_h + row * row_h
			d.text((ox + PAD, y + 4), design, fill=fg, font=font)
			x = ox + PAD + LABEL_W
			for size_name, px in SIZES.items():
				natives = []
				for label, suffix in variants:
					body = flakes[(design, size_name)]
					comp = body.copy()
					if suffix:
						comp.alpha_composite(flakes[(design, size_name + suffix)])
					big = comp.resize((px * ZOOM, px * ZOOM), Image.NEAREST)
					sheet.alpha_composite(big, (x, y))
					d.text((x, y + px * ZOOM + 1), f"{px}px {label}", fill=fg, font=font)
					natives.append(comp)
					x += px * ZOOM + PAD
				for comp in natives:
					sheet.alpha_composite(comp, (x, y))
					x += px + 4
				x += PAD
	sheet.convert("RGB").save(SHOT_DIR / "snowflakes_contact.png")


def project(x, y, z):
	return (ORIGIN_X + (x - z) * TURN_COS,
		ORIGIN_Y + (x + z) * TURN_SIN * GROUND_FORESHORTEN - y * HEIGHT_SCALE)


def unproject_ground(sx, sy):
	a = (sx - ORIGIN_X) / TURN_COS
	b = (sy - ORIGIN_Y) / (TURN_SIN * GROUND_FORESHORTEN)
	return (a + b) / 2.0, (b - a) / 2.0


def ground_image():
	"""The ground plane seen through the same projection: dim checker, faint grid, the two axes."""
	sy, sx = np.mgrid[0:GIF_H, 0:GIF_W].astype(np.float32)
	x, z = unproject_ground(sx, sy)
	tile = ((np.floor(x / GRID_TILE) + np.floor(z / GRID_TILE)) % 2).astype(np.int32)
	img = np.zeros((GIF_H, GIF_W, 3), dtype=np.float32)
	for side, cols in ((z >= 0, GROUND_GREEN), (z < 0, GROUND_RED)):
		for t in (0, 1):
			sel = side & (tile == t)
			img[sel] = cols[t]
	fx = np.abs(((x / GRID_TILE) + 0.5) % 1.0 - 0.5) * GRID_TILE
	fz = np.abs(((z / GRID_TILE) + 0.5) % 1.0 - 0.5) * GRID_TILE
	line = (fx < GRID_LINE) | (fz < GRID_LINE)
	img[line] = img[line] * 0.5 + np.array(GRID_LINE_COLOR, dtype=np.float32) * 0.5
	img[np.abs(z) < AXIS_HALF_WIDTH] = AXIS_X_COLOR      # the x axis (z = 0)
	img[np.abs(x) < AXIS_HALF_WIDTH] = AXIS_Z_COLOR      # the z axis (x = 0)
	return Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), "RGB")


def write_fall_gif(flakes):
	rng = random.Random(SEED + 1)
	frame_count = int(GIF_FPS * GIF_SECONDS)
	two_pi = 2 * math.pi
	bg = ground_image()

	def prep(img, alpha_gain, soft):
		arr = np.asarray(img).copy()
		arr[..., 3] = (arr[..., 3] * alpha_gain).astype(np.uint8)
		sprite = Image.fromarray(arr, "RGBA")
		if soft > 0.0:
			padded = Image.new("RGBA", (sprite.width + 4, sprite.height + 4), (*COLOR_DEFAULT, 0))
			padded.paste(sprite, (2, 2))
			sprite = padded.filter(ImageFilter.GaussianBlur(soft))
		return sprite

	particles = []
	for _ in range(GIF_FLAKES):
		land_sx = rng.uniform(-GIF_MARGIN, GIF_W + GIF_MARGIN)
		land_sy = rng.uniform(-GIF_MARGIN, GIF_H + GIF_MARGIN)
		x, z = unproject_ground(land_sx, land_sy)
		frac = min(max(land_sy / GIF_H, 0.0), 1.0)
		for (limit, size_name, alpha_gain, soft) in GIF_TIERS:
			if frac <= limit:
				break
		design = rng.choice(DESIGNS)
		particles.append({
			"x": x, "z": z, "depth": x + z,
			"max_rank": SIZE_ORDER.index(size_name),
			"sets": {n: (prep(flakes[(design, n)], alpha_gain, soft if n == size_name else 0.0),
				prep(flakes[(design, n + GLINT_SUFFIX)], alpha_gain, soft if n == size_name else 0.0))
				for n in SIZE_ORDER},
			"ph0": rng.random(), "spawn": rng.uniform(*SPAWN_HEIGHT),
			"sway_k": rng.choice((1, 2, 3)), "phase": rng.uniform(0, two_pi),
			"rock": rng.random() < 0.5, "spin": rng.choice((-1, 1)) * TUMBLE_SPIN_DEG,
			"rock_amp": rng.uniform(25, 55), "tilt_k": rng.choice((1, 2)),
			"facet": rng.uniform(0, 360.0 / FACET_SYMMETRY),
		})
	particles.sort(key=lambda p: p["depth"])        # nearer (lower on screen) flakes draw later

	frames = []
	for fi in range(frame_count):
		u = fi / frame_count                      # 0..1 over the clip, so the loop closes
		frame = bg.copy()
		gust = WIND_GUST * math.sin(two_pi * u)
		for p in particles:
			ph = (p["ph0"] + u) % 1.0
			if ph < FALL_FRACTION:
				y = p["spawn"] * (1.0 - ph / FALL_FRACTION)
				fade = 1.0
			else:
				y = 0.0
				fade = 1.0 - (ph - FALL_FRACTION) / (1.0 - FALL_FRACTION)
			fall_speed = p["spawn"] / (FALL_FRACTION * GIF_SECONDS)
			settle = min(1.0, y / SWAY_SETTLE_HEIGHT)
			# wind pushes along +x only: earlier (higher) positions lie up-wind of the landing point
			wx = p["x"] - (WIND_BASE + gust) * y / fall_speed
			wz = p["z"] + SWAY_UNITS * settle * math.sin(two_pi * p["sway_k"] * u + p["phase"])
			sx, sy = project(wx, y, wz)
			ang = (p["rock_amp"] * math.sin(two_pi * u + p["phase"]) if p["rock"] else p["spin"] * u) * settle
			tilt = abs(math.sin(two_pi * p["tilt_k"] * u / 2.0 + p["phase"])) * settle
			squash = LEVEL_FLAKE_SQUASH + (1.0 - LEVEL_FLAKE_SQUASH) * tilt
			facing = math.cos(math.radians(FACET_SYMMETRY * (ang + p["facet"] - LIGHT_ANGLE)))
			flash = max(0.0, facing) ** GLINT_FLASH_POWER
			# step down through the real sprites as height falls; never scaled in code to shrink
			if y > STEP_HEIGHT_LARGE:
				rank = 3
			elif y > STEP_HEIGHT_MEDIUM:
				rank = 2
			elif y > STEP_HEIGHT_SMALL:
				rank = 1
			else:
				rank = 0
			size_now = SIZE_ORDER[min(rank, p["max_rank"])]
			for key, sprite in zip(("body", "glint"), p["sets"][size_now]):
				if size_now == "speck":
					sp = sprite
				else:
					sp = sprite.rotate(ang, resample=Image.BICUBIC)
					nh = max(1, int(round(sp.height * squash)))
					if nh != sp.height:
						sp = sp.resize((sp.width, nh), Image.LANCZOS)
				alpha = sp.getchannel("A")
				if key == "glint":
					if flash < 0.02:
						continue
					alpha = alpha.point(lambda v, f=flash * fade: int(v * f))
				elif fade < 1.0:
					alpha = alpha.point(lambda v, f=fade: int(v * f))
				frame.paste(sp.convert("RGB"), (int(round(sx - sp.width / 2.0)), int(round(sy - sp.height / 2.0))), alpha)
		frames.append(frame)
	pal = [f.quantize(colors=255, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE) for f in frames]
	pal[0].save(SHOT_DIR / "snowflakes_fall.gif", save_all=True, append_images=pal[1:],
		duration=int(round(1000 / GIF_FPS)), loop=0, optimize=False, disposal=1)


def main():
	try:
		sys.stdout.reconfigure(encoding="utf-8", errors="replace")
	except Exception:
		pass
	start = time.perf_counter()
	flakes = build_flakes()
	write_pngs_and_atlas(flakes)
	write_contact_sheet(flakes)
	write_fall_gif(flakes)
	print(f"snowflake_art: {len(flakes)} sprites (body + glint), atlas, contact sheet, gif in "
		f"{time.perf_counter() - start:.2f} s")


if __name__ == "__main__":
	main()
