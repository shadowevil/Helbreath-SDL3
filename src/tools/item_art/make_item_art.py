"""Item art pipeline: one painted RGBA source -> inventory icon + ground sprite + pivots.

Commands:
	make     python make_item_art.py make [--longest N | --area N] <out_dir> <name>=<source.png> ...
	preview  python make_item_art.py preview --atlas-dir <dir> --art-dir <out_dir> --dest <sheet.png>
	         [--compare <display_id>:<label> ...]

Run with --help (or <command> --help) for the recipe.
"""
import argparse
import json
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, UnidentifiedImageError

RECIPE = """\
Recipe (user-approved 2026-10-23, HB-0738):
  1. Load the source as RGBA; trim to the content box at alpha >= 128 (stray specks peeled).
  2. Inventory size: longest side = --longest (default 39), or content area = --area N px^2.
     Ground size = 0.5x the inventory size.
  3. Downscale with premultiplied BICUBIC (never plain linear), spread edge colour into
     alpha-0 pixels (4 dilation passes), then UnsharpMask(radius 0.5, percent 60, threshold 0).
  4. Alpha threshold 128 (alpha becomes 0 or 255); RGB cleared where transparent; re-crop tight.
  5. Pivots are centred: (-(w // 2), -(h // 2)).
Outputs in <out_dir>: <name>_inventory.png, <name>_ground.png, pivots.json (tab-indented).
Adding the art to an .hba archive is NOT part of this tool: the user approves the art first.
"""

# --- tunables (each one is a pipeline parameter) ---
TRIM_ALPHA = 128            # a source pixel counts as content at alpha >= this
TRIM_MIN_COUNT = 2          # a row/col needs at least this many content px to survive the speck peel
TRIM_MIN_FRACTION = 0.0025  # peel outer rows/cols whose content count < this fraction of the span (stray specks)
LONGEST_SIDE = 39           # default inventory longest side, px (logs/planks read slightly bigger than Big Potion)
GROUND_RATIO = 0.5          # ground size = inventory size * this (measured convention in items.hba)
UNSHARP_RADIUS = 0.5        # px, applied to the downscaled colour
UNSHARP_PERCENT = 60
UNSHARP_THRESHOLD = 0
ALPHA_CUT = 128             # after resize: alpha >= cut -> 255, else 0
FILL_ITERATIONS = 4         # colour dilation into alpha-0 pixels before unsharp (stops dark bleed)
MIN_PIXELS = 1              # smallest allowed side after sizing
KINDS = ("inventory", "ground")

# preview sheet layout
DEFAULT_COMPARE = ((112, "Iron Ore"), (371, "S.Potion"), (372, "B.Potion"), (394, "Ruby"), (390, "Raw Meat"), (22, "Wd Shield"))
BACKS = {
	"dark": ((34, 30, 26, 255), (52, 46, 40, 255), (235, 225, 205, 255)),
	"light": ((206, 196, 172, 255), (186, 176, 152, 255), (30, 26, 22, 255)),
}
TILE_BACKS = {"dark": ((48, 58, 36, 255), (44, 54, 33, 255)), "light": ((178, 160, 120, 255), (170, 152, 113, 255))}
SHEET_BG = (90, 90, 90, 255)
SHEET_INK = (255, 255, 255, 255)
CELL = 40            # inventory cell, px (matches the in-game slot scale)
LABEL_ROOM = 12      # strip under the inventory cells for labels
TILE = 32            # ground tile, px
CLOSEUP_ZOOM = 6
MOCK_ZOOM_INVENTORY = 3
MOCK_ZOOM_GROUND = 2
BLOCK_GAP = 8
TITLE_ROOM = 14
SHEET_MARGIN = 8
LABEL_CHARS = 7
CLOSEUP_BACKS = ((34, 30, 26, 255), (206, 196, 172, 255))


class ToolError(Exception):
	pass


def positive_int(text):
	value = int(text)
	if value <= 0:
		raise argparse.ArgumentTypeError(f"must be > 0, got {value}")
	return value


def load_rgba(path):
	try:
		im = Image.open(path)
		im.load()
	except FileNotFoundError:
		raise ToolError(f"source not found: {path}")
	except (UnidentifiedImageError, OSError) as exc:
		raise ToolError(f"cannot read {path} as an image: {exc}")
	if im.mode != "RGBA":
		print(f"  note: {os.path.basename(path)} mode {im.mode} -> RGBA")
	return im.convert("RGBA")


