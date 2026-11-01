"use strict";
// The blade-of-grass bake (HB-0741), shared by the page, its bake workers (sim_worker.js) and a Node check: no DOM.
// The stages split the way a client pass would:
//   setArea   - once per area: the objects in the client's order and the OCCLUDER ROW buffer (each pixel holds the
//               depth row of the front-most object drawn there; -1 = bare ground).
//   setMasks / updateTiles - the per-pixel grass mask from the per-tile-id masks (a stroke updates only its tile ids).
//   bake      - per TILE CELL: the blade roots (sampled from the mask, never on a footprint tile).
//   bakeChunk - HB-0826: one client chunk (8 x 8 tiles) baked as an area of the chunk plus the margin its values read,
//               so it holds exactly what a whole-area bake of any region containing that margin holds.
// sim.js holds the chunk store and draws (every frame: sway each blade, depth test, composite over the world).
//
// The depth rule mirrors the client (read only; cited in README.md):
//   draw order   band, tile_y, tile_x                          in_game_screen_world_draw.cpp:568-579
//   object row   tile_y + 0.5 (depth_tile_center_row)          in_game_screen_lighting.cpp:1021-1022, in_game_screen.h:999
//   large object per tile column: tile_y + front_dy[col] + 0.5 in_game_screen_occlusion.cpp:102-173, 212-224
//                front_dy = the front-most footprint tile in that column, else the nearest column's (tie: nearer front)
//   subject row  world_y / 32 (a light's own row)              in_game_screen_lighting.cpp:112-116
//   hidden when  the stamp's row is nearer (greater) than the subject's row
const GrassCore = (() => {
	const TILE = 32;
	const DEPTH_TILE_CENTER_ROW = 0.5;      // in_game_screen.h:999
	const COLUMN_DEPTH_MAX_COLUMNS = 64;    // renderer.h:107
	const STAMP_ALPHA_MIN = 1;              // any covered pixel stamps (the silhouette)
	const NO_OCCLUDER = -1;
	const EDGE_BLUR_RADIUS = 3;             // px: how far in from the mask edge a blade reaches full height and density
	const SUN_FILL = [255, 244, 202], MOON_FILL = [56, 68, 100];   // light_painter/preview.js:19 (the client's fills)
	const NIGHT_AMOUNT = 0.8;
	const STRETCH_SOURCE_SHARE = 0.4;       // "stretch source": the blade is the 40% of pixels above the root, stretched up
	const WIND_WAVE_X = 0.045, WIND_WAVE_Y = 0.02;    // per world px: neighbours share the wave's phase
	// a gust is a narrow band travelling along the wind: ~480 px apart, ~70 px/s at speed 1
	const GUST_RATE = 0.9, GUST_X = 0.012, GUST_Y = 0.005, GUST_SHARPNESS = 5;
	const FLUTTER_RATE = 2.7, FLUTTER_SHARE = 0.18;
	// flicker: a few blades twitch fast for a moment now and then
	const FLICKER_SHARE = 0.3, FLICKER_SLOW = 0.8, FLICKER_FAST = 15, FLICKER_POW = 14, FLICKER_PX = 1.6;
	const TUFT_AMP_LOW = 0.6, TUFT_AMP_HIGH = 1.4;      // per-tuft sway amplitude
	const TUFT_FLATTEN = 0.55;                           // a tuft's root spread is squashed in y (the ground is seen at a slant)
	const TUFT_CENTRE_TALL = 0.35;                       // blades at the tuft's centre stand this much taller than its rim
	const FAN_PX = 3.2, LEAN_JITTER = 0.9, TUFT_LEAN = 0.9;
	const DECAL_CATEGORY = 4, TREE_CATEGORY = 1;         // footprint_data.py:52 CATEGORY_NAMES
	const MAX_BLADE_PX = 32, MIN_BLADE_CAP_PX = 12, MAX_SWAY_PX = 16;   // HB-0827: the tallest blade (client max_blade_px); a pass caps at clamp(height_max, MIN_BLADE_CAP_PX, MAX_BLADE_PX). The clip is grown by these
	const MAX_TUFT_RADIUS = 5;                   // px: a root may sit this far from its tuft's cell
	// patchiness: a smooth, periodic value-noise field in WORLD px, seeded per map
	const NOISE_PERIOD = 256;
	const CLUMP_LOW = 0.32, CLUMP_HIGH = 0.68, CLUMP_GAIN = 1.8;   // the noise band that turns sparse -> dense
	const TUFT_HEIGHT_LOW = 0.65, TUFT_HEIGHT_HIGH = 1.2;           // tufts stand a little taller than the sparse ground
	// variation (HB-0812, mirrored by the client's grass_bake.cpp): look.variation, every swing 0 = the unvaried look
	const NO_VARIATION = { meadow_size: 256, meadow_height: 0, meadow_fullness: 0, height_skew: 0, tuft_variance: 0, blade_spread: 0 };
	const MEADOW_SALT = 7001;             // one meadow field shared by every pass (a tall area is tall for all of them)
	const MEADOW_CONTRAST = 1.6;          // the raw noise sits mostly within +-0.6 of its mean: stretched toward +-1
	const MEADOW_HEIGHT_GAIN = 0.6;       // meadow_height 1: an area stands 0.4x .. 1.6x
	const MEADOW_COUNT_GAIN = 0.6;        // meadow_fullness 1: tufts hold 0.4x .. 1.6x blades, and the sparse end loses its sites
	const SKEW_SHORTEN = 0.65, SKEW_POW = 4;   // height_skew 1: most tufts drop toward 0.35x; only the top of u^4 stays tall
	const LONE_SHARE = 0.4, BIG_GAIN = 1.5;    // tuft_variance 1: 40 % of tufts are one blade, the rest up to 2.5x blades and spread
	const SPREAD_GAIN = 0.7;              // blade_spread 1: a blade stands 0.3x .. 1.7x its tuft's height

	// ---- deterministic hash: a root never moves when the page reloads or another tile is repainted ----
	function hash(x, y, salt) {
		let h = (x * 374761393 + y * 668265263 + salt * 2147483647) | 0;
		h = Math.imul(h ^ (h >>> 13), 1274126177);
		h ^= h >>> 16;
		return (h >>> 0) / 4294967296;
	}
	function mapSeed(name) {   // FNV-1a of the map name: the same map always gets the same clumps
		let h = 2166136261;
		for (let i = 0; i < name.length; i++) h = Math.imul(h ^ name.charCodeAt(i), 16777619);
		return (h >>> 0) % 1000003;
	}
	function lattice(ix, iy, seed) {
		const wrap = (v) => ((v % NOISE_PERIOD) + NOISE_PERIOD) % NOISE_PERIOD;   // periodic: the field tiles
		return hash(wrap(ix), wrap(iy), seed);
	}
	function valueNoise(x, y, seed) {
		const ix = Math.floor(x), iy = Math.floor(y), fx = x - ix, fy = y - iy;
		const sx = fx * fx * (3 - 2 * fx), sy = fy * fy * (3 - 2 * fy);
		const a = lattice(ix, iy, seed), b = lattice(ix + 1, iy, seed), c = lattice(ix, iy + 1, seed), d = lattice(ix + 1, iy + 1, seed);
		const top = a + (b - a) * sx, bottom = c + (d - c) * sx;
		return top + (bottom - top) * sy;
	}
	function clumpAt(wx, wy, size, seed) {   // 0 sparse .. 1 dense: two octaves, the second at half the size
		const n = 0.7 * valueNoise(wx / size, wy / size, seed) + 0.3 * valueNoise(wx * 2 / size, wy * 2 / size, seed + 17);
		const t = Math.min(1, Math.max(0, (n - CLUMP_LOW) / (CLUMP_HIGH - CLUMP_LOW)));
		return t * t * (3 - 2 * t);
	}
	function meadowAt(wx, wy, size, seed) {   // -1 short / sparse .. +1 tall / full: a slow field a few tiles across
		const n = 0.7 * valueNoise(wx / size, wy / size, seed) + 0.3 * valueNoise(wx * 2 / size, wy * 2 / size, seed + 3);
		return Math.min(1, Math.max(-1, (n - 0.5) * 2 * MEADOW_CONTRAST));
	}

	// ---- the client's per-column rows for one object (depth_columns_of) ------------------------------
	function depthColumns(obj) {
		const f = obj.frame;
		const firstDx = Math.floor(f.pivot_x / TILE);
		const count = Math.floor((f.pivot_x + f.w - 1) / TILE) - firstDx + 1;
		const fp = obj.footprint || [];
		const out = { firstDx, frontDy: null, large: false };
		if (count > 1 && fp.length && count <= COLUMN_DEPTH_MAX_COLUMNS) {
			const front = new Array(count);
			for (let c = 0; c < count; c++) {
				const dx = firstDx + c;
				let best = Infinity, dy = 0;
				for (const [tx, ty] of fp) {
					const d = Math.abs(tx - dx);
					if (d < best || (d === best && ty > dy)) { best = d; dy = ty; }
				}
				front[c] = dy;
			}
			out.frontDy = front;
			out.large = front.some((dy) => dy !== 0);
		}
		return out;
	}
	function rowAt(obj, cols, worldX) {
		if (!cols.large) return obj.y + DEPTH_TILE_CENTER_ROW;
		const first = (obj.x + cols.firstDx) * TILE;
		const c = Math.min(cols.frontDy.length - 1, Math.max(0, Math.floor((worldX - first) / TILE)));   // clamped, as occluder_column_row
		return obj.y + cols.frontDy[c] + DEPTH_TILE_CENTER_ROW;
	}

	const S = {};   // the current area
	// area: { map, x0, y0, w, h (tiles), cells (tile ids, row major), objects (the client's draw order) }.
	// groundPx: the area's ground, RGBA per px. frames: display id -> its frame's RGBA pixels (null = no art).
	// opts.decals: "object" (client rule: they stamp and sort like any object) or "ground" (drawn flat, never occlude).
	// opts.stampRect (area px, exclusive): only these pixels are stamped - a chunk bake reads the stamp only near its core.
	function setArea(area, groundPx, frames, opts) {
		const W = area.w * TILE, H = area.h * TILE;
		for (const k of Object.keys(S)) delete S[k];
		Object.assign(S, { area, W, H, x0: area.x0 * TILE, y0: area.y0 * TILE, seed: mapSeed(area.map) });
		S.groundPx = groundPx;
		S.depth = new Float32Array(W * H).fill(NO_OCCLUDER);
		S.cover = new Int16Array(W * H).fill(-1);
		S.decalCover = new Uint8Array(W * H);
		S.blockedTile = new Uint8Array(area.w * area.h);
		S.objects = [];
		const R = opts.stampRect || { x0: 0, y0: 0, x1: W, y1: H };
		const flatDecals = opts.decals === "ground";
		const order = area.objects.map((o, i) => i);
		if (flatDecals) order.sort((a, b) => (area.objects[b].category === DECAL_CATEGORY) - (area.objects[a].category === DECAL_CATEGORY) || a - b);
		for (const i of order) {
			const obj = area.objects[i];
			const cols = depthColumns(obj);
			S.objects.push({ obj, cols });
			// the footprint: no roots on a tile the object stands on (no authored entry = its anchor tile)
			const fp = obj.footprint == null ? [[0, 0]] : obj.footprint;
			for (const [dx, dy] of fp) {
				const tx = obj.x + dx - area.x0, ty = obj.y + dy - area.y0;
				if (tx >= 0 && ty >= 0 && tx < area.w && ty < area.h) S.blockedTile[ty * area.w + tx] = 1;
			}
			const px = frames[obj.d];
			if (!px) continue;
			const left = (obj.x - area.x0) * TILE + obj.frame.pivot_x, top = (obj.y - area.y0) * TILE + obj.frame.pivot_y;
			const fw = obj.frame.w, fh = obj.frame.h;
			const isDecal = obj.category === DECAL_CATEGORY;
			for (let y = 0; y < fh; y++) {
				const ay = top + y;
				if (ay < R.y0 || ay >= R.y1) continue;
				for (let x = 0; x < fw; x++) {
					const ax = left + x;
					if (ax < R.x0 || ax >= R.x1 || px[(y * fw + x) * 4 + 3] < STAMP_ALPHA_MIN) continue;
					const p = ay * W + ax;
					if (isDecal) S.decalCover[p] = 1;
					if (isDecal && flatDecals) continue;
					S.depth[p] = rowAt(obj, cols, S.x0 + ax);   // back to front: the pixel keeps the visible row
					S.cover[p] = S.objects.length - 1;
				}
			}
		}
		S.mask = new Uint8Array(W * H);
		S.dense = new Uint8Array(W * H);   // the painted Dense layer (only where the pixel is also grass)
		S.interior = new Float32Array(W * H);
		S.cells = new Array(area.w * area.h).fill(null);
		S.dirtyCells = new Set();
	}
	// maskOf(tileId) -> { mask: Uint8Array(1024), source: 1 painted | 2 suggested } or null
	function writeCells(cellList, maskOf) {
		const { area, W } = S;
		for (const ci of cellList) {
			const tx = ci % area.w, ty = (ci / area.w) | 0, entry = maskOf(area.cells[ci]);
			for (let y = 0; y < TILE; y++) {
				const row = (ty * TILE + y) * W + tx * TILE;
				for (let x = 0; x < TILE; x++) {
					const v = entry ? entry.mask[y * TILE + x] : 0;   // 0 bare, 1 grass, 2 grass + Dense
					S.mask[row + x] = v ? entry.source : 0;
					S.dense[row + x] = v === 2 ? 1 : 0;
				}
			}
		}
	}
	function blurInterior() {
		const { W, H, mask } = S;
		let a = new Float32Array(W * H);
		for (let i = 0; i < mask.length; i++) a[i] = mask[i] ? 1 : 0;
		for (let pass = 0; pass < 2; pass++) a = boxBlur(a, W, H, EDGE_BLUR_RADIUS);
		S.interior = a;
	}
	// two box passes of EDGE_BLUR_RADIUS: a pixel's edge value reads the mask this far round it (clamped at the area's edge)
	const BLUR_REACH = 2 * EDGE_BLUR_RADIUS;
	function setMasks(maskOf) {
		const all = S.area.cells.map((t, i) => i);
		writeCells(all, maskOf);
		blurInterior();
		for (const ci of all) S.dirtyCells.add(ci);
	}

	// a separable box blur with edge clamping. The vertical pass walks rows with one running sum per column (cache
	// friendly); each column's sum sees the same values in the same order as a column walk, so the result is the same.
	function boxBlur(src, W, H, r) {
		const tmp = new Float32Array(W * H), out = new Float32Array(W * H), n = 2 * r + 1;
		for (let y = 0; y < H; y++) {
			const row = y * W;
			let acc = 0;
			for (let x = -r; x <= r; x++) acc += src[row + (x < 0 ? 0 : x > W - 1 ? W - 1 : x)];
			for (let x = 0; x < W; x++) {
				tmp[row + x] = acc / n;
				const a = x + r + 1, b = x - r;
				acc += src[row + (a > W - 1 ? W - 1 : a)] - src[row + (b < 0 ? 0 : b)];
			}
		}
		const acc = new Float64Array(W);
		for (let y = -r; y <= r; y++) { const row = (y < 0 ? 0 : y > H - 1 ? H - 1 : y) * W; for (let x = 0; x < W; x++) acc[x] += tmp[row + x]; }
		for (let y = 0; y < H; y++) {
			const row = y * W, a = y + r + 1, b = y - r, ra = (a > H - 1 ? H - 1 : a) * W, rb = (b < 0 ? 0 : b) * W;
			for (let x = 0; x < W; x++) { out[row + x] = acc[x] / n; acc[x] += tmp[ra + x] - tmp[rb + x]; }
		}
		return out;
	}

	// ---- bake: the roots, per tile cell ----------------------------------------------------------------
	// Grass grows in TUFTS. Tuft sites sit on a jittered world-space grid pass.spacing px apart; a site belongs to the
	// tile cell holding its centre. pass.density (the 0-100 "Grass density" setting) keeps a site where the site's
	// fixed hash is below the threshold, so lowering it removes whole tufts and never reshuffles the ones that stay.
	// The patchiness field drives placement (dense patches keep more sites) and tuft size (dense patches grow fuller
	// tufts); the gaps between tufts show bare ground.
	// Passes (user, 2026-10-23): look.passes is a list of parameter blocks (normal, high density, ...). Each pass bakes
	// its own tufts with its own density, tufts, heights, sway, flicker and patchiness field (its seed offset), and may
	// grow only on the painted Dense layer. All passes land in the same per-cell blade list, so they draw together in
	// one depth-tested pass: the cost follows the total blade count, not the number of passes.
	function rootAllowed(x, y, opts, dense) {
		const { W, H, area } = S;
		if (x < 0 || y < 0 || x >= W || y >= H) return false;
		const p = y * W + x;
		if (dense && !S.dense[p]) return false;
		if (!S.mask[p] || S.blockedTile[((y / TILE) | 0) * area.w + ((x / TILE) | 0)]) return false;
		if (opts.decalsBlockRoots && S.decalCover[p]) return false;
		// ground hidden under an object's art (steps, porches) grows nothing: a blade rooted there would stand in front of
		// the art it is under. Tree canopies are exempt (user, 2026-10-23): the depth test already hides what is behind.
		const c = S.cover[p];
		if (opts.rootsUnderArt === false && c >= 0 && S.objects[c].obj.category !== TREE_CATEGORY) return false;
		return true;
	}
	const PASS_SALT = 100;   // each pass's seed shifts every hash salt, so two passes never share tuft sites

	// ---- clumps: rounded mounds of grass (user, 2026-10-23: "clump together with a more circular dome shape") ----
	const CLUMP_FLATTEN = 0.75;        // a mound's footprint is squashed in y, like the tufts (the ground's slant)
	const CLUMP_RADIUS_SPREAD = 1.6;   // clump_variance 1 gives radii from 0.2x to 1.8x the mean
	const CLUMP_CELL_FAR = 2.4, CLUMP_CELL_NEAR = 1.0;   // centre spacing in radii: merge 0 = apart, 1 = overlapping
	const DOME_LEAN_PX = 3;            // dome_lean 1: a rim blade leans this far outward
	const DENSE_FORCED_DOME = 0.9;     // "Dense overrides bald": painted Dense is at least this far up a dome
	// dome(t): t = 0 at the centre .. 1 at the rim. shape 0 = flat-topped, 0.5 = smooth cosine, 1 = a pointed cone
	function domeProfile(t, shape) {
		if (t >= 1) return 0;
		const cosine = 0.5 * (1 + Math.cos(Math.PI * t)), flat = 1 - Math.pow(t, 6), cone = 1 - t;
		return shape < 0.5 ? flat + (cosine - flat) * (shape / 0.5) : cosine + (cone - cosine) * ((shape - 0.5) / 0.5);
	}
	// the highest dome over this world point (overlapping mounds merge), and that mound's centre and radius
	function clumpAtPoint(wx, wy, pass, seed) {
		const r0 = Math.max(2, pass.clump_radius), cell = r0 * (CLUMP_CELL_FAR - (CLUMP_CELL_FAR - CLUMP_CELL_NEAR) * pass.clump_merge);
		const rMax = r0 * (1 + pass.clump_variance * CLUMP_RADIUS_SPREAD / 2), reach = Math.ceil(rMax / cell);
		const gx = Math.floor(wx / cell), gy = Math.floor(wy / (cell * CLUMP_FLATTEN));
		let best = { v: 0, cx: wx, cy: wy, r: r0 };
		for (let dy = -reach; dy <= reach; dy++) for (let dx = -reach; dx <= reach; dx++) {
			const cx = gx + dx, cy = gy + dy;
			const px = (cx + hash(cx, cy, seed + 31)) * cell, py = (cy + hash(cx, cy, seed + 32)) * cell * CLUMP_FLATTEN;
			const r = r0 * (1 + pass.clump_variance * (hash(cx, cy, seed + 33) - 0.5) * CLUMP_RADIUS_SPREAD);
			const d = Math.hypot(wx - px, (wy - py) / CLUMP_FLATTEN);
			const v = domeProfile(d / r, pass.dome_shape);
			if (v > best.v) best = { v, cx: px, cy: py, r };
		}
		return best;
	}
	// ---- bald spots: a smooth world-space field; bald_coverage is the share of ground below its threshold ------
	const BALD_SAMPLES = 2048, BALD_EDGE_MIN = 0.01, BALD_EDGE_SOFT = 0.12, STRAY_BAND = 0.15, STRAY_SHARE = 0.35;
	// two octaves on rotated axes (about 37 and -53 degrees), so no edge lines up with the tile grid
	const ROT_C = 0.8, ROT_S = 0.6;
	function baldNoise(wx, wy, size, seed) {
		const ax = (wx * ROT_C - wy * ROT_S) / size, ay = (wx * ROT_S + wy * ROT_C) / size;
		const bx = (wx * ROT_S + wy * ROT_C) * 2.3 / size, by = (-wx * ROT_C + wy * ROT_S) * 2.3 / size;
		return 0.65 * valueNoise(ax, ay, seed) + 0.35 * valueNoise(bx, by, seed + 5);
	}
	function baldThreshold(coverage, size, seed) {
		// the noise's own quantile, measured once per field, so 0.3 really leaves about 30 % of the ground bald
		const key = size + "|" + seed;
		S.baldQ = S.baldQ || new Map();
		let sorted = S.baldQ.get(key);
		if (!sorted) {
			sorted = new Float32Array(BALD_SAMPLES);
			for (let i = 0; i < BALD_SAMPLES; i++) sorted[i] = baldNoise(hash(i, 1, seed) * NOISE_PERIOD * size, hash(i, 2, seed) * NOISE_PERIOD * size, size, seed);
			sorted.sort(); S.baldQ.set(key, sorted);
		}
		return sorted[Math.min(BALD_SAMPLES - 1, Math.floor(coverage * BALD_SAMPLES))];
	}
	// ---- connected bald (HB-0816): patches grow from seeds THROUGH the grass mask, so one stops where the mask breaks
	// (a cliff edge, a path, a building) and never jumps to another grass region. u(p) = min over seeds of
	// (geodesic distance seed -> p through passable pixels) - the seed's radius; a pixel is bald where u < its wobble.
	// That additive form is exact with ONE multi-source Dijkstra, and a pixel's value only needs the mask within
	// connectedReach(pass) of it: a client chunk computes it from its own mask region plus that halo.
	const BALD_RADIUS_SHARE = 0.4;                      // a patch's mean radius as a share of bald_size (the noise mode's blob scale)
	const BALD_RADIUS_LOW = 0.5, BALD_RADIUS_SPAN = 1.0; // per-patch radius 0.5x .. 1.5x the mean
	const BALD_RADIUS_SQ_MEAN = 1.0833;                 // E[(0.5 + u)^2]: the mean patch area in mean-radius units
	const BALD_WOBBLE = 0.8;                            // the edge wanders up to +-0.8 mean radii (no octagon or circle reads)
	const BALD_WOBBLE_SIZE = 0.35;                      // its noise scale as a share of bald_size
	const BALD_EDGE_MIN_R = 0.04, BALD_EDGE_SOFT_R = 0.35;   // soft-edge half width in mean radii: softness 0 .. 1
	const BALD_STRAY_R = 0.3;                           // stray blades fade in over this many mean radii inside the edge
	const BALD_SEED_MIN_PX = 4;                         // the seed grid never gets finer than this
	const SALT_SEED_X = 71, SALT_SEED_Y = 72, SALT_SEED_KEEP = 73, SALT_SEED_RADIUS = 74, SALT_WOBBLE = 75;
	const STEP_X = 1, STEP_Y = 1 / CLUMP_FLATTEN, STEP_XY = Math.hypot(STEP_X, STEP_Y);   // the ground's slant, as the mounds
	const NEIGHBOURS = [[1, 0, STEP_X], [-1, 0, STEP_X], [0, 1, STEP_Y], [0, -1, STEP_Y],
		[1, 1, STEP_XY], [-1, 1, STEP_XY], [1, -1, STEP_XY], [-1, -1, STEP_XY]];
	function connectedShape(pass) {
		const r = Math.max(1, pass.bald_size * BALD_RADIUS_SHARE);
		const edge = r * (BALD_EDGE_MIN_R + pass.bald_edge_softness * BALD_EDGE_SOFT_R), wobble = r * BALD_WOBBLE;
		// Poisson coverage: seeds per px so that 1 - exp(-density * mean patch area) = bald_coverage (open grass)
		const want = -Math.log(1 - Math.min(pass.bald_coverage, 1 - 1e-9)) / (Math.PI * CLUMP_FLATTEN * r * r * BALD_RADIUS_SQ_MEAN);
		const cell = Math.max(BALD_SEED_MIN_PX, Math.min(r, Math.sqrt(1 / want)));   // one candidate seed per grid cell
		const keep = Math.min(1, want * cell * cell);
		// u never needs a label beyond `bound`: past it the pixel is full grass whatever its wobble
		return { r, edge, wobble, cell, keep, bound: wobble + edge, reach: r * (BALD_RADIUS_LOW + BALD_RADIUS_SPAN) + wobble + edge };
	}
	// px of mask a client chunk needs around itself (x; y needs reach * CLUMP_FLATTEN): 0 for the noise mode
	function connectedReach(pass) { return pass.bald_mode === "connected" && pass.bald_coverage > 0 && pass.bald_coverage < 1 ? Math.ceil(connectedShape(pass).reach) : 0; }
	// F.connRect: the area px rect to rebuild ({x0, y0, x1, y1}, exclusive), null = the whole area. The Dijkstra runs over
	// that rect grown by the reach (every seed and path a pixel inside can depend on) and writes only inside it, so a
	// partial rebuild gives the same values as a whole one - the property a client chunk bake relies on.
	function buildConnected(F) {
		const { W, H, area } = S, pass = F.pass, seed = F.salt + 41, onDense = pass.mask === "dense";
		const R = F.connRect || { x0: 0, y0: 0, x1: W, y1: H };
		F.connDone = true; F.connRect = null;
		if (pass.bald_coverage >= 1) { F.grow.fill(0); F.near.fill(0); return; }   // as the noise mode: every pixel bald
		for (let y = R.y0; y < R.y1; y++) { F.grow.fill(1, y * W + R.x0, y * W + R.x1); F.near.fill(1, y * W + R.x0, y * W + R.x1); }
		const sh = connectedShape(pass), rx = Math.ceil(sh.reach), ry = Math.ceil(sh.reach * CLUMP_FLATTEN);
		// the window, in area px; label and the heap work in window px
		const wx0 = Math.max(0, R.x0 - rx), wy0 = Math.max(0, R.y0 - ry), wx1 = Math.min(W, R.x1 + rx), wy1 = Math.min(H, R.y1 + ry);
		const ww = wx1 - wx0, wh = wy1 - wy0, n = ww * wh;
		const open = (i) => {
			const x = wx0 + i % ww, y = wy0 + ((i / ww) | 0), p = y * W + x;
			return (onDense ? S.dense[p] : S.mask[p]) && !S.blockedTile[((y / TILE) | 0) * area.w + ((x / TILE) | 0)];
		};
		const label = new Float64Array(n).fill(Infinity);
		// a binary min-heap of (label, pixel); stale entries are skipped when popped
		let hk = new Float64Array(1024), hv = new Int32Array(1024), hn = 0;
		const push = (k, v) => {
			if (hn === hk.length) { const k2 = new Float64Array(hn * 2), v2 = new Int32Array(hn * 2); k2.set(hk); v2.set(hv); hk = k2; hv = v2; }
			let i = hn++;
			while (i > 0) { const up = (i - 1) >> 1; if (hk[up] <= k) break; hk[i] = hk[up]; hv[i] = hv[up]; i = up; }
			hk[i] = k; hv[i] = v;
		};
		const pop = () => {
			const v = hv[0], k = hk[--hn], kv = hv[hn];
			let i = 0;
			for (;;) {
				let c = 2 * i + 1;
				if (c >= hn) break;
				if (c + 1 < hn && hk[c + 1] < hk[c]) c++;
				if (hk[c] >= k) break;
				hk[i] = hk[c]; hv[i] = hv[c]; i = c;
			}
			hk[i] = k; hv[i] = kv;
			return v;
		};
		// seeds: one candidate per world grid cell, kept by its hash; a seed off the mask grows nothing
		const gx0 = Math.floor((S.x0 + wx0) / sh.cell), gx1 = Math.floor((S.x0 + wx1 - 1) / sh.cell);
		const gy0 = Math.floor((S.y0 + wy0) / sh.cell), gy1 = Math.floor((S.y0 + wy1 - 1) / sh.cell);
		for (let gy = gy0; gy <= gy1; gy++) for (let gx = gx0; gx <= gx1; gx++) {
			if (hash(gx, gy, seed + SALT_SEED_KEEP) >= sh.keep) continue;
			const lx = Math.floor((gx + hash(gx, gy, seed + SALT_SEED_X)) * sh.cell) - S.x0 - wx0;
			const ly = Math.floor((gy + hash(gx, gy, seed + SALT_SEED_Y)) * sh.cell) - S.y0 - wy0;
			if (lx < 0 || ly < 0 || lx >= ww || ly >= wh) continue;
			const i = ly * ww + lx;
			if (!open(i)) continue;
			const u = -sh.r * (BALD_RADIUS_LOW + BALD_RADIUS_SPAN * hash(gx, gy, seed + SALT_SEED_RADIUS));
			if (u < label[i]) { label[i] = u; push(u, i); }
		}
		// one multi-source Dijkstra: label = min over seeds of (distance - radius), never past bound
		while (hn) {
			const k = hk[0], i = pop();
			if (k > label[i]) continue;
			const x = i % ww, y = (i / ww) | 0;
			for (const [dx, dy, cost] of NEIGHBOURS) {
				const nx = x + dx, ny = y + dy;
				if (nx < 0 || ny < 0 || nx >= ww || ny >= wh) continue;
				const q = ny * ww + nx, nk = k + cost;
				if (nk > sh.bound || nk >= label[q] || !open(q)) continue;
				label[q] = nk; push(nk, q);
			}
		}
		for (let y = R.y0; y < R.y1; y++) for (let x = R.x0; x < R.x1; x++) {
			const l = label[(y - wy0) * ww + x - wx0];
			if (l === Infinity) continue;
			const p = y * W + x;
			const u = l - sh.wobble * (2 * baldNoise(S.x0 + x, S.y0 + y, pass.bald_size * BALD_WOBBLE_SIZE, seed + SALT_WOBBLE) - 1);
			const t = Math.min(1, Math.max(0, (u + sh.edge) / (2 * sh.edge)));
			F.grow[p] = t * t * (3 - 2 * t);
			F.near[p] = u < 0 ? Math.max(0, 1 + u / (sh.r * BALD_STRAY_R)) : 1;
		}
	}
	// ---- the field cache: mound and noise-bald values never depend on the mask, so a pass's fields are computed lazily, one
	// tile cell at a time, where they are read. Same functions, same numbers. Connected bald does depend on the mask: it is
	// built on first use over S.connRect (null = the whole area), after the masks are set.
	const FIELD_CACHE_MAX = 3;   // up to 40 MB each for a 35 x 35 area with clumps and bald on
	const NO_FIELD = { v: null, lx: null, grow: null, near: null };   // a pass with no mounds and no bald ground
	function fieldOf(pass) {
		if (!pass.clumps && !(pass.bald_coverage > 0)) return NO_FIELD;
		const salt = S.seed + Math.round(pass.seed || 0) * PASS_SALT;
		const noiseKey = [salt, !!pass.clumps, pass.clump_radius, pass.clump_variance, pass.clump_merge, pass.dome_shape,
			pass.bald_coverage, pass.bald_size, pass.bald_edge_softness].join("|");
		const conn = pass.bald_mode === "connected" && pass.bald_coverage > 0;
		const key = conn ? noiseKey + "|connected|" + pass.mask : noiseKey;   // the noise key is unchanged
		S.fields = S.fields || new Map();
		let F = S.fields.get(key);
		if (!F) {
			const n = S.W * S.H, bald = pass.bald_coverage > 0;
			// Float64: the same doubles the direct calls return, so a cached value never flips a threshold
			// conn: the bald half depends on the mask, so it is built in one go (buildConnected) over S.connRect
			F = { pass, salt, conn, connDone: false, connRect: S.connRect || null, ready: new Uint8Array(S.area.w * S.area.h), v: pass.clumps ? new Float64Array(n) : null,
				lx: pass.clumps ? new Float64Array(n) : null, grow: bald ? new Float64Array(n) : null, near: bald ? new Float64Array(n) : null };
			if (S.fields.size >= FIELD_CACHE_MAX) S.fields.delete(S.fields.keys().next().value);
			S.fields.set(key, F);
		}
		return F;
	}
	// the field index of area pixel (x, y), filling its tile cell first if needed
	function fieldAt(F, x, y) {
		const { W, area } = S, ci = ((y / TILE) | 0) * area.w + ((x / TILE) | 0);
		if (!F.ready[ci]) {
			const tx = ci % area.w, ty = (ci / area.w) | 0;
			for (let yy = ty * TILE; yy < (ty + 1) * TILE; yy++) for (let xx = tx * TILE; xx < (tx + 1) * TILE; xx++) {
				const p = yy * W + xx, wx = S.x0 + xx, wy = S.y0 + yy;
				if (F.v) {
					const m = clumpAtPoint(wx, wy, F.pass, F.salt);
					const dx = wx - m.cx, d = Math.hypot(dx, (wy - m.cy) / CLUMP_FLATTEN) || 1;
					F.v[p] = m.v; F.lx[p] = (dx / d) * Math.min(1, d / m.r);
				}
				if (F.grow && !F.conn) { const b = baldAt(wx, wy, F.pass, F.salt + 41); F.grow[p] = b.grow; F.near[p] = b.near; }
			}
			F.ready[ci] = 1;
		}
		if (F.conn && !F.connDone) buildConnected(F);
		return y * W + x;
	}
	// 1 = grass, 0 = bald, with a soft edge; near = how close a bald point is to the edge (for the stray blades)
	function baldAt(wx, wy, pass, seed) {
		if (!(pass.bald_coverage > 0)) return { grow: 1, near: 0 };
		const q = pass.bald_coverage >= 1 ? Infinity : baldThreshold(pass.bald_coverage, pass.bald_size, seed);
		const n = baldNoise(wx, wy, pass.bald_size, seed), w = BALD_EDGE_MIN + pass.bald_edge_softness * BALD_EDGE_SOFT;
		const t = Math.min(1, Math.max(0, (n - (q - w)) / (2 * w)));
		return { grow: t * t * (3 - 2 * t), near: n < q ? Math.max(0, 1 - (q - n) / STRAY_BAND) : 1 };
	}
	// Density and heights act in place (no rebake): every candidate blade is baked at full density with its own stable
	// threshold, and a frame decides which are shown (the live pass density) and how tall (the live height_min / height_max).
	const NEVER = 2;   // a threshold above any density (1)
	const PASS_IDS = new Map();
	function passId(name) { if (!PASS_IDS.has(name)) PASS_IDS.set(name, PASS_IDS.size); return PASS_IDS.get(name); }
	// the page's ids, sent with every chunk job: a worker must number the passes as the page that draws them does
	function passIds(look) { return look.passes.map(p => [p.name, passId(p.name)]); }
	function bakePass(B, ci, pass, look, opts) {
		const { W, area, interior } = S;
		const tx = ci % area.w, ty = (ci / area.w) | 0;
		const lift = (v, e) => 1 - e + e * v;
		const salt = Math.round(pass.seed || 0) * PASS_SALT, onDense = pass.mask === "dense";
		const pid = passId(pass.name), strength = pass.noise === false ? 0 : pass.patchiness, size = pass.patch_size;
		const sp = Math.max(2, pass.spacing), tuftMax = Math.max(1, Math.round(pass.tuft_size));
		const flick = pass.flicker * FLICKER_SHARE, F = fieldOf(pass);
		const V = Object.assign({}, NO_VARIATION, look.variation), meadowOn = V.meadow_height > 0 || V.meadow_fullness > 0;
		const cx0 = tx * TILE, cy0 = ty * TILE;
		const gx0 = Math.floor((S.x0 + cx0) / sp) - 1, gx1 = Math.floor((S.x0 + cx0 + TILE) / sp) + 1;
		const gy0 = Math.floor((S.y0 + cy0) / sp) - 1, gy1 = Math.floor((S.y0 + cy0 + TILE) / sp) + 1;
		for (let gy = gy0; gy <= gy1; gy++) for (let gx = gx0; gx <= gx1; gx++) {
			const wcx = Math.floor(gx * sp + hash(gx, gy, salt + 11) * sp), wcy = Math.floor(gy * sp + hash(gx, gy, salt + 12) * sp);
			const lx = wcx - S.x0, ly = wcy - S.y0;
			if (lx < cx0 || lx >= cx0 + TILE || ly < cy0 || ly >= cy0 + TILE) continue;   // another cell's tuft
			const p = ly * W + lx;
			if (!S.mask[p] || (onDense && !S.dense[p])) continue;
			const edge = Math.min(1, interior[p] * 1.6);
			const clump = strength > 0 ? clumpAt(wcx, wcy, size, S.seed + salt) : 1;
			// bald spots cut the ground; painted Dense can override them and force a mound on (a lush patch)
			const forced = pass.dense_overrides_bald && S.dense[p] === 1;
			const fp = F.v || F.grow ? fieldAt(F, lx, ly) : p;
			const bald = forced || !F.grow ? { grow: 1, near: 0 } : { grow: F.grow[fp], near: F.near[fp] };
			const mound = F.v ? { v: F.v[fp] } : null;
			if (mound && forced) mound.v = Math.max(mound.v, DENSE_FORCED_DOME);
			const meadow = meadowOn ? meadowAt(wcx, wcy, Math.max(1, V.meadow_size), S.seed + MEADOW_SALT) : 0;
			const K = (1 - strength + strength * clump * CLUMP_GAIN) * lift(edge, look.edge_fade) * bald.grow * (mound ? (mound.v > 0 ? 1 : 0) : 1)
				* Math.max(0, 1 + V.meadow_fullness * meadow);   // variation: a sparse meadow area keeps fewer sites
			// the site's own threshold: a tuft shows at density d iff d > dt (the test hash < d * K); a stray shows iff d <= dt
			const dt = K > 0 ? hash(gx, gy, salt + 13) / K : NEVER;
			{
				// a stray: one or two short blades on bald ground, densest near its edge
				if (bald.grow < 1 && hash(gx, gy, salt + 51) < pass.stray_blades * STRAY_SHARE * bald.near) {
					const n = 1 + (hash(gx, gy, salt + 52) < 0.4 ? 1 : 0);
					for (let k = 0; k < n; k++) {
						const x = lx + k, y = ly;
						if (!rootAllowed(x, y, opts, onDense)) continue;
						const fk = hash(x + S.x0, y + S.y0, salt + 27);
						B.push({ x, y, pid, vmin: -1, vmax: dt, ha: 1, hb: 0, hc: 2 * hash(gx + k, gy, salt + 53),
							lean: (hash(x + S.x0, y + S.y0, salt + 24) - 0.5) * LEAN_JITTER * 2, ph: hash(gx, gy, salt + 16) * Math.PI * 2,
							sw: pass.sway * 0.8, gm: 1, fk: fk < flick ? fk : -1 });
					}
				}
				}
			if (dt >= 1) continue;   // not kept even at full density
			// a fuller tuft in a dense patch, a thin one at the edge
			const fullness = (1 - strength + strength * (0.45 + 0.75 * clump)) * lift(edge, look.edge_fade);
			// variation: lone blades beside big clumps (tuft_variance) and fuller tufts in a full meadow area; all 1 when off
			const lone = hash(gx, gy, salt + 61) < V.tuft_variance * LONE_SHARE;
			const big = 1 + V.tuft_variance * BIG_GAIN * Math.pow(hash(gx, gy, salt + 62), 2);
			const grow = Math.max(0, 1 + V.meadow_fullness * MEADOW_COUNT_GAIN * meadow);
			const countMax = Math.max(1, Math.round(tuftMax * (1 + V.tuft_variance * BIG_GAIN)));
			const count = lone ? 1 : Math.max(1, Math.min(countMax, Math.round(tuftMax * fullness * (0.6 + 0.6 * hash(gx, gy, salt + 14)) * grow * big)));
			const radius = Math.min(MAX_TUFT_RADIUS, Math.min(sp * 0.4 * big, 0.8 + Math.sqrt(count) * 0.75));
			// variation: a skewed tuft height (most short, a few tall) and the meadow's tall / short areas
			const tuftHeight = (1 - V.height_skew * SKEW_SHORTEN * (1 - Math.pow(hash(gx, gy, salt + 63), SKEW_POW)))
				* Math.max(0, 1 + V.meadow_height * MEADOW_HEIGHT_GAIN * meadow);
			const Q = (1 - strength + strength * (TUFT_HEIGHT_LOW + (TUFT_HEIGHT_HIGH - TUFT_HEIGHT_LOW) * clump)) * lift(Math.min(1, edge * 0.9 + 0.1), look.edge_fade);
			const u15 = hash(gx, gy, salt + 15);
			const tuft = { ph: hash(gx, gy, salt + 16) * Math.PI * 2, amp: TUFT_AMP_LOW + (TUFT_AMP_HIGH - TUFT_AMP_LOW) * hash(gx, gy, salt + 17),
				lean: (hash(gx, gy, salt + 18) - 0.5) * TUFT_LEAN, gust: 0.6 + 0.8 * hash(gx, gy, salt + 19) };
			for (let k = 0; k < count; k++) {
				const a = hash(gx * 31 + k, gy, salt + 21) * Math.PI * 2, r = radius * Math.sqrt(hash(gx, gy * 31 + k, salt + 22));
				const ox = Math.cos(a) * r, oy = Math.sin(a) * r * TUFT_FLATTEN;
				const x = lx + Math.round(ox), y = ly + Math.round(oy);
				if (!rootAllowed(x, y, opts, onDense)) continue;
				const rim = radius > 0 ? r / radius : 0, jitter = 0.7 + 0.45 * hash(x + S.x0, y + S.y0, salt + 23);
				let ha = 0, hb = 0, domeLean = 0;   // blade height = round(height_min * ha + height_max * hb + hc), per frame
				if (mound) {
					// the mound's dome at this blade's own root: tallest at the centre, short at the rim
					const bp = fieldAt(F, x, y);
					const v = forced ? Math.max(F.v[bp], DENSE_FORCED_DOME) : F.v[bp];
					if (v <= 0) continue;
					hb = v * (0.85 + 0.25 * hash(x + S.x0, y + S.y0, salt + 23));
					domeLean = F.lx[bp] * pass.dome_lean * DOME_LEAN_PX;   // outward from the centre
				} else {
					const m = Q * (1 + TUFT_CENTRE_TALL * (1 - rim)) * jitter;
					ha = m * (1 - u15); hb = m * u15;
				}
				const bladeHeight = tuftHeight * (1 + V.blade_spread * SPREAD_GAIN * (hash(gx * 31 + k, gy * 31 + k, salt + 64) * 2 - 1));
				ha *= bladeHeight; hb *= bladeHeight;   // exactly 1 with every variation swing at 0
				const fan = radius > 0 ? (ox / radius) * pass.fan * FAN_PX : 0;   // blades splay outward from the tuft's centre
				const fk = hash(x + S.x0, y + S.y0, salt + 27);
				B.push({ x, y, pid, vmin: dt, vmax: NEVER, ha, hb, hc: 0, lean: tuft.lean + fan + domeLean + (hash(x + S.x0, y + S.y0, salt + 24) - 0.5) * LEAN_JITTER,
					ph: tuft.ph + (hash(k, gx, salt + 25) - 0.5) * 0.6, sw: pass.sway * tuft.amp * (0.85 + 0.3 * hash(k, gy, salt + 26)),
					gm: tuft.gust, fk: fk < flick ? fk : -1 });
			}
		}
	}
	function bakeCell(ci, look, opts) {
		const { W, groundPx } = S;
		if (S.blockedTile[ci]) { S.cells[ci] = null; return 0; }
		const B = [];   // one record per blade, every pass together
		for (const pass of look.passes || []) bakePass(B, ci, pass, look, opts);
		const n = B.length;
		if (!n) { S.cells[ci] = null; return 0; }
		B.sort((a, b) => a.y - b.y || a.x - b.x);   // back to front inside the cell: a nearer blade overwrites a farther one
		const R = { n, x: new Int16Array(n), y: new Int16Array(n), pid: new Uint8Array(n), vmin: new Float32Array(n), vmax: new Float32Array(n), ha: new Float32Array(n), hb: new Float32Array(n), hc: new Float32Array(n), lean: new Float32Array(n),
			ph: new Float32Array(n), sw: new Float32Array(n), gm: new Float32Array(n), fk: new Float32Array(n),
			row: new Float32Array(n), shade: new Float32Array(n), wave: new Float32Array(n), gust: new Float32Array(n),
			base: new Uint32Array(n) };
		for (let i = 0; i < n; i++) {
			const b = B[i], x = b.x, y = b.y, wx = S.x0 + x, wy = S.y0 + y, q = (y * W + x) * 4;
			R.x[i] = x; R.y[i] = y; R.pid[i] = b.pid; R.vmin[i] = b.vmin; R.vmax[i] = b.vmax; R.ha[i] = b.ha; R.hb[i] = b.hb; R.hc[i] = b.hc; R.lean[i] = b.lean; R.ph[i] = b.ph; R.sw[i] = b.sw; R.gm[i] = b.gm; R.fk[i] = b.fk;
			R.row[i] = (wy + 0.5) / TILE;      // the blade's own row: its root's world y, as a light's world_y / 32
			R.shade[i] = 1 + (hash(wx, wy, 5) - 0.5) * look.variance * 0.6;
			R.wave[i] = wx * WIND_WAVE_X + wy * WIND_WAVE_Y;
			R.gust[i] = wx * GUST_X + wy * GUST_Y;
			R.base[i] = groundPx[q] | (groundPx[q + 1] << 8) | (groundPx[q + 2] << 16);   // the root's OWN pixel: dry grass grows dry
		}
		S.cells[ci] = R;
		return n;
	}
	// every cell of the area (the whole-area bake: the reference a chunk bake is checked against)
	function bake(look, opts) {
		const t0 = performance.now();
		for (let ci = 0; ci < S.cells.length; ci++) bakeCell(ci, look, opts);
		S.dirtyCells.clear();
		let roots = 0;
		for (const R of S.cells) if (R) roots += R.n;
		return { roots, ms: performance.now() - t0 };
	}
	// bald ground reads as bare dirt only if the ground itself changes (the art under it is grass): a tint layer over
	// the ground, as a client ground-tint pass would draw it.
	// Mound shade darkens the ground by (1 - dome): gaps and rims go dark, mound tops stay lit, so a mound reads as a
	// dome even though its blades take the ground's own colour.
	const DIRT_RGB = [92, 72, 46], BALD_TINT_ALPHA = 0.8, MOUND_SHADE_ALPHA = 0.55;
	// the passes the layer reads, and whether it draws at all (sim.js draws it under the blades only then)
	function tintPasses(look) { return look.passes.filter(p => p.bald_coverage > 0 || p.clumps); }
	function tintLive(look) { return tintPasses(look).length > 0 && (look.bald_tint > 0 || look.mound_shade > 0); }
	// The layer splits in two (HB-0826): what the bake reads (a pixel's grow and dome, from the fields) and what the two
	// sliders do with them (tintPixel), so a chunk carries the first and the page redraws the tint live.
	const TINT_IN = { grow: 1, dome: -1 };
	// pixel p's grow and dome; grow NaN = the layer never draws here (bare, or under an object's art)
	function tintInputs(p, used, fields) {
		const W = S.W;
		TINT_IN.grow = NaN; TINT_IN.dome = -1;
		if (!S.mask[p] || S.cover[p] >= 0) return TINT_IN;   // ground only: never over an object's art
		let grow = 1, dome = -1;
		for (let k = 0; k < used.length; k++) {
			const pass = used[k];
			if (pass.mask === "dense" && !S.dense[p]) continue;
			const forced = pass.dense_overrides_bald && S.dense[p], F = fields[k], fp = fieldAt(F, p % W, (p / W) | 0);
			if (F.grow && !forced) grow = Math.min(grow, F.grow[fp]);
			if (F.v) dome = Math.max(dome, forced ? DENSE_FORCED_DOME : F.v[fp]);
		}
		TINT_IN.grow = grow; TINT_IN.dome = dome;
		return TINT_IN;
	}
	// one ground pixel p of the layer into d at byte q (dirt and shade composited: shade is black, so it only scales the
	// dirt's share)
	function groundPixel(p, used, look, d, q, fields) {
		const t = tintInputs(p, used, fields);
		tintPixel(t.grow, t.dome, look, d, q);
	}
	function tintPixel(grow, dome, look, d, q) {
		d[q] = d[q + 1] = d[q + 2] = d[q + 3] = 0;
		if (grow !== grow) return;   // NaN: not ground
		const dirt = look.bald_tint * BALD_TINT_ALPHA * (1 - grow);
		const shade = dome < 0 ? 0 : look.mound_shade * MOUND_SHADE_ALPHA * (1 - dome) * grow;
		const a = dirt + shade * (1 - dirt);
		if (a <= 0) return;
		const k = dirt / a;
		d[q] = Math.round(DIRT_RGB[0] * k); d[q + 1] = Math.round(DIRT_RGB[1] * k); d[q + 2] = Math.round(DIRT_RGB[2] * k);
		d[q + 3] = Math.round(255 * a);
	}
	// measurement only (HB-0816): one pass's whole bald field and where its patches may grow, plus the build time
	function baldField(pass) {
		const F = fieldOf(pass), t0 = performance.now();
		if (!F.grow) return null;
		for (let ty = 0; ty < S.area.h; ty++) for (let tx = 0; tx < S.area.w; tx++) fieldAt(F, tx * TILE, ty * TILE);
		const { W, area } = S, onDense = pass.mask === "dense", open = new Uint8Array(W * S.H);
		for (let p = 0; p < open.length; p++) open[p] = (onDense ? S.dense[p] : S.mask[p]) && !S.blockedTile[(((p / W) | 0) / TILE | 0) * area.w + ((p % W) / TILE | 0)] ? 1 : 0;
		return { W, H: S.H, grow: F.grow, open, ms: performance.now() - t0, reach: connectedReach(pass) };
	}
	// the layer's inputs over an area px rect (exclusive): { grow, dome } per pixel (Float64, the fields' own doubles);
	// null when no pass makes bald ground or mounds
	function tintRect(look, r) {
		const used = tintPasses(look);
		if (!used.length) return null;
		const fields = used.map(fieldOf), w = r.x1 - r.x0, n = w * (r.y1 - r.y0);
		const out = { grow: new Float64Array(n), dome: new Float64Array(n) };
		for (let y = r.y0; y < r.y1; y++) for (let x = r.x0; x < r.x1; x++) {
			const t = tintInputs(y * S.W + x, used, fields), o = (y - r.y0) * w + x - r.x0;
			out.grow[o] = t.grow; out.dome[o] = t.dome;
		}
		return out;
	}
	// the layer itself (RGBA) from tintRect's inputs at the look's live bald_tint and mound_shade; d: reused when it fits
	function tintFrom(tin, look, d) {
		const n = tin.grow.length;
		if (!d || d.length !== n * 4) d = new Uint8ClampedArray(n * 4);
		for (let o = 0; o < n; o++) tintPixel(tin.grow[o], tin.dome[o], look, d, o * 4);
		return d;
	}

	// ---- one client chunk (HB-0826) -------------------------------------------------------------------------------
	// A chunk is 8 x 8 tiles on the client's grid (grass_bake.h chunk_tiles). Its bake is today's area bake run over the
	// chunk grown by chunkMargin tiles, every value read inside the chunk then being the one a whole-area bake of any
	// region containing that margin computes:
	//   roots      sit up to MAX_TUFT_RADIUS px outside their cell, and their colour patch one px further (COLOUR_MARGIN_PX)
	//   edge blur  a site's edge value reads the mask BLUR_REACH px round it, unclamped once that far from the area's edge
	//   stamp      only object art over the chunk plus STAMP_MARGIN_PX is stamped (nothing reads the stamp further out)
	//   connected  a pixel's label reads seeds and paths within connectedReach (x; y * CLUMP_FLATTEN) of it
	const CHUNK_TILES = 8, CHUNK_PX = CHUNK_TILES * TILE;
	const COLOUR_MARGIN_PX = MAX_TUFT_RADIUS + 1, STAMP_MARGIN_PX = TILE;
	// tiles of margin a chunk bake needs round its core for this look (at least one: the blur and the tuft spill)
	function chunkMargin(look) {
		let reach = Math.max(BLUR_REACH, COLOUR_MARGIN_PX);
		for (const pass of look.passes || []) reach = Math.max(reach, COLOUR_MARGIN_PX + connectedReach(pass));
		return Math.max(1, Math.ceil(reach / TILE));
	}
	const grow = (r, m, W, H) => ({ x0: Math.max(0, r.x0 - m), y0: Math.max(0, r.y0 - m), x1: Math.min(W, r.x1 + m), y1: Math.min(H, r.y1 + m) });
	// job: { area (the chunk + margin, as setArea takes it), ground (its RGBA px), masks ([tile id, Uint8Array(1024) 0 / 1 / 2,
	// source]), look, opts { decals, decalsBlockRoots, rootsUnderArt }, core { tx, ty, w, h } (the chunk, area tiles) }.
	// frames: display id -> RGBA px. Returns the chunk in MAP px, every array transferable:
	//   blades   one array per field, the 64 cells' blades back to back (row-major cells), start[c] .. start[c + 1]
	//   depth    the occluder rows over the core (CHUNK_PX square; -1 = none, and outside a map-edge chunk's core)
	//   colour   { x0, y0, w, h, mask (bit 0-1 the mask source, bit 2 Dense), ground, tint (or null) } over the core plus
	//            COLOUR_MARGIN_PX: everything a blade's patch colour and the ground layer read
	const BLADE_FIELDS = { x: Int16Array, y: Int16Array, pid: Uint8Array, vmin: Float32Array, vmax: Float32Array, ha: Float32Array,
		hb: Float32Array, hc: Float32Array, lean: Float32Array, ph: Float32Array, sw: Float32Array, gm: Float32Array, fk: Float32Array,
		row: Float32Array, shade: Float32Array, wave: Float32Array, gust: Float32Array, base: Uint32Array };
	const DENSE_BIT = 4;
	function bakeChunk(job, frames) {
		const t0 = performance.now(), { area, core } = job;
		for (const [name, id] of job.passIds || []) PASS_IDS.set(name, id);
		const coreRect = { x0: core.tx * TILE, y0: core.ty * TILE, x1: (core.tx + core.w) * TILE, y1: (core.ty + core.h) * TILE };
		const W = area.w * TILE, H = area.h * TILE;
		setArea(area, job.ground, frames, { decals: job.opts.decals, stampRect: grow(coreRect, STAMP_MARGIN_PX, W, H) });
		const masks = new Map(job.masks.map(([id, mask, source]) => [id, { mask, source }]));
		setMasks(id => masks.get(id) || null);
		const colourRect = grow(coreRect, COLOUR_MARGIN_PX, W, H);
		S.connRect = colourRect;   // connected bald is read only there: its Dijkstra window is that plus the reach
		const cells = [];
		for (let ty = 0; ty < CHUNK_TILES; ty++) for (let tx = 0; tx < CHUNK_TILES; tx++) {
			if (tx >= core.w || ty >= core.h) { cells.push(null); continue; }
			const ci = (core.ty + ty) * area.w + core.tx + tx;
			bakeCell(ci, job.look, job.opts);
			cells.push(S.cells[ci]);
		}
		const start = new Uint32Array(cells.length + 1);
		for (let c = 0; c < cells.length; c++) start[c + 1] = start[c] + (cells[c] ? cells[c].n : 0);
		const total = start[cells.length], blades = {};
		for (const [k, T] of Object.entries(BLADE_FIELDS)) {
			const a = blades[k] = new T(total);
			cells.forEach((R, c) => { if (R) a.set(R[k], start[c]); });
		}
		for (let i = 0; i < total; i++) { blades.x[i] += S.x0; blades.y[i] += S.y0; }   // area px -> map px
		const depth = new Float32Array(CHUNK_PX * CHUNK_PX).fill(NO_OCCLUDER);
		for (let y = coreRect.y0; y < coreRect.y1; y++) depth.set(S.depth.subarray(y * W + coreRect.x0, y * W + coreRect.x1), (y - coreRect.y0) * CHUNK_PX);
		const cw = colourRect.x1 - colourRect.x0, ch = colourRect.y1 - colourRect.y0;
		const mask = new Uint8Array(cw * ch), ground = new Uint8ClampedArray(cw * ch * 4);
		for (let y = colourRect.y0; y < colourRect.y1; y++) for (let x = colourRect.x0; x < colourRect.x1; x++) {
			const p = y * W + x, o = (y - colourRect.y0) * cw + x - colourRect.x0;
			mask[o] = S.mask[p] | (S.dense[p] ? DENSE_BIT : 0);
			for (let k = 0; k < 4; k++) ground[o * 4 + k] = S.groundPx[p * 4 + k];
		}
		const tintIn = tintRect(job.look, colourRect);   // the page makes the tint from it at the live sliders (tintFrom)
		return { start, blades, depth, blades_n: total, ms: performance.now() - t0,
			colour: { x0: S.x0 + colourRect.x0, y0: S.y0 + colourRect.y0, w: cw, h: ch, mask, ground, tintIn } };
	}
	// the arrays bakeChunk returns, for a transfer list
	function chunkBuffers(out) {
		const list = [out.start.buffer, out.depth.buffer, out.colour.mask.buffer, out.colour.ground.buffer, ...Object.values(out.blades).map(a => a.buffer)];
		if (out.colour.tintIn) list.push(out.colour.tintIn.grow.buffer, out.colour.tintIn.dome.buffer);
		return list;
	}
	// what the drawing side shares with the bake
	const K = { TILE, NO_OCCLUDER, DEPTH_TILE_CENTER_ROW, SUN_FILL, MOON_FILL, NIGHT_AMOUNT, GUST_RATE, GUST_SHARPNESS, FLUTTER_RATE,
		FLUTTER_SHARE, FLICKER_SLOW, FLICKER_FAST, FLICKER_POW, FLICKER_PX, DECAL_CATEGORY, MAX_BLADE_PX, MIN_BLADE_CAP_PX, MAX_SWAY_PX, MAX_TUFT_RADIUS,
		CHUNK_TILES, CHUNK_PX, DENSE_BIT };
	return { K, S, setArea, setMasks, bake, bakeChunk, chunkBuffers, chunkMargin, tintRect, tintFrom, tintLive, depthColumns, baldField, fieldOf, fieldAt,
		passId, passIds, hash, clumpAt, mapSeed, connectedReach };
})();
if (typeof module !== "undefined") module.exports = GrassCore;   // the Node check
