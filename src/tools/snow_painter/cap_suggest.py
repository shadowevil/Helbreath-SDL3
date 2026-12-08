"""Snow cap suggestions from an object's art (HB-0905): the cap editor's Suggest and Roof pick, served by serve.py.

    python src/tools/snow_painter/cap_suggest.py <art.png> <out.png> [--kind building|tree|prop] [--pick x,y ...]
        writes a heat map preview (red = early, blue = late) over the art; a test aid, it never saves a cap

A mask value is how early a px gathers snow: 1 (the lightest snow) .. 255 (only at depth 1.0); 0 = never (README sect. 3).

Buildings: roof px are told from wall px PER ART, so no colour is assumed. Seeds come from the shape: a band just under
the silhouette's top in every column is open to the sky (mostly roof), a band just above its bottom stands on the ground
(mostly wall). Every px is scored by how alike it is to each seed set (a kernel density over blurred colour, fine and
broad texture and vertical-edge share), so brown, red, slate or black roofs and stone, timber or plank walls all work.
Then the mask is cleaned with round elements only, windows are dropped by their shape (a small piece ringed by wall),
small holes fill, and the edge is smoothed (a blur and a re-threshold) so it follows the art's lines, never a box.
Values per column roof run: the ridge gathers first, the eave last; tall narrow spires late; a narrow taper at the edge.
Trees: canopy tops open to the sky early, fading down the canopy. Props: tops and ledges open to the sky.
Roof pick: grows one plane from a click over the same BLURRED features, so noisy tiles fill as one plane.
"""

import base64
import sys

import numpy as np
from scipy import ndimage as ndi