def trim(im):
	a = np.asarray(im)[..., 3] >= TRIM_ALPHA
	if not a.any():
		raise ToolError("source has no content (fully transparent at the trim alpha)")
	rows = a.sum(1)
	cols = a.sum(0)
	r_min = max(TRIM_MIN_COUNT, int(a.shape[1] * TRIM_MIN_FRACTION))
	c_min = max(TRIM_MIN_COUNT, int(a.shape[0] * TRIM_MIN_FRACTION))
	ys = np.nonzero(rows >= r_min)[0]
	xs = np.nonzero(cols >= c_min)[0]
	if len(ys) == 0 or len(xs) == 0:
		# thin art: nothing survives the speck peel, so keep the plain content box
		ys = np.nonzero(rows > 0)[0]
		xs = np.nonzero(cols > 0)[0]
	box = (int(xs[0]), int(ys[0]), int(xs[-1]) + 1, int(ys[-1]) + 1)
	return im.crop(box), box


def target_size(w, h, longest, area):
	aspect = w / h
	if area > 0:
		tw = max(MIN_PIXELS, round(math.sqrt(area * aspect)))
		return tw, max(MIN_PIXELS, round(tw / aspect))
	if w >= h:
		return longest, max(MIN_PIXELS, round(longest / aspect))
	return max(MIN_PIXELS, round(longest * aspect)), longest


def fill_transparent(rgb, alpha):
	# spread colour from covered pixels into alpha-0 ones so the unsharp kernel sees no black at the edge
	rgb = rgb.astype(np.float32)
	known = alpha > 0
	for _ in range(FILL_ITERATIONS):
		acc = np.zeros_like(rgb)
		cnt = np.zeros(alpha.shape, np.float32)
		for dy in (-1, 0, 1):
			for dx in (-1, 0, 1):
				if dx == 0 and dy == 0:
					continue
				k = np.roll(np.roll(known, dy, 0), dx, 1)
				c = np.roll(np.roll(rgb, dy, 0), dx, 1)
				acc += c * k[..., None]
				cnt += k
		grow = (~known) & (cnt > 0)
		rgb[grow] = acc[grow] / cnt[grow][..., None]
		known = known | grow
	return np.clip(rgb, 0, 255).astype(np.uint8)


def downscale(src, size):
	# premultiplied bicubic reduction ("Bicubic Sharper" = bicubic + mild unsharp)
	pre = src.convert("RGBa").resize(size, Image.Resampling.BICUBIC, reducing_gap=None)
	straight = np.asarray(pre.convert("RGBA")).copy()
	alpha = straight[..., 3]
	rgb = fill_transparent(straight[..., :3], alpha)
	rgb_img = Image.fromarray(rgb, "RGB").filter(
		ImageFilter.UnsharpMask(radius=UNSHARP_RADIUS, percent=UNSHARP_PERCENT, threshold=UNSHARP_THRESHOLD))
	rgb = np.asarray(rgb_img)
	hard = np.where(alpha >= ALPHA_CUT, 255, 0).astype(np.uint8)
	out = np.dstack([rgb, hard])
	out[hard == 0, :3] = 0
	img = Image.fromarray(out, "RGBA")
	bb = img.getchannel("A").getbbox()
	return img.crop(bb) if bb else img


