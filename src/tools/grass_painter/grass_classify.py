"""Per-pixel grass classifier (HB-0741), shared by classify_tiles.py (the batch run) and the painter's server.

A pixel is grass when three things hold, each scored 0..1 and multiplied:
  * COLOUR  - how common its colour is in the reference palette (12 hand-checked green grass tiles);
  * BLADES  - fine high-frequency texture is present (flat paint, water and smooth dirt have none);
  * NO BULK - little coarse, mid-frequency structure around it. Cliffs, rock and walls share grass's dark olive shades
              but their shading comes in big strokes (mid-frequency energy 8-14 against grass's 4, measured 2026-10-23);
              this term is what keeps their dark pixels out.
The tile's mask is the smoothed score (hysteresis: strong seeds grow into medium pixels), holes filled and specks
dropped; tiles that are mostly NOT grass get a finer pass so a small green spot keeps its own outline. Confidence is
how strongly the masked pixels match (their mean score) times an area factor, never the tile's average greenness.

Flowers: saturated red / yellow / purple or bright white specks. They are never masked (no blades grow over them) and,
like a score in the borderline band, they send the tile to the CONTEXT fallback: the tiles around a few of its real
placements decide whether this is flowers in a field or part of a bigger non-grass shape.
"""

import hashlib
import json
import os

import numpy
from scipy import ndimage

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
RESULTS_DIR = os.path.join(REPO, "build", "grass_painter", "classified")   # classify_tiles.py writes, the painter reads
VERSION = 4                      # bump when anything below changes what a tile gets; the batch tool re-runs every tile
SAMPLE_SET = (430, 416, 440, 431, 417, 439, 428, 447, 429, 449, 413, 443)   # most-placed clean green grass (survey v2)
TILE = 32
QUALIFY = 0.75                    # the user's bar: at or above it a tile is grass and auto-masked
BORDERLINE_LOW = 0.50             # [0.50, 0.75): uncertain, the context decides and a human looks

# ---- the palette ------------------------------------------------------------------------------------------------
PALETTE_LEVELS = 16               # colour bins per channel (4 bits)
PALETTE_SMOOTH = 3                # bins: a colour next to a sampled one counts too
PALETTE_PERCENTILE = 10.0         # the score 90 % of the sample's own pixels reach is "full colour match"
COLOUR_LOW, COLOUR_HIGH = 0.35, 1.0   # colour score ramps from this share of that threshold up to it
HUE_RAMP = (52.0, 64.0)           # degrees: grass blades sit at 70-80, mossy rock and dirt at 40-53 (measured 2026-10-23);
HUE_TOP = (120.0, 140.0)          # the 16-level palette alone cannot tell them apart. Grass blades measure 59-90
                                  # (p10-p90); the teal swamp texture of sheet 21 is 149-167 and is not green grass.
SAT_RAMP = (0.35, 0.50)           # grass blades are saturated (p10 0.56-0.73); dim olive moss on stone is 0.25-0.36
# A parametric green beside the palette: lighter, sunlit grass (value up to 0.42, measured on 1405 / 1451) is the same
# grass but falls outside the sample's colours. The colour term is the better of the two; hue, saturation and the
# texture terms still have to agree.
GREEN_VAL_RAMP = (0.06, 0.12)     # darker than this is shadow
GREEN_VAL_TOP = (0.75, 0.90)      # brighter than this is paint or a highlight, not a blade

# ---- texture (luminance, pixel scale) -----------------------------------------------------------------------------
FINE_SIGMA, COARSE_SIGMA = 0.7, 2.5   # blade detail lives under FINE, rock and cliff shading between FINE and COARSE
ENERGY_WINDOW = 5                 # px: local mean of each band's absolute energy
BLADE_LOW, BLADE_HIGH = 1.2, 2.6  # fine energy: below LOW is flat (no blades), past HIGH full (grass measures 4-5)
BULK_LOW, BULK_HIGH = 5.5, 9.0    # coarse energy: grass 3.6-4.7, cliffs and rock 8-14; full score under LOW, none past HIGH