BYTE_MAX = 255
# ---- features ----
COLOUR_SIGMA = 4.0          # px: colour is judged blurred, so tile noise and mortar never split a plane
FINE_TEX_SIGMA = 3.0        # px: local luminance spread (tile grain, mortar)
BROAD_TEX_SIGMA = 10.0      # px: spread of the lightly blurred luminance (windows, pilasters, timbers on walls)
BROAD_PRE_SIGMA = 2.0
EDGE_SIGMA = 6.0            # px: the share of vertical edges (wall corners, posts, jambs)
EDGE_INSET = 2              # the silhouette's own edge is not texture
LINE_PX = 30                # px: a vertical edge this long (three stacked thirds) is a wall's post, jamb or corner
LINE_PRE_SIGMA = 0.8
LINE_SLACK = 3              # px of horizontal slack for a not quite vertical line
LINE_SIGMA = 6.0
LINE_FLOOR = 4.0            # keeps flat, edgeless areas from scoring on noise
FEATURE_WEIGHTS = np.array([1.0, 1.0, 1.0, 1.0, 1.0, 0.8, 1.2], np.float32)   # L a b, fine and broad tex, vertical share, lines
# ---- seeds and scoring ----
SEED_GAP = 3                # px skipped at the silhouette's edge before a seed band starts
ROOF_BAND = 0.06            # share of the art's height: the band under each column's top (open to the sky)
ROOF_BAND_MIN = 8
WALL_BAND = 0.15            # share of the art's height: the band above each column's bottom (stands on the ground)
SEED_SAMPLES = 600          # seeds per class in the density
SCORE_STRIDE = 3            # px: the score is computed on this grid and interpolated (the features are blurred anyway)
KERNEL_WIDTH = 0.6          # in feature standard deviations
KERNEL_CLIP = 80.0          # the kernel's exponent is clipped here (exp(-80) still a normal float32)
SCORE_CHUNK = 8000
SCORE_BLUR = 2.0
RARE_FLOOR = 0.05           # share of the roof seeds' typical density that a px must beat to lean roof
SKY_PRIOR_DEPTH = 0.15      # share of the art's height under a column's top where the rare floor eases ...
SKY_PRIOR_MIN = 0.2         # ... down to this share at the top itself
REFINE_ROUNDS = 1          # rounds re-seeded from the previous mask (its interior vs the clear wall round it)
REFINE_MARGIN = 6           # px kept clear of the mask's edge on both sides when re-seeding
REFINE_WALL_P = 0.3
REFINE_CUT = 0.65           # the re-seeded round's roof cut (stricter: its seeds reach right up to the walls)
SNAP_PX = 5                 # px: a roof's gap to the silhouette edge that is closed
SKY_KEEP_DEPTH = 0.2      # share of the art's height under each column's top where the first round's roof stays
ROOF_CUT = 0.5
RNG_SEED = 1905
# ---- mask cleanup (every element is a disk) ----
OPEN_RADIUS = 3             # thin bridges and slivers go
CLOSE_RADIUS = 4            # tile seams and small gaps close
SMOOTH_SIGMA = 2.0          # the edge is blurred and re-thresholded: corners round, steps vanish
WINDOW_SHARE = 0.006        # a piece under this share of the opaque px may be a window or door
WINDOW_RING = 4             # px: the ring round a small piece that is judged
WINDOW_OPEN_SKY = 0.2       # a small piece ringed by less than this share of transparent px ...
WINDOW_ROOF_RING = 0.35     # ... and by less than this share of roof is a window or door on a wall: dropped
MIN_PIECE_SHARE = 0.0008    # roof pieces under this share of the opaque px are trim
MIN_PIECE_PX = 60
HOLE_SHARE = 0.0015         # holes under this share of the opaque px fill (seams, a stain); windows are larger
HOLE_MIN_PX = 40
# ---- values ----
RIDGE_VALUE = 0.05          # the ridge line gathers snow at the first dusting
FULL_VALUE = 0.42           # the eave end of a roof run is covered by this depth
RUN_CURVE = 0.8             # <1: most of the run fills early, the eave last
NOISE_AMP = 0.05            # soft, broad unevenness in when a patch fills
NOISE_CELL = 48             # px per noise cell (broad, never speckled)
STEEP_VALUE = 0.7           # tall narrow cones (spires): only deep snow clings, a late thin dusting
STEEP_MAX_WIDTH = 0.09      # share of the art's width: a roof row narrower than this ...
STEEP_MAX_WIDTH_PX = 80
STEEP_ASPECT = 1.5         # ... in a column run at least this many times taller is a spire
TAPER_PX = 4.0              # the last px at the mask's edge gather snow later, so the rendered edge is never a hard step
TAPER_VALUE = 0.75
LATEST_VALUE = 0.95
# ---- trees and props ----
SKY_GAP = 3                 # transparent px above a surface for it to count as open to the sky
FOLIAGE_SAT = 0.22          # blurred saturation of leaves (a trunk or bare branch is greyer)
FOLIAGE_GREEN = 2.0         # or blurred g - max(r, b)
TREE_REACH = 0.12           # share of the art's height a canopy clump's snow reaches down from its top
TREE_CLUMP_SIGMA = 5.0      # px: leaves blur into clumps ...
TREE_CLUMP_CUT = 0.45       # ... at this coverage
TREE_LOW_CUT = 0.8          # share of the art's height below which a tree holds no cap
TREE_TOP_VALUE = 0.08
TREE_LATE_VALUE = 0.7
PROP_REACH = 0.08           # props: share of the art's height below a top or ledge
PROP_REACH_MIN = 4
PROP_TOP_VALUE = 0.1
PROP_LATE_VALUE = 0.6
TREE_SMOOTH_SIGMA = 1.2
# ---- roof pick ----
PICK_WINDOW = 3             # px: the seed is the mean feature of a (2r+1)^2 window round the click
PICK_DEFAULT_TOLERANCE = 18.0   # the editor's Wand slider default: above it the pick widens, below it narrows
PICK_TOL_START = 0.4        # feature standard deviations: the fill is tried from this tolerance ...
PICK_TOL_END = 4.0          # ... up to this one ...
PICK_TOL_STEP = 1.2         # ... widening by this factor
PICK_MIN_PX = 200           # a fill smaller than this is not judged (still growing into its plane)
PICK_MAX_SHARE = 0.6        # a fill over this share of the opaque px has left the plane
PICK_RING = 2               # px: the border ring whose edge strength scores a fill
PICK_SKY_EDGE_PCT = 95      # edge strength is capped at this percentile of the art's (one hard line never dominates)
PICK_MIN_RING = 20          # px of inner border a fill needs to be judged
PICK_LOCAL_EDGE = 1.5       # the fill also crosses px up to this many times the click's own edge strength
PICK_OPEN_FROM_PX = 2000    # a fill this big has its one-px bridges cut
PICK_GOOD_SHARE = 0.9      # the narrowest fill whose border scores this share of the best one is kept
PICK_SIGMA = 7.0            # px: the pick's colour and fine texture blur (wider than Suggest's: tile rows melt)
PICK_EDGE_PCT = 40          # the fill crosses px whose plane-edge strength is under this percentile of the art's ...
PICK_EDGE_PCT_PER_STEP = 1.5   # ... plus this much per Wand slider step (18 -> 67th percentile) ...
PICK_EDGE_PCT_MAX = 97      # ... at most
PLANE_EDGE_SIGMA = 1.5      # px: the blurred features' gradient is lightly smoothed
KINDS = ("building", "tree", "prop")


def disk(r):
	y, x = np.ogrid[-r:r + 1, -r:r + 1]
	return x * x + y * y <= r * r + r * 0.5


def norm_blur(v, m, sigma):
	"""A blur of v over the opaque px only (transparent px neither count nor bleed in)."""
	return ndi.gaussian_filter(v * m, sigma) / np.maximum(ndi.gaussian_filter(m, sigma), 1e-3)