def pivot_of(img):
	return [-(img.width // 2), -(img.height // 2)]


def edge_report(img):
	a = np.asarray(img)
	alpha = a[..., 3] > 0
	inner = alpha.copy()
	inner[1:, :] &= alpha[:-1, :]
	inner[:-1, :] &= alpha[1:, :]
	inner[:, 1:] &= alpha[:, :-1]
	inner[:, :-1] &= alpha[:, 1:]
	ring = alpha & ~inner
	lum = a[..., :3].astype(np.float32).mean(2)
	partial = int(((a[..., 3] > 0) & (a[..., 3] < 255)).sum())
	ring_lum = float(lum[ring].mean()) if ring.any() else 0.0
	return ring_lum, float(lum[inner].mean()) if inner.any() else 0.0, partial


def write_json(path, data):
	# authored JSON: tab indent, no empty lines, LF throughout
	with open(path, "w", encoding="utf-8", newline="\n") as f:
		json.dump(data, f, indent="\t")
		f.write("\n")


def run_make(args):
	for arg in args.sources:
		if "=" not in arg or not arg.split("=", 1)[0]:
			raise ToolError(f"source must be <name>=<source.png>, got {arg}")
	names = [a.split("=", 1)[0] for a in args.sources]
	dupes = sorted({n for n in names if names.count(n) > 1})
	if dupes:
		raise ToolError(f"duplicate item name in one run: {', '.join(dupes)}")
	os.makedirs(args.out_dir, exist_ok=True)
	pivots_path = os.path.join(args.out_dir, "pivots.json")
	pivots = {}
	if os.path.exists(pivots_path):
		try:
			with open(pivots_path, encoding="utf-8") as f:
				pivots.update(json.load(f)["items"])
		except (OSError, ValueError, KeyError, TypeError) as exc:
			raise ToolError(f"cannot merge into existing {pivots_path}: {exc}")
	for arg in args.sources:
		name, path = arg.split("=", 1)
		pivots.pop(name, None)
		src = load_rgba(path)
		trimmed, box = trim(src)
		inv_size = target_size(trimmed.width, trimmed.height, args.longest, args.area)
		gnd_size = (max(MIN_PIXELS, round(inv_size[0] * GROUND_RATIO)), max(MIN_PIXELS, round(inv_size[1] * GROUND_RATIO)))
		sizes = {"inventory": inv_size, "ground": gnd_size}
		for kind in KINDS:
			img = downscale(trimmed, sizes[kind])
			img.save(os.path.join(args.out_dir, f"{name}_{kind}.png"))
			ring, inner, partial = edge_report(img)
			piv = pivot_of(img)
			print(f"{name}_{kind}: {img.width}x{img.height} pivot {piv} edge-ring lum {ring:.1f} interior {inner:.1f} partial-alpha px {partial}")
			pivots.setdefault(name, {})[kind] = {"w": img.width, "h": img.height, "pivot_x": piv[0], "pivot_y": piv[1]}
		print(f"  {name}: source {src.size} trimmed box {box} -> inventory target {inv_size}, ground target {gnd_size}")
	write_json(os.path.join(args.out_dir, "pivots.json"), {
		"notes": "pivot = signed offset from the draw anchor to the frame top-left (dest = anchor + pivot); -(w//2), -(h//2) centres the frame, the items.hba item_atlases convention. The ground draw centres on the tile itself and cancels the pivot.",
		"items": pivots})


def nearest(img, k):
	return img.resize((img.width * k, img.height * k), Image.Resampling.NEAREST)


def run_preview(args):
	atlas_dir, art_dir = args.atlas_dir, args.art_dir
	compare = list(DEFAULT_COMPARE)
	if args.compare:
		compare = []
		for c in args.compare:
			head, sep, label = c.partition(":")
			if not sep or not head.isdigit():
				raise ToolError(f"--compare needs <display_id>:<label>, got {c}")
			compare.append((int(head), label))
	with open(os.path.join(atlas_dir, "frames.json"), encoding="utf-8") as f:
		frames = json.load(f)
	with open(os.path.join(atlas_dir, "items.json"), encoding="utf-8") as f:
		displays = {d["display_id"]: d for d in json.load(f)["displays"]}
	sheets = {k: Image.open(os.path.join(atlas_dir, f"{k}.png")).convert("RGBA") for k in KINDS}
	with open(os.path.join(art_dir, "pivots.json"), encoding="utf-8") as f:
		pivots = json.load(f)["items"]
	new_items = [(n, n.replace("_", " ").title()) for n in pivots]
	items = compare + new_items

	def sprite(kind, entry):
		# (image, pivot_x, pivot_y) for an existing display id or a new item name
		if isinstance(entry, int):
			fr = frames[kind][displays[entry]["male"][kind + "_frame"]]
			img = sheets[kind].crop((fr["x"], fr["y"], fr["x"] + fr["w"], fr["y"] + fr["h"]))
			return img, fr["pivotX"], fr["pivotY"]
		p = pivots[entry][kind]
		return Image.open(os.path.join(art_dir, f"{entry}_{kind}.png")).convert("RGBA"), p["pivot_x"], p["pivot_y"]

	def inventory_row(back):
		bg, cell_bg, ink = BACKS[back]
		img = Image.new("RGBA", (CELL * len(items), CELL + LABEL_ROOM), bg)
		d = ImageDraw.Draw(img)
		for i, (e, n) in enumerate(items):
			x0 = i * CELL
			d.rectangle((x0 + 1, 1, x0 + CELL - 2, CELL - 2), fill=cell_bg)
			spr, px, py = sprite("inventory", e)
			# inventory draws at item position + pivot: the position is the cell centre
			img.alpha_composite(spr, (x0 + CELL // 2 + px, CELL // 2 + py))
			d.text((x0 + 2, CELL), n[:LABEL_CHARS], fill=ink)
		return img

	def ground_row(back):
		a, b = TILE_BACKS[back]
		img = Image.new("RGBA", (TILE * len(items), TILE * 2), a)
		d = ImageDraw.Draw(img)
		for ty in range(2):
			for tx in range(len(items)):
				if (tx + ty) % 2:
					d.rectangle((tx * TILE, ty * TILE, tx * TILE + TILE - 1, ty * TILE + TILE - 1), fill=b)
		for i, (e, _) in enumerate(items):
			spr, _, _ = sprite("ground", e)
			# the client centres the frame on the tile centre (in_game_screen_world_draw.cpp)
			cx, cy = i * TILE + TILE // 2, TILE // 2
			img.alpha_composite(spr, (cx - spr.width // 2, cy - spr.height // 2))
		return img

	blocks = []
	for back in ("dark", "light"):
		blocks.append((f"inventory mock, {back}, 1x", inventory_row(back)))
		blocks.append((f"inventory mock, {back}, {MOCK_ZOOM_INVENTORY}x (nearest)", nearest(inventory_row(back), MOCK_ZOOM_INVENTORY)))
	for back in ("dark", "light"):
		blocks.append((f"ground on {TILE}px tiles, {back}, 1x", ground_row(back)))
		blocks.append((f"ground on {TILE}px tiles, {back}, {MOCK_ZOOM_GROUND}x (nearest)", nearest(ground_row(back), MOCK_ZOOM_GROUND)))
	close = []
	for e, _ in new_items:
		for kind in KINDS:
			spr, _, _ = sprite(kind, e)
			for bg in CLOSEUP_BACKS:
				c = Image.new("RGBA", (spr.width + 2, spr.height + 2), bg)
				c.alpha_composite(spr, (1, 1))
				close.append(nearest(c, CLOSEUP_ZOOM))
	if close:
		strip = Image.new("RGBA", (sum(c.width + BLOCK_GAP for c in close), max(c.height for c in close)), SHEET_BG)
		x = 0
		for c in close:
			strip.alpha_composite(c, (x, 0))
			x += c.width + BLOCK_GAP
		blocks.append((f"new art {CLOSEUP_ZOOM}x: per item inventory dark/light, ground dark/light", strip))

	w = max(b.width for _, b in blocks) + 2 * SHEET_MARGIN
	h = sum(b.height + TITLE_ROOM + BLOCK_GAP for _, b in blocks) + SHEET_MARGIN
	sheet = Image.new("RGBA", (w, h), SHEET_BG)
	d = ImageDraw.Draw(sheet)
	y = SHEET_MARGIN
	for title, b in blocks:
		d.text((SHEET_MARGIN, y), title, fill=SHEET_INK)
		y += TITLE_ROOM
		sheet.alpha_composite(b, (SHEET_MARGIN, y))
		y += b.height + BLOCK_GAP
	os.makedirs(os.path.dirname(os.path.abspath(args.dest)), exist_ok=True)
	sheet.save(args.dest)
	print(f"preview {args.dest} {sheet.size} {os.path.getsize(args.dest)} bytes")


def build_parser():
	parser = argparse.ArgumentParser(
		description="Item art pipeline: painted RGBA source -> inventory icon, ground sprite, pivots.",
		epilog=RECIPE, formatter_class=argparse.RawDescriptionHelpFormatter)
	sub = parser.add_subparsers(dest="command", required=True)
	make = sub.add_parser("make", help="build inventory + ground PNGs and pivots.json from source PNGs",
		epilog=RECIPE, formatter_class=argparse.RawDescriptionHelpFormatter)
	size = make.add_mutually_exclusive_group()
	size.add_argument("--longest", type=positive_int, default=LONGEST_SIDE, help=f"inventory longest side in px (default {LONGEST_SIDE})")
	size.add_argument("--area", type=positive_int, default=0, help="size by content area (px^2) instead of the longest side")
	make.add_argument("out_dir", help="output folder (created)")
	make.add_argument("sources", nargs="+", metavar="name=source.png", help="one or more items")
	make.set_defaults(run=run_make)
	prev = sub.add_parser("preview", help="preview sheet: new art beside existing items (needs extracted item_atlases)",
		epilog="The atlas dir holds inventory.png, ground.png, frames.json and items.json extracted from items.hba.")
	prev.add_argument("--atlas-dir", required=True, help="folder with the extracted atlas sheets and json")
	prev.add_argument("--art-dir", required=True, help="the make output folder (pivots.json + PNGs)")
	prev.add_argument("--dest", required=True, help="preview PNG to write")
	prev.add_argument("--compare", nargs="*", metavar="display_id:label", help="existing display ids to show (default: a standard set)")
	prev.set_defaults(run=run_preview)
	return parser


def main():
	args = build_parser().parse_args()
	try:
		args.run(args)
	except (ToolError, OSError) as exc:
		raise SystemExit(f"error: {exc}")


if __name__ == "__main__":
	main()