# ---- the mask -----------------------------------------------------------------------------------------------------
SMOOTH_SIGMA = 0.9                # the score is smoothed before thresholding so the edge follows the art, not noise
FINE_SMOOTH_SIGMA = 0.5           # the high-resolution pass for tiles that are mostly not grass
SEED, GROW = 0.62, 0.42           # hysteresis: regions must hold a pixel past SEED; they grow through pixels past GROW
HOLE_MAX_PX = 14                  # holes this small inside grass are filled (a dark blade gap)
BLOB_MIN_PX = 24                  # grass regions smaller than this are specks (a fleck of moss on stone)
FINE_BLOB_MIN_PX = 14             # ...and in the high-resolution pass, so a small green spot survives
FINE_PASS_BELOW = 0.5             # a tile whose first-pass grass share is under this gets the high-resolution pass
WHOLE_SHARE = 0.97                # only a tile this much grass is filled whole (its last pinholes closed)
AREA_FULL_PX = 96                 # grass area that counts in full toward confidence; less scales it down (a 3 px fleck
                                  # with a perfect match is not "75 % sure this tile holds grass")
INTERIOR_RAMP = (0.15, 0.40)      # share of mask pixels whose 3x3 is all mask: speckled moss on stone 0.00-0.05, grass
                                  # edges 0.43-0.72, whole grass 1.0. Confidence scales with it.

# ---- flowers and context ------------------------------------------------------------------------------------------
FLOWER_SAT, FLOWER_VAL = 0.45, 0.45   # a saturated, lit pixel outside the green-yellow hues
FLOWER_GREEN_HUE = (50.0, 175.0)      # hues that are foliage, not petals
WHITE_VAL, WHITE_SAT = 0.80, 0.22     # bright, unsaturated: white petals (and snow, which the context then rejects)
FLOWER_MIN_SHARE = 0.004              # this many flower pixels (4 px) make a tile a flower case
FLOWER_SPECK_MAX_PX = 40              # a flower component larger than this is a bed or a shape, not specks in grass
FLOWER_CLEARANCE = 1                  # px kept unmasked around each flower so blades do not cover its edge
FLOWER_GRASS_MIN = 0.25               # flowers in grass need at least this share of grass around them in the tile
CONTEXT_RADIUS = 2                    # 5x5 tiles around a placement
CONTEXT_PLACEMENTS = 3                # placements looked at per ambiguous tile
CONTEXT_GRASS = 0.45                  # neighbour grass share past this: the area is a field
CONTEXT_BARE = 0.12                   # under this: the area is not grass
CONTEXT_WEIGHT = 0.5                  # the blend of the tile's own confidence and the field around it
CONTEXT_PENALTY = 0.7                 # a borderline tile with no grass around keeps this share of its confidence


def art_hash(art):
	return hashlib.sha1(numpy.ascontiguousarray(art).tobytes()).hexdigest()[:12]


def luminance(art):
	return art[..., :3].astype(float) @ [0.299, 0.587, 0.114]


def hsv(art):
	rgb = art[..., :3].astype(float) / 255.0
	mx, mn = rgb.max(-1), rgb.min(-1)
	d = numpy.maximum(mx - mn, 1e-6)
	r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
	h = numpy.where(mx == r, ((g - b) / d) % 6, numpy.where(mx == g, (b - r) / d + 2, (r - g) / d + 4)) * 60.0
	s = numpy.where(mx > 0, (mx - mn) / numpy.maximum(mx, 1e-6), 0.0)
	return h, s, mx


def colour_bins(art):
	q = art[..., :3].astype(int) * PALETTE_LEVELS // 256
	return (q[..., 0] * PALETTE_LEVELS + q[..., 1]) * PALETTE_LEVELS + q[..., 2]


def ramp(x, low, high):
	return numpy.clip((x - low) / (high - low), 0.0, 1.0)


class palette:
	def __init__(self, sample_arts):
		bins = numpy.concatenate([colour_bins(a).ravel() for a in sample_arts])
		hist = numpy.bincount(bins, minlength=PALETTE_LEVELS ** 3).astype(float).reshape((PALETTE_LEVELS,) * 3)
		hist = ndimage.uniform_filter(hist, PALETTE_SMOOTH, mode="constant")
		self.hist = (hist / hist.max()).ravel()
		self.threshold = float(numpy.percentile(self.hist[bins], PALETTE_PERCENTILE))

	def colour(self, art):
		return ramp(self.hist[colour_bins(art)] / self.threshold, COLOUR_LOW, COLOUR_HIGH)