def to_lab(rgb):
	c = rgb / 255.0
	lin = np.where(c > 0.04045, ((c + 0.055) / 1.055) ** 2.4, c / 12.92)
	m = np.array([[0.4124, 0.3576, 0.1805], [0.2126, 0.7152, 0.0722], [0.0193, 0.1192, 0.9505]], np.float32)
	xyz = lin @ m.T / np.array([0.9505, 1.0, 1.089], np.float32)
	f = np.where(xyz > 0.008856, np.cbrt(xyz), 7.787 * xyz + 16.0 / 116.0)
	return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1).astype(np.float32)


def vertical_lines(lum, inner, m):
	"""How much of the local edge energy lies in LONG, straight vertical edges (posts, jambs, pilasters, wall corners):
	the signed horizontal gradient must hold over three stacked thirds of LINE_PX, so a roof's short, staggered tile
	joints score low and a wall's timbers and window sides score high."""
	g = ndi.gaussian_filter(lum, LINE_PRE_SIGMA)
	gx = ndi.sobel(g, 1) * inner
	gy = ndi.sobel(g, 0) * inner
	third = LINE_PX // 3

	def coherent(e):
		s = ndi.uniform_filter1d(e, third, axis=0)
		return np.minimum(np.minimum(np.roll(s, third, 0), s), np.roll(s, -third, 0))

	line = np.maximum(coherent(np.maximum(gx, 0)), coherent(np.maximum(-gx, 0)))
	line = ndi.maximum_filter1d(line, LINE_SLACK, axis=1)
	total = ndi.gaussian_filter(np.hypot(gx, gy), LINE_SIGMA) + LINE_FLOOR
	return norm_blur(ndi.gaussian_filter(line, LINE_SIGMA) / total, m, LINE_SIGMA)


class art_features:
	"""Per-art feature images, standardised over the opaque px (cached per display id by the caller)."""

	def __init__(self, px):
		self.px = px
		self.h, self.w = px.shape[:2]
		self.op = px[..., 3] > 0
		m = self.op.astype(np.float32)
		self.m = m
		lab = to_lab(px[..., :3].astype(np.float32))
		chans = [norm_blur(lab[..., i], m, COLOUR_SIGMA) for i in range(3)]
		lum = lab[..., 0]
		fine = np.sqrt(np.maximum(norm_blur(lum * lum, m, FINE_TEX_SIGMA) - norm_blur(lum, m, FINE_TEX_SIGMA) ** 2, 0))
		chans.append(norm_blur(fine, m, COLOUR_SIGMA))
		soft = norm_blur(lum, m, BROAD_PRE_SIGMA)
		chans.append(np.sqrt(np.maximum(norm_blur(soft * soft, m, BROAD_TEX_SIGMA) - norm_blur(soft, m, BROAD_TEX_SIGMA) ** 2, 0)))
		inner = ndi.binary_erosion(self.op, iterations=EDGE_INSET)
		gx = np.abs(ndi.sobel(lum, 1)) * inner
		gy = np.abs(ndi.sobel(lum, 0)) * inner
		ax, ay = norm_blur(gx, m, EDGE_SIGMA), norm_blur(gy, m, EDGE_SIGMA)
		chans.append(ax / np.maximum(ax + ay, 1e-3))
		chans.append(vertical_lines(lum, inner, m))
		f = np.stack(chans, -1).astype(np.float32)
		if self.op.any():
			x = f[self.op]
			f = (f - x.mean(0)) / (x.std(0) + 1e-6)
		self.z = (f * FEATURE_WEIGHTS).astype(np.float32)
		self.lab, self.fine = lab, fine
		self.sat = None
		self.pz = None
		self.edges = None

	def pick_features(self):
		"""Colour and fine texture blurred wider (PICK_SIGMA), so a roof's tile rows and plank gaps melt into one plane."""
		if self.pz is None:
			chans = [norm_blur(self.lab[..., i], self.m, PICK_SIGMA) for i in range(3)]
			chans.append(norm_blur(self.fine, self.m, PICK_SIGMA))
			f = np.stack(chans, -1).astype(np.float32)
			if self.op.any():
				x = f[self.op]
				f = (f - x.mean(0)) / (x.std(0) + 1e-6)
			self.pz = f
		return self.pz

	def plane_edges(self):
		"""How fast the pick features change per px: low inside a plane, a ridge on its borders."""
		if self.edges is None:
			z = self.pick_features()
			g = np.zeros((self.h, self.w), np.float32)
			for i in range(z.shape[-1]):
				g += ndi.sobel(z[..., i], 0) ** 2 + ndi.sobel(z[..., i], 1) ** 2
			self.edges = ndi.gaussian_filter(np.sqrt(g), PLANE_EDGE_SIGMA)
		return self.edges

	def saturation(self):
		if self.sat is None:
			rgb = self.px[..., :3].astype(np.float32)
			mx, mn = rgb.max(-1), rgb.min(-1)
			self.sat = (mx - mn) / np.maximum(mx, 1.0)
		return self.sat


