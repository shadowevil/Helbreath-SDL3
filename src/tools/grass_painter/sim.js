"use strict";
// The blade-of-grass simulation (HB-0741). The stages split the way a client pass would:
//   setArea   - once per area: the ground, the objects drawn in the client's order, and the OCCLUDER ROW buffer
//               (each pixel holds the depth row of the front-most object drawn there; -1 = bare ground).
//   setMasks / updateTiles - the per-pixel grass mask from the per-tile-id masks (a stroke updates only its tile ids).
//   bake      - per TILE CELL: the blade roots (sampled from the mask, never on a footprint tile); a stroke rebakes only
//               the cells it touched, as a client chunk bake would.
//   frame     - every frame: sway each blade in the clip, write its pixels with a depth test, composite over the world.
//
// The depth rule mirrors the client (read only; cited in README.md):
//   draw order   band, tile_y, tile_x                          in_game_screen_world_draw.cpp:568-579
//   object row   tile_y + 0.5 (depth_tile_center_row)          in_game_screen_lighting.cpp:1021-1022, in_game_screen.h:999
//   large object per tile column: tile_y + front_dy[col] + 0.5 in_game_screen_occlusion.cpp:102-173, 212-224
//                front_dy = the front-most footprint tile in that column, else the nearest column's (tie: nearer front)
//   subject row  world_y / 32 (a light's own row)              in_game_screen_lighting.cpp:112-116
//   hidden when  the stamp's row is nearer (greater) than the subject's row
const GrassSim = (() => {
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
	const MAX_BLADE_PX = 12, MAX_SWAY_PX = 16;   // how far a blade can reach out of its cell: the clip is grown by this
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
	let VERSION = 0;   // bumped by every change to what a frame draws from: a still page can skip a redraw (HB-0824)

	function pixelsOf(img) {
		const c = document.createElement("canvas");
		c.width = img.naturalWidth; c.height = img.naturalHeight;
		const g = c.getContext("2d", { willReadFrequently: true });
		g.drawImage(img, 0, 0);
		return g.getImageData(0, 0, c.width, c.height).data;
	}

	// area: the /api/area answer. ground: its loaded <img>. frames: display id -> loaded <img>.
	// opts.decals: "object" (client rule: they stamp and sort like any object) or "ground" (drawn flat, never occlude).
	function setArea(area, ground, frames, opts) {
		const W = area.w * TILE, H = area.h * TILE;
		if (S.cells) for (const R of S.cells) glFree(R);
		VERSION++;
		for (const k of Object.keys(S)) delete S[k];
		Object.assign(S, { area, W, H, x0: area.x0 * TILE, y0: area.y0 * TILE, seed: mapSeed(area.map) });
		const gc = document.createElement("canvas");
		gc.width = W; gc.height = H;
		const g = gc.getContext("2d", { willReadFrequently: true });
		g.drawImage(ground, 0, 0);
		S.groundPx = g.getImageData(0, 0, W, H).data;
		S.depth = new Float32Array(W * H).fill(NO_OCCLUDER);
		S.cover = new Int16Array(W * H).fill(-1);
		S.decalCover = new Uint8Array(W * H);
		S.blockedTile = new Uint8Array(area.w * area.h);
		S.objects = [];
		const world = document.createElement("canvas");
		world.width = W; world.height = H;
		const wc = world.getContext("2d");
		wc.drawImage(ground, 0, 0);
		const flatDecals = opts.decals === "ground";
		const order = area.objects.map((o, i) => i);
		if (flatDecals) order.sort((a, b) => (area.objects[b].category === DECAL_CATEGORY) - (area.objects[a].category === DECAL_CATEGORY) || a - b);
		for (const i of order) {
			const obj = area.objects[i], img = frames[obj.d];
			const cols = depthColumns(obj);
			S.objects.push({ obj, cols });
			// the footprint: no roots on a tile the object stands on (no authored entry = its anchor tile)
			const fp = obj.footprint == null ? [[0, 0]] : obj.footprint;
			for (const [dx, dy] of fp) {
				const tx = obj.x + dx - area.x0, ty = obj.y + dy - area.y0;
				if (tx >= 0 && ty >= 0 && tx < area.w && ty < area.h) S.blockedTile[ty * area.w + tx] = 1;
			}
			if (!img) continue;
			const left = (obj.x - area.x0) * TILE + obj.frame.pivot_x, top = (obj.y - area.y0) * TILE + obj.frame.pivot_y;
			wc.drawImage(img, left, top);
			const px = pixelsOf(img), fw = obj.frame.w, fh = obj.frame.h;
			const isDecal = obj.category === DECAL_CATEGORY;
			for (let y = 0; y < fh; y++) {
				const ay = top + y;
				if (ay < 0 || ay >= H) continue;
				for (let x = 0; x < fw; x++) {
					const ax = left + x;
					if (ax < 0 || ax >= W || px[(y * fw + x) * 4 + 3] < STAMP_ALPHA_MIN) continue;
					const p = ay * W + ax;
					if (isDecal) S.decalCover[p] = 1;
					if (isDecal && flatDecals) continue;
					S.depth[p] = rowAt(obj, cols, S.x0 + ax);   // back to front: the pixel keeps the visible row
					S.cover[p] = S.objects.length - 1;
				}
			}
		}
		S.world = world;
		S.mask = new Uint8Array(W * H);
		S.dense = new Uint8Array(W * H);   // the painted Dense layer (only where the pixel is also grass)
		S.interior = new Float32Array(W * H);
		S.cells = new Array(area.w * area.h).fill(null);
		S.dirtyCells = new Set();
		S.overlay = null;
	}

	// maskOf(tileId) -> { mask: Uint8Array(1024), source: 1 painted | 2 suggested } or null
	function writeCells(cellList, maskOf) {
		const { area, W } = S;
		S.colourEpoch = (S.colourEpoch || 0) + 1;   // a blade's patch colour reads the mask: the frame cache rebuilds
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
	// the edge blur for one edited cell: two box passes of EDGE_BLUR_RADIUS reach REACH px, so the cell plus REACH
	// changes, and its exact value needs REACH more px around it. Clamped at the area's edge exactly like boxBlur,
	// so the result is identical to a whole-area blurInterior.
	const BLUR_PASSES = 2, BLUR_REACH = BLUR_PASSES * EDGE_BLUR_RADIUS;
	function blurWindow(ci) {
		const { W, H, area, mask } = S;
		const tx = ci % area.w, ty = (ci / area.w) | 0;
		const ox0 = Math.max(0, tx * TILE - BLUR_REACH), oy0 = Math.max(0, ty * TILE - BLUR_REACH);
		const ox1 = Math.min(W, (tx + 1) * TILE + BLUR_REACH), oy1 = Math.min(H, (ty + 1) * TILE + BLUR_REACH);
		const wx0 = Math.max(0, ox0 - BLUR_REACH), wy0 = Math.max(0, oy0 - BLUR_REACH);
		const wx1 = Math.min(W, ox1 + BLUR_REACH), wy1 = Math.min(H, oy1 + BLUR_REACH);
		const w = wx1 - wx0, h = wy1 - wy0;
		let a = new Float32Array(w * h);
		for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) a[y * w + x] = mask[(wy0 + y) * W + wx0 + x] ? 1 : 0;
		for (let pass = 0; pass < BLUR_PASSES; pass++) a = boxBlur(a, w, h, EDGE_BLUR_RADIUS);
		for (let y = oy0; y < oy1; y++) for (let x = ox0; x < ox1; x++) S.interior[y * W + x] = a[(y - wy0) * w + x - wx0];
	}
	function setMasks(maskOf) {
		const all = S.area.cells.map((t, i) => i);
		VERSION++;
		writeCells(all, maskOf);
		blurInterior();
		for (const ci of all) S.dirtyCells.add(ci);
		connectedEdited(null);
		S.overlay = null;
	}
	// a stroke: only the cells holding these tile ids change; their neighbours rebake too (the edge fade crosses cells)
	function updateTiles(ids, maskOf) {
		const { area } = S, want = new Set(ids), touched = [];
		area.cells.forEach((t, i) => { if (want.has(t)) touched.push(i); });
		if (!touched.length) return 0;
		VERSION++;
		writeCells(touched, maskOf);
		if (S.tintDirty) for (const ci of touched) S.tintDirty.add(ci);
		// only where the edit can reach; when a common tile id covers much of the area, one whole blur is cheaper
		if (touched.length > area.w * area.h / 4) blurInterior(); else for (const ci of touched) blurWindow(ci);
		for (const ci of touched) {
			const tx = ci % area.w, ty = (ci / area.w) | 0;
			for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
				const nx = tx + dx, ny = ty + dy;
				if (nx >= 0 && ny >= 0 && nx < area.w && ny < area.h) S.dirtyCells.add(ny * area.w + nx);
			}
		}
		connectedEdited(touched);   // connected bald patches follow the mask: their reach rebakes too
		S.overlay = null;
		return touched.length;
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
	function unionRect(a, b) { return { x0: Math.min(a.x0, b.x0), y0: Math.min(a.y0, b.y0), x1: Math.max(a.x1, b.x1), y1: Math.max(a.y1, b.y1) }; }
	// a mask edit moves the connected patches: each connected field rebuilds the touched cells' bounding box grown by its
	// reach (the pixels whose value can change), and the tile cells there rebake. touched = null: the whole area.
	function connectedEdited(touched) {
		const { area, W, H } = S;
		let tx0 = area.w, ty0 = area.h, tx1 = -1, ty1 = -1;
		for (const ci of touched || []) {
			const tx = ci % area.w, ty = (ci / area.w) | 0;
			tx0 = Math.min(tx0, tx); ty0 = Math.min(ty0, ty); tx1 = Math.max(tx1, tx); ty1 = Math.max(ty1, ty);
		}
		let dirty = null;
		for (const F of (S.fields || new Map()).values()) {
			if (!F.conn) continue;
			const reach = connectedReach(F.pass), ry = Math.ceil(reach * CLUMP_FLATTEN);
			const rect = touched ? { x0: Math.max(0, tx0 * TILE - reach), y0: Math.max(0, ty0 * TILE - ry),
				x1: Math.min(W, (tx1 + 1) * TILE + reach), y1: Math.min(H, (ty1 + 1) * TILE + ry) } : null;
			if (!rect) F.connRect = null;
			else if (F.connDone) F.connRect = rect;
			else if (F.connRect) F.connRect = unionRect(F.connRect, rect);   // two edits before a rebuild: one rect
			// else a whole rebuild is still pending, and it stays whole
			F.connDone = false;
			if (rect) dirty = dirty ? unionRect(dirty, rect) : rect;
		}
		if (!dirty) return;
		for (let ty = (dirty.y0 / TILE) | 0; ty * TILE < dirty.y1; ty++) for (let tx = (dirty.x0 / TILE) | 0; tx * TILE < dirty.x1; tx++) {
			S.dirtyCells.add(ty * area.w + tx);
			if (S.tintDirty) S.tintDirty.add(ty * area.w + tx);
		}
	}
	// ---- the field cache: mound and noise-bald values never depend on the mask, so a pass's fields are computed once per
	// look (lazily, one tile cell at a time) and a mask edit only reads them. Same functions, same numbers. Connected bald
	// does depend on the mask: it is built whole on first use and rebuilt after a mask edit (connectedEdited).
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
			// conn: the bald half depends on the mask, so it is built whole (buildConnected) and dropped on a mask edit
			F = { pass, salt, conn, connDone: false, ready: new Uint8Array(S.area.w * S.area.h), v: pass.clumps ? new Float64Array(n) : null,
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
	function passTable(look) {
		const T = { d: [], lo: [], hi: [] };
		for (const p of look.passes) {
			const id = passId(p.name);
			T.d[id] = p.density / 100; T.lo[id] = Math.min(p.height_min, p.height_max); T.hi[id] = Math.max(p.height_min, p.height_max);
		}
		return T;
	}
	// 0 = the blade is hidden at the live density, else its height in rows
	function visibleHeight(R, i, T) {
		const id = R.pid[i], d = T.d[id];
		if (d === undefined || !(d > R.vmin[i] && d <= R.vmax[i])) return 0;
		return Math.max(1, Math.min(MAX_BLADE_PX, Math.round(T.lo[id] * R.ha[i] + T.hi[id] * R.hb[i] + R.hc[i])));
	}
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
		glFree(S.cells[ci]);   // the GPU copy of the old blades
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
	// all = true rebakes every cell (a look change); otherwise only the cells a stroke made dirty
	function bake(look, opts, all) {
		const t0 = performance.now();
		const list = all ? S.area.cells.map((t, i) => i) : [...S.dirtyCells];
		VERSION++;
		for (const ci of list) bakeCell(ci, look, opts);
		S.dirtyCells.clear();
		S.colour = opts.colour;
		S.overlay = null;
		// the ground layer follows the mask too: a full bake rebuilds it; a stroke marks only the cells whose mask changed
		// (updateTiles), since a ground pixel depends only on its own mask value
		if (all) S.tint = null;
		let roots = 0;
		for (const R of S.cells) if (R) roots += R.n;
		return { roots, cells: list.length, ms: performance.now() - t0, bytes: roots * 52 };
	}

	// ---- frame ---------------------------------------------------------------------------------------
	// the frame's share of the wind, worked out once per frame instead of per blade (HB-0824); the same products, so
	// every blade's sway is bit-identical
	const WIND = { wave: 0, gust: 0, flutter: 0, slow: 0, fast: 0, gain: 0 };
	function windFrame(t, look) {
		const s = t * look.speed;
		WIND.wave = s * 1.6; WIND.gust = s * GUST_RATE; WIND.flutter = s * FLUTTER_RATE;
		WIND.slow = s * FLICKER_SLOW; WIND.fast = s * FLICKER_FAST; WIND.gain = look.gust * 2.4;
	}
	function windAt(R, i) {
		const wave = Math.sin(WIND.wave - R.wave[i] + R.ph[i] * 0.35);   // shared wave, nudged per tuft
		const g = Math.max(0, Math.sin(WIND.gust - R.gust[i]));    // the travelling gust band
		const gust = g > 0 ? WIND.gain * Math.pow(g, GUST_SHARPNESS) * R.gm[i] : 0;   // outside the band: no pow
		const flutter = FLUTTER_SHARE * Math.sin(WIND.flutter + R.ph[i]);
		let flick = 0;
		if (R.fk[i] >= 0) {   // a flickering blade (its pass's flicker share, chosen at bake)
			const burst = Math.pow(Math.max(0, Math.sin(WIND.slow + R.fk[i] * 977)), FLICKER_POW);
			flick = burst * Math.sin(WIND.fast + R.fk[i] * 61) * FLICKER_PX;
		}
		return R.sw[i] * (0.55 * wave + gust + flutter) + flick;   // sw: the pass's sway x the tuft's amplitude
	}

	function ensureBladeImage(w, h) {
		if (!S.blades || S.blades.width !== w || S.blades.height !== h) {
			S.blades = document.createElement("canvas");
			S.blades.width = w; S.blades.height = h;
			S.bladeCtx = S.blades.getContext("2d");
			S.bladeImage = S.bladeCtx.createImageData(w, h);
			S.bladeWords = new Uint32Array(S.bladeImage.data.buffer);
		}
	}

	// ---- blades, drawn the way the client draws them (HB-0745) -------------------------------------------------------
	// Conventions: a root is an integer world px (x, y), its centre (x + 0.5, y + 0.5). Painter order: tile rows top to
	// bottom, tiles left to right, each tile's blades in bake order. Standard: the LAST blade written wins; High keeps the
	// last two. Colour: the plain average of the root's 2 x 2 patch (x, y), (x + 1, y), (x, y - 1), (x + 1, y - 1), only
	// the pixels whose mask is not bare, taken from the ground after the grass tint and before any sprite; no such pixel =
	// the root pixel. tone = shade * lerp(1 - base_dark * 0.45, 1 + tip_light * 0.45, f), quantised to 8 bits over 0..2.5;
	// colour = saturate(patch average * tone); High then multiplies the midrib.
	//   Standard: hard pixels, no coverage. Row j = 0..h-1 sits at world row y - j, f = (j + 0.5) / h,
	//     cx = (x + 0.5) + L * f + S * f * f, hw = 1.0 * (1 - f); column tx is covered iff tx + 0.5 lies in [cx - hw, cx + hw].
	//   High: output resolution (sx, sy), root_x = (x + 0.5) * sx, bottom = (y + 1) * sy, height = h * sy, lean and sway
	//     scaled by sx; per output row r: f = saturate((bottom - (r + 0.5)) / height), cx = root_x + lean * f + sway * f * f,
	//     hw = blade_width * 0.5 * sx * pow(1 - f, taper), coverage = overlap(x) * overlap(row), tone *= 1 + midrib * (1 - across^2).
	// Blades behind a nearer object's art are dropped per pixel (the depth test).
	const HIGH_DEFAULTS = { blade_width: 2.5, taper: 0.6, midrib: 0.18 };   // look.high when the block is missing
	const STANDARD_SHAPE = { blade_width: 2, taper: 1, midrib: 0 };
	const TONE_MAX = 2.5, BYTE_MAX = 255, PATCH_OFFSETS = [[0, 0], [1, 0], [0, -1], [1, -1]];
	function saturate(v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
	function quantTone(v) { return Math.round(Math.min(TONE_MAX, Math.max(0, v)) / TONE_MAX * BYTE_MAX) / BYTE_MAX * TONE_MAX; }
	// the ground colour of a world px (0..1 per channel) after the grass tint: ground * (1 - a) + tint * a
	function groundRgb(p, tint, out) {
		const q = p * 4, gd = S.groundPx;
		let r = gd[q], g = gd[q + 1], b = gd[q + 2];
		if (tint) {
			const a = tint[q + 3] / BYTE_MAX;
			if (a > 0) { r = r * (1 - a) + tint[q] * a; g = g * (1 - a) + tint[q + 1] * a; b = b * (1 - a) + tint[q + 2] * a; }
		}
		out[0] = r / BYTE_MAX; out[1] = g / BYTE_MAX; out[2] = b / BYTE_MAX;
	}
	const PATCH_AVG = [0, 0, 0], PATCH_PX = [0, 0, 0];
	function patchAverage(rx, ry, tint) {
		const { W, H, mask } = S;
		let n = 0, r = 0, g = 0, b = 0;
		for (const [dx, dy] of PATCH_OFFSETS) {
			const x = rx + dx, y = ry + dy;
			if (x < 0 || y < 0 || x >= W || y >= H) continue;
			const p = y * W + x;
			if (!mask[p]) continue;
			groundRgb(p, tint, PATCH_PX);
			r += PATCH_PX[0]; g += PATCH_PX[1]; b += PATCH_PX[2]; n++;
		}
		if (!n) { groundRgb(ry * W + rx, tint, PATCH_PX); PATCH_AVG[0] = PATCH_PX[0]; PATCH_AVG[1] = PATCH_PX[1]; PATCH_AVG[2] = PATCH_PX[2]; return PATCH_AVG; }
		PATCH_AVG[0] = r / n; PATCH_AVG[1] = g / n; PATCH_AVG[2] = b / n;
		return PATCH_AVG;
	}
	// size of the canvas a frame needs: the clip at the preview's output scale
	function outputSize(clip, view) {
		const sc = view.quality === "high" ? view.scale : { sx: 1, sy: 1 };
		return { w: Math.max(1, Math.round(clip.w * sc.sx)), h: Math.max(1, Math.round(clip.h * sc.sy)) };
	}

	// ---- object press (HB-0745): the client's formula ------------------------------------------------------------------
	// Every footprint tile of an object with weight w presses the grass around it. reach = look.object_reach * 32 px,
	// front = reach * 0.5. Per blade: strength = 0, push = 0; per tile: dx, dy = the root centre's distance outside the tile
	// rect (0 inside). Inside (dx = dy = 0): share = 0, side = sign(root_x - tile centre x), or lean < 0 ? -1 : 1 when that is
	// 0. Outside: no press if reach <= 0; across = dx / reach, along = dy / (dy > 0 ? reach + front : reach), share =
	// sqrt(across^2 + along^2), no press if share >= 1, side = across / share. Then strength = max(strength, w * smoothstep(1
	// - share)), push += w * side * 24 * (1 - share); the total push is clamped to +-16. Applied: sway *= 1 - strength,
	// lean += push, h = max(1, floor(h * (1 - strength * 0.6) + 0.5)).
	const PRESS_PUSH_PX = 24, PRESS_PUSH_MAX_PX = 16, PRESS_HEIGHT_SHRINK = 0.6, PRESS_FRONT_SHARE = 0.5;
	const DEFAULT_OBJECT_REACH = 0.05, OBJECT_REACH_MAX = 0.1, PRESS_CELL_MARGIN_PX = Math.ceil(OBJECT_REACH_MAX * TILE * (1 + PRESS_FRONT_SHARE));   // the widest reach a slider allows
	// weightOf(display id) -> 0..1; called again whenever a weight changes (no rebake). Builds, per tile cell, the pressing
	// tiles whose widest reach touches it (the live reach is read per blade).
	function setPush(weightOf) {
		if (!S.area) return { objects: 0 };
		const { area } = S;
		S.press = new Array(area.w * area.h).fill(null);
		S.pressEpoch = (S.pressEpoch || 0) + 1; VERSION++;   // the GPU path's per-blade press follows
		let used = 0;
		for (const { obj } of S.objects) {
			const w = weightOf(obj.d);
			if (!(w > 0)) continue;
			used++;
			for (const [dx, dy] of obj.footprint == null ? [[0, 0]] : obj.footprint) {
				const left = (obj.x + dx - area.x0) * TILE, top = (obj.y + dy - area.y0) * TILE;
				const cx0 = Math.max(0, Math.floor((left - PRESS_CELL_MARGIN_PX) / TILE)), cx1 = Math.min(area.w - 1, Math.floor((left + TILE + PRESS_CELL_MARGIN_PX) / TILE));
				const cy0 = Math.max(0, Math.floor((top - PRESS_CELL_MARGIN_PX) / TILE)), cy1 = Math.min(area.h - 1, Math.floor((top + TILE + PRESS_CELL_MARGIN_PX) / TILE));
				const tile = { left, top, w };
				for (let cy = cy0; cy <= cy1; cy++) for (let cx = cx0; cx <= cx1; cx++) {
					const ci = cy * area.w + cx;
					if (S.press[ci]) S.press[ci].push(tile); else S.press[ci] = [tile];
				}
			}
		}
		return { objects: used };
	}
	const PRESSED = { lean: 0, sway: 0, h: 0 }, FORCE = { strength: 0, push: 0 };
	function pressBlade(list, rx0, ry0, lean, sway, h) {
		pressForce(list, rx0, ry0, lean);
		const strength = FORCE.strength, push = FORCE.push;
		if (strength > 0) {
			sway *= 1 - strength; lean += push;
			h = Math.max(1, Math.floor(h * (1 - strength * PRESS_HEIGHT_SHRINK) + 0.5));
		}
		PRESSED.lean = lean; PRESSED.sway = sway; PRESSED.h = h;
		return PRESSED;
	}
	// the press on one root: it never moves with the wind (lean is the baked lean), so the GPU path works it out once
	function pressForce(list, rx0, ry0, lean) {
		const rx = rx0 + 0.5, ry = ry0 + 0.5, reach = S.pressReach, front = reach * PRESS_FRONT_SHARE;
		let strength = 0, push = 0;
		for (const t of list) {
			const dx = Math.abs(rx - Math.min(Math.max(rx, t.left), t.left + TILE)), dyS = ry - Math.min(Math.max(ry, t.top), t.top + TILE);
			const dy = Math.abs(dyS);
			let share = 0, side = 0;
			if (dx === 0 && dy === 0) {   // the root is inside the tile: away from its centre column, else the blade's own lean
				side = Math.sign(rx - (t.left + TILE / 2));
				if (side === 0) side = lean < 0 ? -1 : 1;
			} else {
				if (reach <= 0) continue;
				const across = dx / reach, along = dy / (dyS > 0 ? reach + front : reach);
				share = Math.sqrt(across * across + along * along);
				if (share >= 1) continue;
				side = share > 0 ? (rx - Math.min(Math.max(rx, t.left), t.left + TILE)) / reach / share : 0;   // signed across / share
			}
			const u = 1 - share;
			strength = Math.max(strength, t.w * u * u * (3 - 2 * u));
			push += t.w * side * PRESS_PUSH_PX * (1 - share);
		}
		FORCE.strength = strength; FORCE.push = Math.max(-PRESS_PUSH_MAX_PX, Math.min(PRESS_PUSH_MAX_PX, push));
		return FORCE;
	}
	function tintData(look, on) { return on && S.tintImage ? S.tintImage.data : null; }
	// the tile cells a clip can draw blades from
	function cellRange(clip) {
		const { area } = S, reach = MAX_SWAY_PX + MAX_TUFT_RADIUS + PRESS_PUSH_MAX_PX;
		return [Math.max(0, Math.floor((clip.x - reach) / TILE)), Math.min(area.w - 1, Math.floor((clip.x + clip.w + reach) / TILE)),
			Math.max(0, Math.floor((clip.y - MAX_TUFT_RADIUS) / TILE)), Math.min(area.h - 1, Math.floor((clip.y + clip.h + MAX_BLADE_PX + MAX_TUFT_RADIUS) / TILE))];
	}

	// Per cell, what every frame would otherwise recompute for every blade (HB-0824): its height at the live density (h0),
	// its patch colour, and its Standard row colours at that height. None of it moves with the wind; it is rebuilt only
	// when the heights or tones change (key) or the mask or the ground tint does (S.colourEpoch). Same maths, same order,
	// so the pixels are identical to computing it per frame.
	function standardWord(avg, a, shade, dark, light, f) {
		const k = quantTone(shade * (dark + (light - dark) * f));
		const cr = Math.round(saturate(avg[a] * k) * BYTE_MAX), cg = Math.round(saturate(avg[a + 1] * k) * BYTE_MAX), cb = Math.round(saturate(avg[a + 2] * k) * BYTE_MAX);
		return (0xff000000 | (cb << 16) | (cg << 8) | cr) >>> 0;
	}
	// the look's share of the cache as one integer: bumped when the live heights, the tones or the tint's presence change
	const LOOK_KEY = { d: [], lo: [], hi: [], tint: false, dark: NaN, light: NaN, epoch: 0 };
	function sameList(a, b) {
		if (a.length !== b.length) return false;
		for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
		return true;
	}
	function frameKey(T, tint, dark, light) {
		const K = LOOK_KEY;
		if (!sameList(K.d, T.d) || !sameList(K.lo, T.lo) || !sameList(K.hi, T.hi) || K.tint !== !!tint || K.dark !== dark || K.light !== light) {
			Object.assign(K, { d: T.d.slice(), lo: T.lo.slice(), hi: T.hi.slice(), tint: !!tint, dark, light, epoch: K.epoch + 1 });
		}
		return K.epoch;
	}
	// words: also the Standard row colours (only the CPU Standard path reads them)
	function cellCache(R, T, tint, dark, light, key, words) {
		const fresh = R.cKey === key && R.cEpoch === S.colourEpoch;
		if (fresh && (!words || R.cWords)) return;
		const n = R.n;
		if (!fresh) {
			if (!R.h0) { R.h0 = new Uint8Array(n); R.wo = new Int32Array(n + 1); R.avg = new Float64Array(n * 3); }
			let total = 0;
			for (let i = 0; i < n; i++) { const h = visibleHeight(R, i, T); R.h0[i] = h; R.wo[i] = total; total += h; }
			R.wo[n] = total;
			for (let i = 0; i < n; i++) {
				if (!R.h0[i]) continue;
				const avg = patchAverage(R.x[i], R.y[i], tint), a = i * 3;
				R.avg[a] = avg[0]; R.avg[a + 1] = avg[1]; R.avg[a + 2] = avg[2];
			}
			R.cKey = key; R.cEpoch = S.colourEpoch; R.cWords = false;
		}
		if (!words) return;
		const total = R.wo[n];
		if (!R.words || R.words.length < total) R.words = new Uint32Array(total);
		for (let i = 0; i < n; i++) {
			const h = R.h0[i], a = i * 3, shade = R.shade[i], o = R.wo[i];
			for (let j = 0; j < h; j++) R.words[o + j] = standardWord(R.avg, a, shade, dark, light, (j + 0.5) / h);
		}
		R.cWords = true;
	}

	// Standard: hard pixels at world resolution, the last blade written wins
	function drawBladesStandard(t, look, clip, tintOn, displace) {
		const t0 = performance.now();
		const { W, area, depth } = S, T = passTable(look);
		windFrame(t, look);
		ensureBladeImage(clip.w, clip.h);
		const words = S.bladeWords;
		words.fill(0);
		const tint = tintData(look, tintOn);
		let written = 0, hidden = 0, blades = 0;
		const dark = 1 - look.base_dark * 0.45, light = 1 + look.tip_light * 0.45, key = frameKey(T, tint, dark, light);
		const [tx0, tx1, ty0, ty1] = cellRange(clip);
		for (let ty = ty0; ty <= ty1; ty++) for (let tx = tx0; tx <= tx1; tx++) {
			const ci = ty * area.w + tx, R = S.cells[ci];
			if (!R) continue;
			cellCache(R, T, tint, dark, light, key, true);
			const list = displace && S.press ? S.press[ci] : null, H0 = R.h0, WO = R.wo, RW = R.words;
			for (let i = 0; i < R.n; i++) {
				const h0 = H0[i];
				if (!h0) continue;   // hidden by the live density
				const rx = R.x[i], ry = R.y[i], row = R.row[i];
				// a press only shortens a blade, so a blade outside the clip at h0 stays outside: skip its wind
				if (ry - clip.y < 0 || ry - h0 - clip.y >= clip.h) continue;
				let lean = R.lean[i], sway = windAt(R, i), h = h0;
				if (list) { const p = pressBlade(list, rx, ry, lean, sway, h); lean = p.lean; sway = p.sway; h = p.h; }
				if (ry - clip.y < 0 || ry - h - clip.y >= clip.h) continue;
				blades++;
				const shade = R.shade[i], o = WO[i];
				for (let j = 0; j < h; j++) {
					const py = ry - j, cy = py - clip.y;
					if (cy < 0 || cy >= clip.h) continue;
					const f = (j + 0.5) / h;
					const cx = rx + 0.5 + lean * f + sway * f * f, hw = 1 - f;
					const a = Math.ceil(cx - hw - 0.5), b = Math.floor(cx + hw - 0.5);
					if (a > b) continue;
					const word = h === h0 ? RW[o + j] : standardWord(R.avg, i * 3, shade, dark, light, f);   // a pressed blade's rows are recoloured
					for (let x = a; x <= b; x++) {
						const cxp = x - clip.x;
						if (cxp < 0 || cxp >= clip.w) continue;
						const d = depth[py * W + x];
						if (d !== NO_OCCLUDER && d > row) { hidden++; continue; }   // a nearer object covers this pixel
						words[cy * clip.w + cxp] = word;
						written++;
					}
				}
			}
		}
		S.bladeCtx.putImageData(S.bladeImage, 0, 0);
		return { ms: performance.now() - t0, written, hidden, blades, w: clip.w, h: clip.h };
	}

	function ensureLayers(n) {
		if (!S.lay || S.lay.n !== n) {
			S.lay = { n, fa: new Float32Array(n), fc: new Uint32Array(n), ba: new Float32Array(n), bc: new Uint32Array(n), kept: new Uint8Array(n) };
		}
	}
	// High: output resolution, coverage per output pixel, the last two blades kept per pixel (premultiplied, front over
	// behind). vis = the output rectangle that is actually drawn (the visible part of the scroll box), in output px.
	// Walked in REVERSE painter order (HB-0824): the first blade to reach a pixel is the front, the second the behind, and
	// any later one is skipped before its colour is worked out - the same two blades the forward walk would keep, at a
	// fraction of the cost where blades overlap. The counters still count every pixel the forward walk writes.
	function drawBladesHigh(t, look, clip, sc, shape, tintOn, displace, vis) {
		const t0 = performance.now();
		const { W, area, depth } = S, sx = sc.sx, sy = sc.sy, T = passTable(look);
		windFrame(t, look);
		const vw = vis.w, vh = vis.h;
		ensureBladeImage(vw, vh);
		ensureLayers(vw * vh);
		const Ly = S.lay, words = S.bladeWords, tint = tintData(look, tintOn), kept = Ly.kept;
		Ly.fa.fill(0); Ly.ba.fill(0); kept.fill(0);
		let written = 0, hidden = 0, blades = 0;
		const dark = 1 - look.base_dark * 0.45, light = 1 + look.tip_light * 0.45;
		const bw = shape.blade_width * 0.5 * sx, taper = shape.taper, rib = shape.midrib;
		// the world clip that can reach the visible rectangle (blades reach up to MAX_BLADE_PX above, a sway to the side)
		const sub = { x: clip.x + Math.floor(vis.x / sx), y: clip.y + Math.floor(vis.y / sy), w: Math.ceil(vw / sx) + 2, h: Math.ceil(vh / sy) + 2 };
		const [tx0, tx1, ty0, ty1] = cellRange(sub);
		const x0v = vis.x, y0v = vis.y, x1v = vis.x + vw, y1v = vis.y + vh;
		const key = frameKey(T, tint, dark, light);
		// the depth column of each visible output column: Math.floor((x + 0.5) / sx), once per frame instead of per pixel
		if (!S.colW || S.colW.length < vw) S.colW = new Int32Array(vw);
		const colW = S.colW;
		for (let x = x0v; x < x1v; x++) colW[x - x0v] = Math.floor((x + 0.5) / sx);
		for (let ty = ty1; ty >= ty0; ty--) for (let tx = tx1; tx >= tx0; tx--) {
			const ci = ty * area.w + tx, R = S.cells[ci];
			if (!R) continue;
			cellCache(R, T, tint, dark, light, key, false);
			const list = displace && S.press ? S.press[ci] : null, H0 = R.h0, AV = R.avg;
			for (let i = R.n - 1; i >= 0; i--) {
				const h0 = H0[i];
				if (!h0) continue;   // hidden by the live density
				const rx = R.x[i], ry = R.y[i], row = R.row[i];
				// a press only shortens a blade, so a blade above or below the visible rows at h0 stays out: skip its wind
				const bottom0 = (ry + 1 - clip.y) * sy;
				if (bottom0 < y0v || bottom0 - h0 * sy > y1v) continue;
				let lean = R.lean[i], sway = windAt(R, i), h = h0;
				if (list) { const p = pressBlade(list, rx, ry, lean, sway, h); lean = p.lean; sway = p.sway; h = p.h; }
				const rootX = (rx + 0.5 - clip.x) * sx, bottom = (ry + 1 - clip.y) * sy, height = h * sy;
				const leanO = lean * sx, swayO = sway * sx;
				const reachX = Math.abs(leanO) + Math.abs(swayO) + bw;
				if (bottom < y0v || bottom - height > y1v || rootX + reachX < x0v || rootX - reachX > x1v) continue;
				blades++;
				const shade = R.shade[i], a3 = i * 3, avg0 = AV[a3], avg1 = AV[a3 + 1], avg2 = AV[a3 + 2];
				const r0 = Math.max(y0v, Math.floor(bottom - height)), r1 = Math.min(y1v - 1, Math.ceil(bottom) - 1);
				for (let r = r0; r <= r1; r++) {
					const rowCover = saturate(Math.min(r + 1, bottom) - Math.max(r, bottom - height));
					if (rowCover <= 0) continue;
					const f = saturate((bottom - (r + 0.5)) / height);
					const cx = rootX + leanO * f + swayO * f * f;
					const hw = bw * Math.pow(1 - f, taper);
					if (hw <= 0) continue;
					let cr = -1, cg = 0, cb = 0;   // the row's tone, worked out only if one of its pixels is kept
					const xa = Math.max(x0v, Math.floor(cx - hw)), xb = Math.min(x1v - 1, Math.ceil(cx + hw) - 1);
					const wy = clip.y + Math.floor((r + 0.5) / sy), rowBase = wy * W + clip.x, lr = (r - y0v) * vw - x0v;
					for (let x = xa; x <= xb; x++) {
						const cov = saturate(Math.min(x + 1, cx + hw) - Math.max(x, cx - hw)) * rowCover;
						if (cov <= 0) continue;
						const d = depth[rowBase + colW[x - x0v]];
						if (d !== NO_OCCLUDER && d > row) { hidden++; continue; }   // a nearer object covers this pixel
						written++;
						const idx = lr + x, n = kept[idx];
						if (n >= 2) continue;   // a nearer front and behind are already kept
						if (cr < 0) {
							const k = quantTone(shade * (dark + (light - dark) * f));
							cr = saturate(avg0 * k); cg = saturate(avg1 * k); cb = saturate(avg2 * k);
						}
						const across = saturate(Math.abs(x + 0.5 - cx) / hw), m = 1 + rib * (1 - across * across);
						const c = (Math.round(saturate(cb * m) * BYTE_MAX) << 16) | (Math.round(saturate(cg * m) * BYTE_MAX) << 8) | Math.round(saturate(cr * m) * BYTE_MAX);
						if (n === 0) { Ly.fa[idx] = cov; Ly.fc[idx] = c; } else { Ly.ba[idx] = cov; Ly.bc[idx] = c; }
						kept[idx] = n + 1;
					}
				}
			}
		}
		// front over behind, premultiplied, stored straight for the canvas
		for (let idx = 0, n = vw * vh; idx < n; idx++) {
			const a1 = Ly.fa[idx];
			if (a1 <= 0) { words[idx] = 0; continue; }
			const a2 = Ly.ba[idx] * (1 - a1), a = a1 + a2, c1 = Ly.fc[idx], c2 = Ly.bc[idx];
			const r = ((c1 & 255) * a1 + (c2 & 255) * a2) / a, g = (((c1 >>> 8) & 255) * a1 + ((c2 >>> 8) & 255) * a2) / a;
			const b = (((c1 >>> 16) & 255) * a1 + ((c2 >>> 16) & 255) * a2) / a;
			words[idx] = ((Math.round(a * 255) << 24) | ((b + 0.5 | 0) << 16) | ((g + 0.5 | 0) << 8) | (r + 0.5 | 0)) >>> 0;
		}
		S.bladeCtx.putImageData(S.bladeImage, 0, 0);
		return { ms: performance.now() - t0, written, hidden, blades, w: vw, h: vh };
	}

	// bald ground reads as bare dirt only if the ground itself changes (the art under it is grass): a tint layer over
	// the ground, as a client ground-tint pass would draw it. Built once per look, over the whole area.
	// Mound shade darkens the ground by (1 - dome): gaps and rims go dark, mound tops stay lit, so a mound reads as a
	// dome even though its blades take the ground's own colour.
	const DIRT_RGB = [92, 72, 46], BALD_TINT_ALPHA = 0.8, MOUND_SHADE_ALPHA = 0.55;
	// one ground pixel of the layer (dirt and shade composited: shade is black, so it only scales the dirt's share)
	function groundPixel(p, used, look, d, fields) {
		const W = S.W, q = p * 4;
		d[q] = d[q + 1] = d[q + 2] = d[q + 3] = 0;
		if (!S.mask[p] || S.cover[p] >= 0) return;   // ground only: never over an object's art
		let grow = 1, dome = -1;
		for (let k = 0; k < used.length; k++) {
			const pass = used[k];
			if (pass.mask === "dense" && !S.dense[p]) continue;
			const forced = pass.dense_overrides_bald && S.dense[p], F = fields[k], fp = fieldAt(F, p % W, (p / W) | 0);
			if (F.grow && !forced) grow = Math.min(grow, F.grow[fp]);
			if (F.v) dome = Math.max(dome, forced ? DENSE_FORCED_DOME : F.v[fp]);
		}
		const dirt = look.bald_tint * BALD_TINT_ALPHA * (1 - grow);
		const shade = dome < 0 ? 0 : look.mound_shade * MOUND_SHADE_ALPHA * (1 - dome) * grow;
		const a = dirt + shade * (1 - dirt);
		if (a <= 0) return;
		const k = dirt / a;
		d[q] = Math.round(DIRT_RGB[0] * k); d[q + 1] = Math.round(DIRT_RGB[1] * k); d[q + 2] = Math.round(DIRT_RGB[2] * k);
		d[q + 3] = Math.round(255 * a);
	}
	// A look change rebuilds the whole layer; a mask edit (S.tintDirty, set by bake) recomputes only those tile cells.
	function groundLayer(look) {
		const used = look.passes.filter(p => p.bald_coverage > 0 || p.clumps);
		const key = JSON.stringify([look.bald_tint, look.mound_shade, used.map(p => [p.mask, p.seed, p.bald_coverage, p.bald_size,
			p.bald_edge_softness, p.dense_overrides_bald, p.clumps, p.clump_radius, p.clump_variance, p.clump_merge, p.dome_shape]
			.concat(p.bald_mode === "connected" ? ["connected"] : []))]);
		const live = used.length && (look.bald_tint > 0 || look.mound_shade > 0);
		const fields = used.map(fieldOf);   // resolved once: fieldOf builds a string key
		if (S.tint && S.tintKey === key && !(S.tintDirty && S.tintDirty.size)) return S.tint;
		const { W, H, area } = S, t0 = performance.now();
		S.colourEpoch = (S.colourEpoch || 0) + 1;   // the tint changes: so do the blade colours read from it
		if (S.tint && S.tintKey === key && live) {
			const g = S.tint.getContext("2d"), d = S.tintImage.data;
			for (const ci of S.tintDirty) {
				const tx = ci % area.w, ty = (ci / area.w) | 0;
				for (let y = ty * TILE; y < (ty + 1) * TILE; y++) for (let x = tx * TILE; x < (tx + 1) * TILE; x++) groundPixel(y * W + x, used, look, d, fields);
				g.putImageData(S.tintImage, 0, 0, tx * TILE, ty * TILE, TILE, TILE);
			}
			S.tintDirty.clear(); S.tintMs = performance.now() - t0; S.tintCellBuilds = (S.tintCellBuilds || 0) + 1;
			return S.tint;
		}
		const c = document.createElement("canvas"); c.width = W; c.height = H;
		const g = c.getContext("2d"), im = g.createImageData(W, H);
		if (live) {
			for (let p = 0; p < W * H; p++) groundPixel(p, used, look, im.data, fields);
			g.putImageData(im, 0, 0);
		}
		S.tint = c; S.tintImage = im; S.tintKey = key; S.tintDirty = new Set();
		S.tintMs = performance.now() - t0; S.tintBuilds = (S.tintBuilds || 0) + 1;
		return c;
	}

	function fill(night) {
		return [0, 1, 2].map((i) => Math.round(SUN_FILL[i] * (1 - night) + MOON_FILL[i] * night));
	}

	// ctx: a canvas sized clip.w x clip.h (region px). view: { blades, night, overlays: {roots, depth, footprint, mask} }
	function frame(ctx, t, look, view, clip) {
		const high = view.quality === "high", sc = high ? view.scale : { sx: 1, sy: 1 };
		const size = outputSize(clip, view), cw = size.w, ch = size.h;   // the canvas is at output resolution
		// High draws only the visible rectangle of the canvas (view.vis, output px); everything else stays clear
		const v = high && view.vis ? view.vis : { x: 0, y: 0, w: cw, h: ch };
		const vis = { x: Math.max(0, Math.min(cw - 1, Math.floor(v.x))), y: Math.max(0, Math.min(ch - 1, Math.floor(v.y))) };
		vis.w = Math.max(1, Math.min(cw - vis.x, Math.ceil(v.w))); vis.h = Math.max(1, Math.min(ch - vis.y, Math.ceil(v.h)));
		S.pressReach = Math.max(0, Math.min(OBJECT_REACH_MAX, look.object_reach == null ? DEFAULT_OBJECT_REACH : look.object_reach)) * TILE;
		ctx.setTransform(1, 0, 0, 1, 0, 0);
		ctx.globalCompositeOperation = "source-over";
		ctx.globalAlpha = 1;
		ctx.imageSmoothingEnabled = false;   // nearest: the ground is scaled up pixel for pixel
		ctx.clearRect(0, 0, cw, ch);
		ctx.save();
		ctx.beginPath(); ctx.rect(vis.x, vis.y, vis.w, vis.h); ctx.clip();
		ctx.drawImage(S.world, clip.x, clip.y, clip.w, clip.h, 0, 0, cw, ch);
		// the world image is flattened, so the tint skips object-covered pixels; a client pass would tint the ground
		// layer before the objects are drawn
		const tintOn = (look.bald_tint > 0 || look.mound_shade > 0) && look.passes.some(p => p.bald_coverage > 0 || p.clumps);
		if (tintOn) ctx.drawImage(groundLayer(look), clip.x, clip.y, clip.w, clip.h, 0, 0, cw, ch);
		let stats = null;
		if (view.blades) {
			const displace = view.displace !== false;
			const shape = high ? Object.assign({}, HIGH_DEFAULTS, look.high || {}) : null;
			if (view.gpu !== false) stats = drawBladesGL(t, look, clip, sc, shape, tintOn, displace, high ? vis : { x: 0, y: 0, w: cw, h: ch });
			if (stats) ctx.drawImage(G.canvas, high ? vis.x : 0, high ? vis.y : 0);
			else if (high) {   // no WebGL2 (or ?cpu): the CPU draws
				stats = drawBladesHigh(t, look, clip, sc, shape, tintOn, displace, vis);
				ctx.drawImage(S.blades, vis.x, vis.y);
			} else {
				stats = drawBladesStandard(t, look, clip, tintOn, displace);
				ctx.drawImage(S.blades, 0, 0);
			}
		}
		if (view.night) {
			ctx.globalCompositeOperation = "multiply";
			ctx.fillStyle = "rgb(" + fill(NIGHT_AMOUNT).join(",") + ")";
			ctx.fillRect(0, 0, cw, ch);
			ctx.globalCompositeOperation = "source-over";
		}
		const o = view.overlays;
		if (o.mask || o.roots || o.depth || o.footprint) ctx.drawImage(overlay(o), clip.x, clip.y, clip.w, clip.h, 0, 0, cw, ch);
		ctx.restore();
		return stats;
	}

	// ---- GPU blades (HB-0824) ---------------------------------------------------------------------------------------------
	// WebGL2, one instanced quad per blade: the wind, the press, the row test and the depth test run in the shaders, so a
	// frame costs the CPU a few draw calls per tile cell. The bake stays on the CPU and is untouched (the client ports it bit
	// for bit); only the drawing moves. Standard writes the same hard pixels, last blade wins (the GPU keeps draw order).
	// High blends every blade's coverage in painter order ("over") where the CPU kept only the last two, and the wind is
	// float32: close, not identical (README sect. 5). ?cpu on the page URL draws on the CPU for comparison.
	const TAU = Math.PI * 2;
	const GL_STATIC = 12, GL_DYNAMIC = 6;   // floats per blade: baked (x y row lean | ph sw gm fk | wave gust shade -), look (rgb | h0 strength push)
	const G = { tried: false, gl: null, canvas: null };
	const GL_VS = `#version 300 es
		precision highp float;
		layout(location = 0) in vec2 corner;
		layout(location = 1) in vec4 s0;
		layout(location = 2) in vec4 s1;
		layout(location = 3) in vec4 s2;
		layout(location = 4) in vec3 d0;
		layout(location = 5) in vec3 d1;
		uniform vec4 uWind;    // wave, gust, flutter, flicker slow (radians, reduced mod 2 pi)
		uniform vec2 uWind2;   // flicker fast, gust gain
		uniform vec4 uClip;    // clip x, y (area px); vis x, y (output px)
		uniform vec4 uOut;     // sx, sy, canvas w, h
		uniform float uReach;  // world px a blade's row can sit beside its root, beyond lean and sway
		flat out vec4 vRoot;   // x, y, row, h
		flat out vec4 vBlade;  // lean, sway, shade, -
		flat out vec3 vAvg;
		void main() {
			float h = d1.x;
			if (h < 1.0) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }   // hidden by the live density
			float wave = sin(uWind.x - s2.x + s1.x * 0.35);
			float g = max(0.0, sin(uWind.y - s2.y));
			float gust = g > 0.0 ? uWind2.y * pow(g, ${GUST_SHARPNESS}.0) * s1.z : 0.0;
			float flutter = ${FLUTTER_SHARE} * sin(uWind.z + s1.x);
			float flick = 0.0;
			if (s1.w >= 0.0) flick = pow(max(0.0, sin(uWind.w + s1.w * 977.0)), ${FLICKER_POW}.0) * sin(uWind2.x + s1.w * 61.0) * ${FLICKER_PX};
			float sway = s1.y * (0.55 * wave + gust + flutter) + flick, lean = s0.w;
			if (d1.y > 0.0) { sway *= 1.0 - d1.y; lean += d1.z; h = max(1.0, floor(h * (1.0 - d1.y * ${PRESS_HEIGHT_SHRINK}) + 0.5)); }
			// lean * f + sway * f * f over f in 0..1 stays within these (f * f <= f), plus the blade's half width
			float left = min(0.0, lean) + min(0.0, sway) - uReach, right = max(0.0, lean) + max(0.0, sway) + uReach;
			vec2 lo = vec2(s0.x + 0.5 + left, s0.y + 1.0 - h), hi = vec2(s0.x + 0.5 + right, s0.y + 1.0);
			vec2 p = (mix(lo, hi, corner) - uClip.xy) * uOut.xy - uClip.zw;
			gl_Position = vec4(p.x / uOut.z * 2.0 - 1.0, 1.0 - p.y / uOut.w * 2.0, 0.0, 1.0);
			vRoot = vec4(s0.x, s0.y, s0.z, h); vBlade = vec4(lean, sway, s2.z, 0.0); vAvg = d0;
		}`;
	const GL_FS = `#version 300 es
		precision highp float;
		precision highp sampler2D;
		uniform sampler2D uDepth;   // the occluder row per area px, -1 = none
		uniform vec4 uClip;
		uniform vec4 uOut;
		uniform vec2 uTone;         // dark, light
		uniform vec4 uShape;        // high (0 / 1), half blade width in output px, taper, midrib
		flat in vec4 vRoot;
		flat in vec4 vBlade;
		flat in vec3 vAvg;
		out vec4 colour;
		float quantTone(float v) { return floor(clamp(v, 0.0, ${TONE_MAX}) / ${TONE_MAX} * 255.0 + 0.5) / 255.0 * ${TONE_MAX}; }
		vec3 bytes(vec3 c) { return floor(clamp(c, 0.0, 1.0) * 255.0 + 0.5) / 255.0; }
		bool occluded(ivec2 p) { float d = texelFetch(uDepth, p, 0).r; return d != ${NO_OCCLUDER}.0 && d > vRoot.z; }
		void main() {
			vec2 o = vec2(floor(gl_FragCoord.x), floor(uOut.w - gl_FragCoord.y)) + uClip.zw;   // output px from the clip origin
			float h = vRoot.w, lean = vBlade.x, sway = vBlade.y, shade = vBlade.z;
			if (uShape.x < 0.5) {
				// Standard: row j of the blade covers column x iff x + 0.5 lies in [cx - hw, cx + hw]
				float px = o.x + uClip.x, py = o.y + uClip.y, j = vRoot.y - py;
				if (j < 0.0 || j >= h) discard;
				float f = (j + 0.5) / h, cx = vRoot.x + 0.5 + lean * f + sway * f * f, hw = 1.0 - f;
				if (px < ceil(cx - hw - 0.5) || px > floor(cx + hw - 0.5)) discard;
				if (occluded(ivec2(px, py))) discard;
				colour = vec4(bytes(vAvg * quantTone(shade * (uTone.x + (uTone.y - uTone.x) * f))), 1.0);
				return;
			}
			// High: coverage per output px, the midrib brightening the blade's centre line
			float sx = uOut.x, sy = uOut.y, rootX = (vRoot.x + 0.5 - uClip.x) * sx, bottom = (vRoot.y + 1.0 - uClip.y) * sy, height = h * sy;
			float rowCover = clamp(min(o.y + 1.0, bottom) - max(o.y, bottom - height), 0.0, 1.0);
			if (rowCover <= 0.0) discard;
			float f = clamp((bottom - (o.y + 0.5)) / height, 0.0, 1.0);
			float cx = rootX + lean * sx * f + sway * sx * f * f, hw = uShape.y * pow(1.0 - f, uShape.z);
			if (hw <= 0.0) discard;
			float cov = clamp(min(o.x + 1.0, cx + hw) - max(o.x, cx - hw), 0.0, 1.0) * rowCover;
			if (cov <= 0.0) discard;
			if (occluded(ivec2(uClip.x + floor((o.x + 0.5) / sx), uClip.y + floor((o.y + 0.5) / sy)))) discard;
			float across = clamp(abs(o.x + 0.5 - cx) / hw, 0.0, 1.0);
			vec3 c = clamp(vAvg * quantTone(shade * (uTone.x + (uTone.y - uTone.x) * f)), 0.0, 1.0);
			colour = vec4(bytes(c * (1.0 + uShape.w * (1.0 - across * across))) * cov, cov);   // premultiplied
		}`;
	// a lost context keeps the canvas: the restore builds the program again and every cell's buffers on next use
	// (G.gen tells a cell its handles belong to the dead context)
	function glSetup() {
		G.tried = true;
		const canvas = G.canvas || document.createElement("canvas");
		if (!G.canvas) {
			canvas.addEventListener("webglcontextlost", e => { e.preventDefault(); G.gl = null; });
			canvas.addEventListener("webglcontextrestored", () => { G.tried = false; G.gen = (G.gen || 0) + 1; G.depthOf = null; VERSION++; });
		}
		const gl = canvas.getContext("webgl2", { alpha: true, premultipliedAlpha: true, antialias: false, depth: false, stencil: false });
		if (!gl) return null;
		const shader = (type, src) => {
			const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s);
			if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error("grass shader: " + gl.getShaderInfoLog(s));
			return s;
		};
		const prog = gl.createProgram();
		gl.attachShader(prog, shader(gl.VERTEX_SHADER, GL_VS)); gl.attachShader(prog, shader(gl.FRAGMENT_SHADER, GL_FS));
		gl.linkProgram(prog);
		if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) throw new Error("grass program: " + gl.getProgramInfoLog(prog));
		const u = {};
		for (const name of ["uWind", "uWind2", "uClip", "uOut", "uReach", "uDepth", "uTone", "uShape"]) u[name] = gl.getUniformLocation(prog, name);
		const corners = gl.createBuffer();
		gl.bindBuffer(gl.ARRAY_BUFFER, corners);
		gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);
		Object.assign(G, { gl, canvas, prog, u, corners, depthTex: gl.createTexture(), depthOf: null, maxTexture: gl.getParameter(gl.MAX_TEXTURE_SIZE), gen: G.gen || 0 });
		return gl;
	}
	function glReady() {
		if (!G.tried) {
			try { glSetup(); } catch (e) { console.warn(e.message + " - drawing the grass on the CPU"); G.gl = null; }
		}
		return G.gl && !G.gl.isContextLost() ? G.gl : null;
	}
	function glFree(R) {
		if (!R || !R.glVao) return;
		if (G.gl && R.glGen === G.gen && !G.gl.isContextLost()) { G.gl.deleteVertexArray(R.glVao); G.gl.deleteBuffer(R.glStatic); G.gl.deleteBuffer(R.glDynamic); }
		R.glVao = null;
	}
	// a cell's buffers: the baked attributes once, the look-dependent ones when the heights, colours or press change
	function glCell(R, ci, T, tint, dark, light, key, list) {
		const gl = G.gl;
		cellCache(R, T, tint, dark, light, key, false);
		if (R.glVao && R.glGen !== G.gen) R.glVao = null;   // made in a context that was lost: its handles are dead
		if (!R.glVao) {
			R.glGen = G.gen;
			const n = R.n, s = new Float32Array(n * GL_STATIC);
			for (let i = 0; i < n; i++) {
				const o = i * GL_STATIC;
				s[o] = R.x[i]; s[o + 1] = R.y[i]; s[o + 2] = R.row[i]; s[o + 3] = R.lean[i];
				s[o + 4] = R.ph[i]; s[o + 5] = R.sw[i]; s[o + 6] = R.gm[i]; s[o + 7] = R.fk[i];
				s[o + 8] = R.wave[i]; s[o + 9] = R.gust[i]; s[o + 10] = R.shade[i];
			}
			R.glVao = gl.createVertexArray(); gl.bindVertexArray(R.glVao);
			gl.bindBuffer(gl.ARRAY_BUFFER, G.corners);
			gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
			R.glStatic = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, R.glStatic); gl.bufferData(gl.ARRAY_BUFFER, s, gl.STATIC_DRAW);
			for (let k = 0; k < 3; k++) {
				gl.enableVertexAttribArray(1 + k); gl.vertexAttribPointer(1 + k, 4, gl.FLOAT, false, GL_STATIC * 4, k * 16); gl.vertexAttribDivisor(1 + k, 1);
			}
			R.glDynamic = gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER, R.glDynamic); gl.bufferData(gl.ARRAY_BUFFER, n * GL_DYNAMIC * 4, gl.DYNAMIC_DRAW);
			for (let k = 0; k < 2; k++) {
				gl.enableVertexAttribArray(4 + k); gl.vertexAttribPointer(4 + k, 3, gl.FLOAT, false, GL_DYNAMIC * 4, k * 12); gl.vertexAttribDivisor(4 + k, 1);
			}
			R.glLook = -1;
		}
		const press = list ? S.pressEpoch : -1, reach = list ? S.pressReach : -1;
		if (R.glLook !== key || R.glColour !== R.cEpoch || R.glPress !== press || R.glReach !== reach) {
			const n = R.n, d = R.glData || (R.glData = new Float32Array(n * GL_DYNAMIC));
			for (let i = 0; i < n; i++) {
				const o = i * GL_DYNAMIC;
				d[o] = R.avg[i * 3]; d[o + 1] = R.avg[i * 3 + 1]; d[o + 2] = R.avg[i * 3 + 2]; d[o + 3] = R.h0[i];
				if (list && R.h0[i]) { pressForce(list, R.x[i], R.y[i], R.lean[i]); d[o + 4] = FORCE.strength; d[o + 5] = FORCE.push; } else { d[o + 4] = 0; d[o + 5] = 0; }
			}
			gl.bindBuffer(gl.ARRAY_BUFFER, R.glDynamic); gl.bufferSubData(gl.ARRAY_BUFFER, 0, d);
			R.glLook = key; R.glColour = R.cEpoch; R.glPress = press; R.glReach = reach;
		}
		return R.glVao;
	}
	// draws the blades of the clip on the GPU canvas (out = output rectangle: w, h at vis x, y); null = no WebGL2
	function drawBladesGL(t, look, clip, sc, shape, tintOn, displace, out) {
		const gl = glReady();
		if (!gl) return null;
		if (S.W > G.maxTexture || S.H > G.maxTexture) {   // the occluder rows would not fit one texture: the CPU draws
			if (G.tooBig !== S.depth) { G.tooBig = S.depth; console.warn("grass: area " + S.W + " x " + S.H + " px exceeds MAX_TEXTURE_SIZE " + G.maxTexture + " - drawing the grass on the CPU"); }
			return null;
		}
		const t0 = performance.now(), high = !!shape;
		const { area } = S, T = passTable(look), tint = tintData(look, tintOn);
		const dark = 1 - look.base_dark * 0.45, light = 1 + look.tip_light * 0.45, key = frameKey(T, tint, dark, light);
		if (G.canvas.width !== out.w || G.canvas.height !== out.h) { G.canvas.width = out.w; G.canvas.height = out.h; }
		gl.viewport(0, 0, out.w, out.h);
		gl.clearColor(0, 0, 0, 0); gl.clear(gl.COLOR_BUFFER_BIT);
		gl.useProgram(G.prog);
		if (G.depthOf !== S.depth) {   // a new area: its occluder rows as a float texture
			gl.bindTexture(gl.TEXTURE_2D, G.depthTex);
			gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
			gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
			gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
			gl.texImage2D(gl.TEXTURE_2D, 0, gl.R32F, S.W, S.H, 0, gl.RED, gl.FLOAT, S.depth);
			G.depthOf = S.depth;
		}
		gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, G.depthTex); gl.uniform1i(G.u.uDepth, 0);
		windFrame(t, look);
		gl.uniform4f(G.u.uWind, WIND.wave % TAU, WIND.gust % TAU, WIND.flutter % TAU, WIND.slow % TAU);
		gl.uniform2f(G.u.uWind2, WIND.fast % TAU, WIND.gain);
		gl.uniform4f(G.u.uClip, clip.x, clip.y, out.x, out.y);
		gl.uniform4f(G.u.uOut, sc.sx, sc.sy, out.w, out.h);
		gl.uniform2f(G.u.uTone, dark, light);
		const halfWidth = high ? shape.blade_width * 0.5 : 1;
		gl.uniform1f(G.u.uReach, halfWidth + 1);
		gl.uniform4f(G.u.uShape, high ? 1 : 0, halfWidth * sc.sx, high ? shape.taper : 1, high ? shape.midrib : 0);
		if (high) { gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); } else gl.disable(gl.BLEND);
		const sub = high ? { x: clip.x + Math.floor(out.x / sc.sx), y: clip.y + Math.floor(out.y / sc.sy), w: Math.ceil(out.w / sc.sx) + 2, h: Math.ceil(out.h / sc.sy) + 2 } : clip;
		const [tx0, tx1, ty0, ty1] = cellRange(sub);
		let blades = 0;
		for (let ty = ty0; ty <= ty1; ty++) for (let tx = tx0; tx <= tx1; tx++) {
			const ci = ty * area.w + tx, R = S.cells[ci];
			if (!R) continue;
			gl.bindVertexArray(glCell(R, ci, T, tint, dark, light, key, displace && S.press ? S.press[ci] : null));
			gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, R.n);
			blades += R.n;
		}
		gl.bindVertexArray(null);
		return { ms: performance.now() - t0, written: null, hidden: null, blades, w: out.w, h: out.h, gpu: true };
	}

	function overlay(o) {
		const key = [o.mask, o.roots, o.depth, o.footprint].join("");
		if (S.overlay && S.overlayKey === key) return S.overlay;
		const { W, H, area } = S;
		const c = document.createElement("canvas");
		c.width = W; c.height = H;
		const g = c.getContext("2d"), im = g.createImageData(W, H), d = im.data;
		const put = (p, r, gg, b, a) => { const q = p * 4; d[q] = r; d[q + 1] = gg; d[q + 2] = b; d[q + 3] = a; };
		const HUES = [[255, 80, 80], [255, 170, 60], [240, 240, 70], [90, 230, 90], [70, 200, 255], [110, 120, 255], [200, 90, 255], [255, 90, 200]];
		for (let p = 0; p < W * H; p++) {
			if (o.depth && S.depth[p] !== NO_OCCLUDER) {
				const hue = HUES[Math.floor(S.depth[p]) & 7];   // 8 alternating hues: each depth row reads as its own stripe
				put(p, hue[0], hue[1], hue[2], 110);
			} else if (o.mask && S.mask[p]) {
				if (S.dense[p]) put(p, 40, 170, 255, 110);   // Dense: its own colour
				else if (S.mask[p] === 1) put(p, 40, 230, 120, 90); else put(p, 255, 230, 40, 70);
			}
		}
		if (o.footprint) {
			for (let ty = 0; ty < area.h; ty++) for (let tx = 0; tx < area.w; tx++) {
				if (!S.blockedTile[ty * area.w + tx]) continue;
				for (let y = 0; y < TILE; y++) for (let x = 0; x < TILE; x++) {
					if (((x + y) & 7) === 0) put((ty * TILE + y) * W + tx * TILE + x, 255, 0, 255, 200);
				}
			}
		}
		if (o.roots) for (const R of S.cells) if (R) for (let i = 0; i < R.n; i++) put(R.y[i] * W + R.x[i], 255, 30, 30, 255);
		g.putImageData(im, 0, 0);
		if (o.depth) {
			// label each object's column rows at its front tiles: the client's numbers
			g.font = "10px monospace"; g.textBaseline = "top";
			for (const { obj, cols } of S.objects) {
				const rows = cols.large ? cols.frontDy.map((dy, k) => [obj.x + cols.firstDx + k, obj.y + dy]) : [[obj.x, obj.y]];
				for (const [tx, ty] of rows) {
					const sx = (tx - area.x0) * TILE, sy = (ty - area.y0) * TILE;
					if (sx < 0 || sy < 0 || sx >= W || sy >= H) continue;
					g.fillStyle = "rgba(0,0,0,0.65)"; g.fillRect(sx + 1, sy + 11, 30, 11);
					g.fillStyle = "#fff"; g.fillText((ty + DEPTH_TILE_CENTER_ROW).toFixed(1), sx + 3, sy + 12);
				}
			}
		}
		S.overlay = c; S.overlayKey = key;
		return c;
	}

	function info(px, py) {
		if (!S.area || px < 0 || py < 0 || px >= S.W || py >= S.H) return null;
		const p = py * S.W + px, cover = S.cover[p];
		const tx = (px / TILE) | 0, ty = (py / TILE) | 0;
		return { tileX: S.area.x0 + tx, tileY: S.area.y0 + ty, tileId: S.area.cells[ty * S.area.w + tx],
			row: (S.y0 + py + 0.5) / TILE, occluderRow: S.depth[p] === NO_OCCLUDER ? null : S.depth[p],
			object: cover >= 0 ? S.objects[cover].obj : null, blocked: !!S.blockedTile[ty * S.area.w + tx] };
	}
	function ready() { return !!S.area; }
	function world() { return S.world || null; }
	function size() { return S.area ? { W: S.W, H: S.H } : null; }

	// Fill every pass's fields for every grass cell in the background, a few ms at a time, after a look change: the
	// first stroke that paints Dense (switching a pass on in new cells) then only reads them.
	const WARM_SLICE_MS = 6;
	function warmFields(look, sync) {   // sync: all at once (measurement)
		const token = (S.warmToken = (S.warmToken || 0) + 1);
		const fields = look.passes.map(fieldOf).filter(F => F !== NO_FIELD), { area } = S;
		if (!fields.length) return;
		let ci = 0;
		const step = () => {
			if (S.warmToken !== token || !S.area) return;   // a newer look or area took over
			const t0 = performance.now();
			for (; ci < area.w * area.h && (sync || performance.now() - t0 < WARM_SLICE_MS); ci++) {
				const tx = ci % area.w, ty = (ci / area.w) | 0;
				let grass = false;
				for (let y = ty * TILE; y < (ty + 1) * TILE && !grass; y++) for (let x = tx * TILE; x < (tx + 1) * TILE; x++) if (S.mask[y * S.W + x]) { grass = true; break; }
				if (grass) for (const F of fields) fieldAt(F, tx * TILE, ty * TILE);
			}
			if (ci < area.w * area.h) setTimeout(step, 0);
		};
		if (sync) step(); else setTimeout(step, 0);
	}
	// measurement only: the ground layer's last build time and how many times it was built
	function stats() { return { tintMs: S.tintMs || 0, tintBuilds: S.tintBuilds || 0, tintCellBuilds: S.tintCellBuilds || 0 }; }
	// measurement only (HB-0816): one pass's whole bald field and where its patches may grow, plus the build time
	function baldField(pass) {
		const F = fieldOf(pass), t0 = performance.now();
		if (!F.grow) return null;
		for (let ty = 0; ty < S.area.h; ty++) for (let tx = 0; tx < S.area.w; tx++) fieldAt(F, tx * TILE, ty * TILE);
		const { W, area } = S, onDense = pass.mask === "dense", open = new Uint8Array(W * S.H);
		for (let p = 0; p < open.length; p++) open[p] = (onDense ? S.dense[p] : S.mask[p]) && !S.blockedTile[(((p / W) | 0) / TILE | 0) * area.w + ((p % W) / TILE | 0)] ? 1 : 0;
		return { W, H: S.H, grow: F.grow, open, ms: performance.now() - t0, reach: connectedReach(pass) };
	}
	function version() { return VERSION; }
	return { version, setArea, setMasks, updateTiles, bake, frame, outputSize, HIGH_DEFAULTS, setPush, info, ready, world, size, hash, clumpAt, mapSeed, stats, warmFields, baldField };
})();