def energies(art):
	lum = luminance(art)
	fine = ndimage.gaussian_filter(lum, FINE_SIGMA, mode="reflect")
	coarse = ndimage.gaussian_filter(lum, COARSE_SIGMA, mode="reflect")
	blade = ndimage.uniform_filter(numpy.abs(lum - fine), ENERGY_WINDOW, mode="reflect")
	bulk = ndimage.uniform_filter(numpy.abs(fine - coarse), ENERGY_WINDOW, mode="reflect")
	return blade, bulk


def flower_pixels(art):
	h, s, v = hsv(art)
	petal = (s >= FLOWER_SAT) & (v >= FLOWER_VAL) & ((h < FLOWER_GREEN_HUE[0]) | (h > FLOWER_GREEN_HUE[1]))
	white = (v >= WHITE_VAL) & (s <= WHITE_SAT)
	return (petal | white) & (art[..., 3] >= 128)


def pixel_score(art, pal):
	"""Per-pixel grass score 0..1 (colour x blades x no bulk); flowers and transparent pixels score 0."""
	blade, bulk = energies(art)
	h, s, v = hsv(art)
	hue = ramp(h, *HUE_RAMP) * (1.0 - ramp(h, *HUE_TOP)) * ramp(s, *SAT_RAMP)
	green = ramp(v, *GREEN_VAL_RAMP) * (1.0 - ramp(v, *GREEN_VAL_TOP))
	score = hue * numpy.maximum(pal.colour(art), green) * ramp(blade, BLADE_LOW, BLADE_HIGH) * (1.0 - ramp(bulk, BULK_LOW, BULK_HIGH))
	score[(art[..., 3] < 128) | flower_pixels(art)] = 0.0
	return score


def clean(m, hole_max, blob_min):
	square = numpy.ones((3, 3), bool)
	for value, limit in ((False, hole_max), (True, blob_min)):
		labels, count = ndimage.label(m == value, structure=square)
		if count:
			sizes = ndimage.sum(numpy.ones_like(m), labels, range(1, count + 1))
			small = numpy.concatenate([[False], sizes < limit])[labels]
			m = numpy.where(small, not value, m)
	return m


def hysteresis(smooth):
	strong = smooth >= SEED
	weak = smooth >= GROW
	labels, count = ndimage.label(weak, structure=numpy.ones((3, 3), bool))
	if not count:
		return weak
	keep = numpy.concatenate([[False], ndimage.maximum(strong, labels, range(1, count + 1)) > 0])
	return keep[labels]


def mask_from_score(score, fine):
	smooth = ndimage.gaussian_filter(score, FINE_SMOOTH_SIGMA if fine else SMOOTH_SIGMA, mode="nearest")
	m = hysteresis(smooth)
	return clean(m, HOLE_MAX_PX, FINE_BLOB_MIN_PX if fine else BLOB_MIN_PX)


def classify_art(art, pal):
	"""The tile alone: {mask, conf, match, share, fine, flowers (bool array), flower_max}."""
	score = pixel_score(art, pal)
	m = mask_from_score(score, False)
	fine = float(m.mean()) < FINE_PASS_BELOW
	if fine:
		m = mask_from_score(score, True)
	share = float(m.mean())
	if share >= WHOLE_SHARE:
		m = numpy.ones_like(m)
	flowers = flower_pixels(art)
	if flowers.any():
		m &= ~ndimage.binary_dilation(flowers, iterations=FLOWER_CLEARANCE)
	px = int(m.sum())
	match = float(score[m].mean()) if px else 0.0
	interior = float(ndimage.binary_erosion(m, numpy.ones((3, 3), bool), border_value=1).sum()) / px if px else 0.0
	conf = match * min(1.0, px / AREA_FULL_PX) * float(ramp(interior, *INTERIOR_RAMP))
	flower_max = 0
	if flowers.any():
		labels, count = ndimage.label(flowers, structure=numpy.ones((3, 3), bool))
		flower_max = int(ndimage.sum(flowers, labels, range(1, count + 1)).max())
	return {"mask": m, "conf": conf, "match": match, "share": float(m.mean()), "fine": fine, "flowers": flowers,
		"flower_max": flower_max, "green": float(score.mean())}