# ---- the column geometry ----
def column_bounds(op):
	h = op.shape[0]
	has = op.any(axis=0)
	top = np.argmax(op, axis=0)
	bot = h - 1 - np.argmax(op[::-1], axis=0)
	return has, top, bot


def seed_bands(op):
	h = op.shape[0]
	has, top, bot = column_bounds(op)
	yy = np.arange(h)[:, None]
	depth = max(ROOF_BAND_MIN, int(ROOF_BAND * h))
	roof = op & has[None, :] & (yy >= top[None, :] + SEED_GAP) & (yy < top[None, :] + SEED_GAP + depth)
	wall = op & has[None, :] & (yy <= bot[None, :] - SEED_GAP) & (yy > bot[None, :] - SEED_GAP - int(WALL_BAND * h))
	both = roof & wall
	return roof & ~both, wall & ~both


# ---- building roofs ----
def roof_score(feat, rs=None, ws=None):
	"""P(roof) per px: kernel densities of the two seed sets in feature space, on a SCORE_STRIDE grid."""
	op, z = feat.op, feat.z
	if rs is None:
		rs, ws = seed_bands(op)
	if rs.sum() < 2 or ws.sum() < 2:
		return np.zeros(op.shape, np.float32)
	rng = np.random.default_rng(RNG_SEED)
	sets = []
	for s in (rs, ws):
		pts = z[s]
		sets.append(pts[rng.choice(len(pts), min(SEED_SAMPLES, len(pts)), replace=False)].astype(np.float32))
	grid = z[::SCORE_STRIDE, ::SCORE_STRIDE]
	gop = op[::SCORE_STRIDE, ::SCORE_STRIDE].ravel()
	q = np.ascontiguousarray(grid.reshape(-1, grid.shape[-1])[gop])      # opaque grid cells only
	inv = np.float32(1.0 / (2 * KERNEL_WIDTH * KERNEL_WIDTH))
	dens = []
	for pts in sets:
		out = np.zeros(len(q), np.float32)
		p2 = (pts * pts).sum(1)
		for i in range(0, len(q), SCORE_CHUNK):
			c = q[i:i + SCORE_CHUNK]
			d2 = (c * c).sum(1)[:, None] + p2[None, :] - 2.0 * (c @ pts.T)
			# clipped so exp never lands in float32 denormals (a far point weighs ~0 either way, and denormals are slow)
			out[i:i + SCORE_CHUNK] = np.exp(-np.clip(d2 * inv, 0, KERNEL_CLIP)).mean(1)
		full = np.zeros(gop.shape, np.float32)
		full[gop] = out
		dens.append(full.reshape(grid.shape[:2]))
	# a px unlike BOTH seed sets (rare in the roof band too) defaults to no roof: the roof density must be substantial,
	# against a floor scaled by how dense the roof seeds typically are
	rgrid = rs[::SCORE_STRIDE, ::SCORE_STRIDE].ravel()
	typical = np.median(dens[0].ravel()[rgrid]) if rgrid.any() else dens[0].max()
	# near the silhouette's top (open to the sky) a rare px gets the benefit of the doubt: a lit tower roof is unlike the
	# main roof, but it is up there
	has, top, _bot = column_bounds(op)
	below = (np.arange(op.shape[0])[:, None] - top[None, :]) / max(1.0, SKY_PRIOR_DEPTH * op.shape[0])
	floor = RARE_FLOOR * typical * np.clip(below, SKY_PRIOR_MIN, 1.0)[::SCORE_STRIDE, ::SCORE_STRIDE]
	small = dens[0] / np.maximum(dens[0] + dens[1] + floor, 1e-12)
	return upsample(small, op.shape) * op


def upsample(small, shape):
	big = ndi.zoom(small, SCORE_STRIDE, order=1)[:shape[0], :shape[1]]
	return np.pad(big, ((0, shape[0] - big.shape[0]), (0, shape[1] - big.shape[1])), mode="edge").astype(np.float32)