def ambiguous(result):
	"""Needs the context fallback: a borderline score, or flower specks mixed into a partly green tile."""
	flower_case = float(result["flowers"].mean()) >= FLOWER_MIN_SHARE and result["share"] >= FLOWER_GRASS_MIN
	return BORDERLINE_LOW <= result["conf"] < QUALIFY or flower_case


def decide(result, field):
	"""The best guess from the context. `field` is the neighbour grass share around the tile's placements (None when it
	has none). Returns (conf, mask, reason); the mask only loses pixels, never gains them."""
	conf, mask = result["conf"], result["mask"]
	flower_case = float(result["flowers"].mean()) >= FLOWER_MIN_SHARE and result["share"] >= FLOWER_GRASS_MIN
	if field is None:
		return conf, mask, "context: unplaced, judged alone"
	if flower_case:
		if result["flower_max"] > FLOWER_SPECK_MAX_PX:
			return conf, mask, "context: part of a larger non-grass shape (flower bed or bush), flowers left bare"
		if field >= CONTEXT_GRASS:
			blended = (1 - CONTEXT_WEIGHT) * result["match"] + CONTEXT_WEIGHT * field
			return max(conf, blended), mask, "context: flowers in grass, flowers left bare"
		if field < CONTEXT_BARE:
			return conf * CONTEXT_PENALTY, mask, "context: flowers with no grass around (garden or path)"
		return conf, mask, "context: flowers at a grass edge"
	if field >= CONTEXT_GRASS:
		# a grass field around may lift a tile, never lower it (a 74 % tile in a 45 % field stays 74 %)
		return max(conf, (1 - CONTEXT_WEIGHT) * conf + CONTEXT_WEIGHT * field), mask, "context: grass field around"
	if field < CONTEXT_BARE:
		return conf * CONTEXT_PENALTY, mask, "context: no grass around"
	return conf, mask, "context: mixed surroundings"


OVERRIDES_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "grass_overrides.json")
# confirmed: the classifier's result stands, the tile leaves the queue; not_auto: keeps its mask for Suggest but never
# auto-masks (capped just under the bar)
VERDICTS = ("grass", "not_grass", "confirmed", "not_auto")
NOT_AUTO_CAP = QUALIFY - 0.01


def read_overrides():
	"""Hand checks that correct clear misclassifications (authored; the batch tool and the painter both apply them)."""
	if not os.path.isfile(OVERRIDES_PATH):
		return {}
	with open(OVERRIDES_PATH, encoding="utf-8") as handle:
		out = {}
		for o in json.load(handle)["tiles"]:
			if o.get("verdict") not in VERDICTS:
				raise ValueError("grass_overrides.json: tile {} verdict must be one of {}".format(o.get("id"), VERDICTS))
			out[int(o["id"])] = o
		return out


def apply_override(rec, o):
	"""A hand check wins over the classifier: not_grass drops the mask, grass lifts a masked tile over the bar,
	not_auto holds it under the bar (mask kept for Suggest), confirmed keeps the result as it is."""
	rec = dict(rec, decision="override", reason="hand check: " + o["reason"])
	if o["verdict"] == "not_grass":
		rec.update(conf=0.0, px=0)
		rec.pop("rows", None)
	elif o["verdict"] == "grass" and rec.get("px"):
		rec["conf"] = max(rec["conf"], QUALIFY)
	elif o["verdict"] == "not_auto":
		rec["conf"] = min(rec["conf"], NOT_AUTO_CAP)
	return rec


def mask_rows(mask):
	"""The painter's row format: 32 rows of 8 hex digits, bit (31 - x) = pixel x."""
	weights = (1 << numpy.arange(TILE - 1, -1, -1, dtype=numpy.uint64))
	return ["%08x" % int((mask[y].astype(numpy.uint64) * weights).sum()) for y in range(TILE)]