def drop_windows(roof, op):
	"""A small roof piece ringed by wall (little open sky, little roof) is a window or door: dropped by its shape."""
	lab, n = ndi.label(roof)
	if not n:
		return roof
	area = op.sum()
	sizes = ndi.sum(roof, lab, range(1, n + 1))
	out = roof.copy()
	ring_el = disk(WINDOW_RING)
	boxes = ndi.find_objects(lab)
	for k in np.nonzero(sizes < WINDOW_SHARE * area)[0] + 1:
		sy, sx = boxes[k - 1]
		y0, y1 = max(0, sy.start - WINDOW_RING - 1), min(roof.shape[0], sy.stop + WINDOW_RING + 1)
		x0, x1 = max(0, sx.start - WINDOW_RING - 1), min(roof.shape[1], sx.stop + WINDOW_RING + 1)
		p = lab[y0:y1, x0:x1] == k
		ring = ndi.binary_dilation(p, ring_el) & ~p
		if not ring.any():
			continue
		sky = (~op[y0:y1, x0:x1] & ring).sum() / ring.sum()
		other = (roof[y0:y1, x0:x1] & ~p & ring).sum() / ring.sum()
		if sky < WINDOW_OPEN_SKY and other < WINDOW_ROOF_RING:
			out[y0:y1, x0:x1] &= ~p
	return out


def drop_small(mask, min_px):
	lab, n = ndi.label(mask)
	if not n:
		return mask
	sizes = ndi.sum(mask, lab, range(1, n + 1))
	keep = np.zeros(n + 1, bool)
	keep[1:] = sizes >= min_px
	return keep[lab]


def fill_small_holes(mask, op, max_px):
	holes = ndi.binary_fill_holes(mask) & ~mask
	lab, n = ndi.label(holes)
	if not n:
		return mask
	sizes = ndi.sum(holes, lab, range(1, n + 1))
	keep = np.zeros(n + 1, bool)
	keep[1:] = sizes <= max_px
	return mask | (keep[lab] & op)


def smooth_edge(mask, op, sigma):
	"""Blur the binary mask and re-threshold: the edge follows the art's broad lines, corners round, no stair steps."""
	return (ndi.gaussian_filter(mask.astype(np.float32), sigma) > 0.5) & op


def clean_mask(raw, op):
	area = max(1, int(op.sum()))
	m = ndi.binary_opening(raw, disk(OPEN_RADIUS))
	m = drop_windows(m, op)
	m = drop_small(m, max(MIN_PIECE_PX, MIN_PIECE_SHARE * area))
	m = fill_small_holes(m, op, max(HOLE_MIN_PX, HOLE_SHARE * area))
	m = ndi.binary_closing(np.pad(m, CLOSE_RADIUS), disk(CLOSE_RADIUS))[CLOSE_RADIUS:-CLOSE_RADIUS, CLOSE_RADIUS:-CLOSE_RADIUS] & op
	m = smooth_edge(m, op, SMOOTH_SIGMA)
	return drop_small(m, max(MIN_PIECE_PX, MIN_PIECE_SHARE * area))


def smooth_noise(h, w, seed):
	rng = np.random.default_rng(seed)
	grid = rng.uniform(-1.0, 1.0, (h // NOISE_CELL + 2, w // NOISE_CELL + 2)).astype(np.float32)
	return ndi.zoom(grid, NOISE_CELL, order=3)[:h, :w]


def column_runs(mask):
	"""(x, y0, y1) of every vertical run of the mask (y1 exclusive)."""
	h = mask.shape[0]
	pad = np.zeros((h + 2, mask.shape[1]), np.int8)
	pad[1:-1] = mask
	d = np.diff(pad, axis=0)
	starts = np.argwhere(d.T == 1)
	ends = np.argwhere(d.T == -1)
	return [(int(x), int(y0), int(y1)) for (x, y0), (_x, y1) in zip(starts, ends)]


def row_runs(mask):
	"""Per px: the length of the horizontal run of the mask it lies in (0 outside)."""
	out = np.zeros(mask.shape, np.int32)
	for x, y0, y1 in column_runs(mask.T):
		out[x, y0:y1] = y1 - y0
	return out


def steep_parts(mask, w):
	"""Tall narrow cones: rows of the mask narrower than STEEP_MAX_WIDTH inside a column run STEEP_ASPECT times taller."""
	h = mask.shape[0]
	limit = max(8, min(STEEP_MAX_WIDTH_PX, int(STEEP_MAX_WIDTH * w)))
	row_len = row_runs(mask)
	col_len = np.zeros(mask.shape, np.int32)
	for x, y0, y1 in column_runs(mask):
		col_len[y0:y1, x] = y1 - y0
	steep = mask & (row_len < limit) & (col_len > STEEP_ASPECT * row_len)
	steep = ndi.binary_opening(steep, disk(1))
	return drop_small(steep, limit * 2)


def run_values(mask, steep, seed):
	h, w = mask.shape
	val = np.zeros((h, w), np.float32)
	roof = mask & ~steep
	for x, y0, y1 in column_runs(roof):
		n = y1 - y0
		t = np.arange(n, dtype=np.float32) / max(n - 1, 1)
		val[y0:y1, x] = RIDGE_VALUE + (FULL_VALUE - RIDGE_VALUE) * np.power(t, RUN_CURVE)
	noise = smooth_noise(h, w, seed)
	val = np.where(roof, np.clip(val + NOISE_AMP * noise, RIDGE_VALUE, LATEST_VALUE), 0)
	val = np.where(steep, STEEP_VALUE + NOISE_AMP * noise, val)
	return val


def taper(val, mask):
	"""The px within TAPER_PX of the mask's edge gather snow later (eased), so the cap edge grows in softly."""
	if not mask.any():
		return val
	d = ndi.distance_transform_edt(np.pad(mask, 1))[1:-1, 1:-1]
	k = np.clip((TAPER_PX - d + 1.0) / TAPER_PX, 0.0, 1.0) ** 2
	return np.where(mask, np.maximum(val, val + (TAPER_VALUE - val) * k), 0)


def to_bytes(val):
	return np.where(val > 0, np.clip(np.round(val * BYTE_MAX), 1, BYTE_MAX), 0).astype(np.uint8)


def building(feat, seed):
	p = ndi.gaussian_filter(roof_score(feat), SCORE_BLUR)
	mask = clean_mask((p > ROOF_CUT) & feat.op, feat.op)
	first = mask
	for _round in range(REFINE_ROUNDS):
		# the first mask's confident interior and the clear wall round it seed a second, whole-art density
		rs = ndi.binary_erosion(mask, disk(REFINE_MARGIN))
		ws = feat.op & ~ndi.binary_dilation(mask, disk(REFINE_MARGIN)) & (p < REFINE_WALL_P)
		if rs.sum() < 2 or ws.sum() < 2:
			break
		p = ndi.gaussian_filter(roof_score(feat, rs, ws), SCORE_BLUR)
		mask = clean_mask((p > REFINE_CUT) & feat.op, feat.op)
	# up by the sky (the top band of every column) the first round's pieces stay: a lit tower roof unlike the main roof
	# is dropped by the stricter second round, but it is open to the sky
	mask = mask | (first & sky_band(feat.op, SKY_KEEP_DEPTH))
	mask = reach_silhouette(mask, feat.op)
	cones = spires(feat.op, feat.w) & ~mask
	return values_for_mask(mask | cones, feat.w, seed, cones)


def sky_band(op, depth_share):
	"""The opaque px within depth_share of the art's height under their column's top: open to the sky."""
	has, top, _bot = column_bounds(op)
	yy = np.arange(op.shape[0])[:, None]
	band = op & has[None, :] & (yy < top[None, :] + depth_share * op.shape[0])
	return ndi.binary_dilation(band, disk(SNAP_PX)) & op


def spires(op, w):
	"""Tall narrow cones standing on the silhouette's top (spires, turret caps, finials): found from the shape alone, so
	a blue slate spire the colour score calls 'not roof' still gets its late dusting. Each column's top segment, down to
	where the silhouette's row grows wider than a spire, is judged by steep_parts."""
	limit = max(8, min(STEEP_MAX_WIDTH_PX, int(STEEP_MAX_WIDTH * w)))
	has, top, _bot = column_bounds(op)
	yy = np.arange(op.shape[0])[:, None]
	narrow = op & (row_runs(op) < limit)
	# the top segment: px under the column's top through narrow rows only
	wide_below = np.cumsum(op & ~narrow, axis=0) > 0
	seg = narrow & ~wide_below & has[None, :] & (yy >= top[None, :])
	cones = steep_parts(seg, w)
	return smooth_edge(cones, op, TREE_SMOOTH_SIGMA)


def reach_silhouette(mask, op):
	"""The blurred features stop a roof a few px short of the art's own edge (ridge, eave, gable): the opaque px between
	the mask and the silhouette, within SNAP_PX of both, join it. Inner edges (roof over wall) are left as they are."""
	near_mask = ndi.binary_dilation(mask, disk(SNAP_PX)) & op
	near_sky = ndi.binary_dilation(~np.pad(op, SNAP_PX), disk(SNAP_PX))[SNAP_PX:-SNAP_PX, SNAP_PX:-SNAP_PX]
	return smooth_edge(mask | (near_mask & near_sky), op, SMOOTH_SIGMA / 2)


def values_for_mask(mask, w, seed, steep_extra=None):
	steep = steep_parts(mask, w)
	if steep_extra is not None:
		steep = steep | steep_extra
	return to_bytes(taper(run_values(mask, steep, seed), mask))


# ---- trees and props: surfaces open to the sky ----
def sky_values(mask, reach, early, late):
	"""Each run of mask px under at least SKY_GAP transparent px (or the art's top) gathers snow from early at its top
	to late at reach px down; deeper px stay uncapped."""
	h, w = mask.shape
	val = np.zeros((h, w), np.float32)
	for x, y0, y1 in column_runs(mask):
		gap_top = y0 == 0 or not mask[max(0, y0 - SKY_GAP):y0, x].any()
		if not gap_top:
			continue
		n = min(y1 - y0, reach)
		t = np.arange(n, dtype=np.float32) / max(reach - 1, 1)
		val[y0:y0 + n, x] = early + (late - early) * t
	return val


def tree(feat, seed):
	m = feat.m
	sat = norm_blur(feat.saturation(), m, COLOUR_SIGMA)
	rgb = feat.px[..., :3].astype(np.float32)
	green = norm_blur(rgb[..., 1] - np.maximum(rgb[..., 0], rgb[..., 2]), m, COLOUR_SIGMA)
	canopy = feat.op & ((sat > FOLIAGE_SAT) | (green > FOLIAGE_GREEN))
	canopy = smooth_edge(ndi.binary_opening(canopy, disk(1)), feat.op, TREE_SMOOTH_SIGMA)
	# the canopy as leaf clumps (blurred and re-thresholded), so a clump's top shell holds the snow, not every gap's edge
	clumps = ndi.gaussian_filter(canopy.astype(np.float32), TREE_CLUMP_SIGMA) > TREE_CLUMP_CUT
	reach = max(PROP_REACH_MIN, int(TREE_REACH * feat.h))
	val = sky_values(clumps, reach, TREE_TOP_VALUE, TREE_LATE_VALUE)
	val[int(TREE_LOW_CUT * feat.h):] = 0      # the trunk's foot is the ground's snow, not the tree's
	mask = smooth_edge(val > 0, feat.op, TREE_SMOOTH_SIGMA) & canopy
	val = fill_from_nearest(val, mask)
	noise = smooth_noise(feat.h, feat.w, seed)
	val = np.where(mask, np.clip(val + NOISE_AMP * noise, TREE_TOP_VALUE, LATEST_VALUE), 0)
	return to_bytes(taper(val, mask))


def prop(feat, seed):
	reach = max(PROP_REACH_MIN, int(PROP_REACH * feat.h))
	val = sky_values(feat.op, reach, PROP_TOP_VALUE, PROP_LATE_VALUE)
	mask = smooth_edge(val > 0, feat.op, TREE_SMOOTH_SIGMA)
	val = fill_from_nearest(val, mask)
	return to_bytes(taper(val, mask))


def fill_from_nearest(val, mask):
	"""Mask px without a value take their nearest valued px's value."""
	have = val > 0
	if not have.any():
		return np.zeros_like(val)
	_d, (iy, ix) = ndi.distance_transform_edt(~have, return_indices=True)
	return np.where(mask, val[iy, ix], 0)


def suggest(feat, kind, seed):
	"""The mask values (uint8 h x w) for one art."""
	if kind == "tree":
		return tree(feat, seed)
	if kind == "prop":
		return prop(feat, seed)
	return building(feat, seed)


# ---- roof pick ----
def pick_region(feat, points, tolerance):
	"""The union of the planes grown from each click (x, y): px connected to the click whose blurred features lie within
	tolerance of the click's own (a window mean), cleaned and smoothed like Suggest's mask."""
	edges = feat.plane_edges()
	edge_cut = np.percentile(edges[feat.op], min(PICK_EDGE_PCT_MAX, PICK_EDGE_PCT + tolerance * PICK_EDGE_PCT_PER_STEP))
	region = np.zeros(feat.op.shape, bool)
	r = PICK_WINDOW
	for x, y in points:
		if not (0 <= x < feat.w and 0 <= y < feat.h) or not feat.op[y, x]:
			continue
		pz = feat.pick_features()
		win = pz[max(0, y - r):y + r + 1, max(0, x - r):x + r + 1]
		wop = feat.op[max(0, y - r):y + r + 1, max(0, x - r):x + r + 1]
		ref = win[wop].mean(0)
		dist = np.sqrt(((pz - ref) ** 2).sum(-1))
		# alike the click AND off the plane's borders (a plane's blurred features change slowly; an eave or a wall's edge
		# is a ridge in their gradient), so the fill neither stops on tile grain nor leaks along a dark wall
		# a small busy plane (a spire's slates) sits above the art's usual edge strength: its own level is let through
		local = float(np.median(edges[max(0, y - r):y + r + 1, max(0, x - r):x + r + 1][wop]))
		gate = feat.op & (edges <= max(edge_cut, PICK_LOCAL_EDGE * local))
		region |= stable_plane(dist, gate, edges, feat.op, x, y, tolerance / PICK_DEFAULT_TOLERANCE)
	if not region.any():
		return region
	area = max(1, int(feat.op.sum()))
	region = fill_small_holes(region, feat.op, max(HOLE_MIN_PX, HOLE_SHARE * area))
	region = ndi.binary_closing(np.pad(region, CLOSE_RADIUS), disk(CLOSE_RADIUS))[CLOSE_RADIUS:-CLOSE_RADIUS, CLOSE_RADIUS:-CLOSE_RADIUS] & feat.op
	return smooth_edge(region, feat.op, SMOOTH_SIGMA)


def grown(dist, gate, x, y, tol):
	near = (dist <= tol) & gate
	near[y, x] = True
	lab, _n = ndi.label(near)
	region = lab == lab[y, x]
	# one-px bridges are cut only when the region is big enough to lose them (a thin spire keeps its px)
	if region.sum() > PICK_OPEN_FROM_PX:
		opened = ndi.binary_opening(region, disk(1))
		opened[y, x] = True
		lab, _n = ndi.label(opened)
		region = lab == lab[y, x]
	return region


def stable_plane(dist, gate, edges, op, x, y, scale):
	"""The plane at (x, y): the fill is tried at widening tolerances and the one whose BORDER runs along the strongest
	edges is kept (a plane ends at an eave, a ridge, a wall or the silhouette; a fill stopped by tile grain or leaked
	into a wall has a weak border), so one click fits noisy and clean planes alike. scale (the Wand slider over its
	default) widens or narrows that tolerance."""
	opaque = int(op.sum())
	strong = np.percentile(edges[op], PICK_SKY_EDGE_PCT)
	edge_of = np.where(op, edges, strong)
	tried = []
	tol = PICK_TOL_START
	while tol <= PICK_TOL_END:
		cur = grown(dist, gate, x, y, tol)
		area = int(cur.sum())
		if area > PICK_MAX_SHARE * opaque:
			break
		if area >= PICK_MIN_PX:
			ring = ndi.binary_dilation(cur, disk(PICK_RING)) & ~cur & op      # the silhouette is not judged
			score = float(np.minimum(edge_of[ring], strong).mean()) if ring.sum() >= PICK_MIN_RING else 0.0
			tried.append((tol, cur, score))
		tol *= PICK_TOL_STEP
	best, best_tol = None, PICK_TOL_START
	if tried:
		# the narrowest fill whose border is nearly as strong as the strongest: a leak past the plane can find strong
		# borders again (windows, a far eave), so the first good stop wins
		top = max(s for _t, _c, s in tried)
		best_tol, best = next((t, c) for t, c, s in tried if s >= PICK_GOOD_SHARE * top)
	if best is None:
		return grown(dist, gate, x, y, PICK_TOL_START * scale)
	if abs(scale - 1.0) < 1e-3:
		return best
	return grown(dist, gate, x, y, best_tol * scale)


def pick(feat, points, tolerance, seed):
	return values_for_mask(pick_region(feat, points, tolerance), feat.w, seed)


# ---- the RLE (README sect. 3) ----
def rle(values):
	flat = values.ravel()
	if not len(flat):
		return ""
	change = np.nonzero(np.diff(flat.astype(np.int16)))[0] + 1
	starts = np.concatenate([[0], change])
	lengths = np.diff(np.concatenate([starts, [len(flat)]]))
	raw = bytearray()
	for s, n in zip(starts.tolist(), lengths.tolist()):
		v = int(flat[s])
		while n > 0:
			k = min(n, BYTE_MAX)
			raw += bytes([k, v])
			n -= k
	return base64.b64encode(bytes(raw)).decode("ascii")


# ---- the test aid ----
def preview(px, values, path):
	from PIL import Image
	art = px[..., :3].astype(np.float32)
	v = values.astype(np.float32) / BYTE_MAX
	heat = np.stack([255 * (1 - v), 60 + 0 * v, 255 * v], -1)
	on = (values > 0)[..., None]
	mix = np.where(on, art * 0.35 + heat * 0.65, art)
	Image.fromarray(np.concatenate([mix, px[..., 3:4].astype(np.float32)], -1).clip(0, 255).astype(np.uint8), "RGBA").save(path)


def main():
	from PIL import Image
	args = sys.argv[1:]
	if len(args) < 2:
		print(__doc__)
		return
	kind = args[args.index("--kind") + 1] if "--kind" in args else "building"
	px = np.asarray(Image.open(args[0]).convert("RGBA"))
	feat = art_features(px)
	if "--pick" in args:
		pts = [tuple(int(v) for v in s.split(",")) for s in args[args.index("--pick") + 1:] if "," in s]
		values = pick(feat, pts, 18, 1)
	else:
		values = suggest(feat, kind, 1)
	preview(px, values, args[1])
	print("capped px {} of {} opaque".format(int((values > 0).sum()), int(feat.op.sum())))


if __name__ == "__main__":
	main()
