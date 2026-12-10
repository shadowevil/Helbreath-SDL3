"use strict";
// The snow layer's page half (HB-0905). sim.js draws the world and the blades; this file makes what goes between them:
//   ground    - per 8 x 8-tile chunk (GrassSim.CHUNK_PX): where snow lies from the grass table (grass px: variable depth;
//               non-grass within the fade reach of grass: light snow fading to nothing; else none), the drift noise, the
//               shading from the depth slopes, as a cached canvas.
//   disturb   - the disturbance field: world-space texels in a toroidal ring round the camera, each holding a press and a
//               ridge stamp with its time; a mark eases back to nothing exactly refill_s after it was made.
//   objects   - each chunk's objects drawn again over the snow in the client's order, with their painted snow caps.
//   glints    - per frame, fine facets that catch direct sun or moon light (never in shadow), brightest in a shaft.
// Intensity (a client setting, cost only, never where snow lies) picks coarser texels and fewer features; every cut-off is
// a named constant below.
const SnowLayer = (() => {
	const TILE = 32;
	const CHUNK_PX = GrassSim.CHUNK_PX, CHUNK_TILES = GrassSim.CHUNK_TILES;
	const GRID_MARGIN = 16;                 // a chunk's depth grid reaches this far past it: the share and surface blurs and the slopes read it
	const S = CHUNK_PX + 2 * GRID_MARGIN;
	const SHARE_BLUR_RADIUS = 3, SHARE_BLUR_PASSES = 2;   // the cover share is box-blurred twice (6 px support): small bare holes in a
	                                                      // grass field fill in, and the step at a mask edge becomes a soft ramp
	const MAX_REACH_TILES = 3;              // the step reach slider's top: a chunk's distance field reads this far past it
	// the step-down onto non-grass (user, 2026-12-08: "a few steps down from the thick snow on the grass")
	const STEP_NOISE_PX = 6;                // each step's edge wanders up to +-6 px, so it never reads as a tile line
	const STEP_NOISE_SCALE = 14;            // px: the wander's coarse octave (the fine one is 2.7x finer)
	const STEP_NOISE_FINE = 2.7, STEP_NOISE_FINE_SHARE = 0.35;
	const STEP_SALT = 5113, BANK_SALT = 5227;
	const MAX_REACH_PX = MAX_REACH_TILES * TILE;
	const EDGE_SOFT_PX = 6;                 // grass depth eases in from the edge level over this many px inside the grass
	const DIST_CAP = 255;
	const CHAMFER_STRAIGHT = 3, CHAMFER_DIAGONAL = 4;   // the 3-4 chamfer distance (px x 3)
	// a very faint blue (user, 2026-12-08: "A very faint blue - but blue none the less"): the snow colour leans from a
	// neutral white toward a cool one by tint_base x tint_strength, the shade from neutral grey toward blue-grey by
	// tint_shadow x tint_strength; at night the strength rises by NIGHT_TINT_GAIN. SNOW_RGB / SHADOW_RGB hold the result.
	const WHITE_RGB = [246, 247, 248], COOL_RGB = [222, 234, 255], GREY_RGB = [176, 180, 186], BLUE_GREY_RGB = [150, 172, 218];
	const NIGHT_TINT_GAIN = 1.4;
	const SNOW_RGB = WHITE_RGB.slice(), SHADOW_RGB = GREY_RGB.slice();
	function setTint(c, night) {
		const k = Math.min(1, c.tint_strength * (night ? NIGHT_TINT_GAIN : 1));
		for (let i = 0; i < 3; i++) {
			SNOW_RGB[i] = WHITE_RGB[i] + (COOL_RGB[i] - WHITE_RGB[i]) * c.tint_base * k;
			SHADOW_RGB[i] = GREY_RGB[i] + (BLUE_GREY_RGB[i] - GREY_RGB[i]) * c.tint_shadow * k;
		}
	}
	// real snow is low-contrast (user, 2026-12-08: "the snow needs to look good"): soft white with blue-grey shade
	const SHADE_GAIN = 1.0;                 // shade 1: a slope of 1 px / px darkens by 1.0 (clamped)
	const SHADE_MIN = 0.8, SHADE_MAX = 1.03;
	const BRIGHT_SHARE = 0.2;               // a slope facing the light brightens a fifth as much as one facing away darkens
	const THICK_SHADE_COVERS = 2;           // full shading from twice the cover depth; thinner snow shades less
	const PACKED_BLUE = 0.55;               // compacted snow leans this far toward the blue-grey shadow colour
	const SURFACE_BLUR_RADIUS = 6, SURFACE_BLUR_PASSES = 2;   // the shading surface: about 24 px of smoothing
	const HOLE_CLOSE_PX = 8;               // grass mask holes and notches narrower than about 16 px fill with snow
	const STEP_SOFT = 0.55;                 // the last 55 % of each terrace eases down to the next (a feathered riser)
	// step_feather (px, a client look key): each riser widens by it on both sides, the first by half, the outermost in full
	const STEP_FEATHER_DEFAULT = 6, STEP_FEATHER_INNER = 0.5;
	// the step-down reads as a walkway between narrow step edges (user, 2026-12-08: "Something to denote a change in
	// elevation", "just maybe not as wide of a shadow"), at every sun angle:
	// step_shade: the risers' share of the slope shading (drifts keep theirs), so a riser never shades as a whole band
	// step_edge_px / step_edge_shade: a narrow light-independent shade at the top of each riser, fading across its width
	const STEP_SHADE_DEFAULT = 0.1, STEP_EDGE_PX_DEFAULT = 10, STEP_EDGE_SHADE_DEFAULT = 0.08;
	const STEP_EDGE_BLUR_RADIUS = 2;        // the step edge's own light blur (two passes)
	// step_edge_front / step_edge_back: the step edge's width (x step_edge_px) where it faces the camera (the riser's face
	// shows: the thick line) and where it faces away (only the lip: the thin line)
	// step_edge_crisp: where a camera-facing edge peaks across its span (0.5 even): crisp at the drop, a long fade down
	// the slope, so it reads as a raised ledge and not a groove
	const STEP_EDGE_FRONT_DEFAULT = 2.0, STEP_EDGE_BACK_DEFAULT = 0.3, STEP_EDGE_CRISP_DEFAULT = 0.25;
	const STEP_CRISP_LOW = 0.1;             // the earliest a camera-facing edge may peak
	const STEP_FACING_REACH_PX = 3;         // the facing reads the distance this many px each side (it is stepped)
	const STEP_FACING_FLOOR = 1e-6;         // a flatter distance than this faces nowhere
	const STEP_GRAIN = 0.6, STEP_GRAIN_FREQ = 0.8;   // the fringe's grain: +-60 % of the feather, about 1 px fine
	const SLOPE_MAX = 0.45;                 // slopes are clamped before shading: a drop at a mask edge never draws a dark outline
	const DISTURB_SLOPE_MAX = 1.2;          // a print's or trail's own slopes may shade much harder
	const PACKED_DARKEN = 0.06;             // fully pressed snow reads 6 % darker (and blue-grey: PACKED_BLUE)
	const SHADOW_BLUE = 0.6;                // how far a shaded slope leans toward SHADOW_RGB
	const GRAIN_BREAKUP = 0.8;              // grain 1: thin snow loses cover where the fine noise is high (patchy dusting)
	const GRAIN_TONE = 0.09;                // grain 1: +-4.5 % brightness speckle
	const THIN_TONE = 0.1;                  // snow thinner than 3x the cover depth reads up to 10 % greyer
	const MAX_ALPHA = 0.97;
	const FLAT_TONE = 0.97;                 // the flat pass: one lit tone, no slopes
	const GRAIN_SALT = 401, TONE_SALT = 402;
	const RIDGE_GAIN = 0.6;                 // ridge 1 raises the snow beside a trail by 60 % of its depth
	const DUST_FULL_PX = 1.6;               // off grass, snow this deep reaches the blanket's full opacity (user, 2026-12-08: "every
	                                        // tile that is not grass should have a thin blanket of snow")
	// ---- intensity cut-offs (snow.md sect. 6 "Snow intensity") ----
	const FLAT_BELOW = 0.05;                // under it: one flat lit pass, hard caps, no disturbance, trails or sinking
	const DRIFT_FINE_FROM = 0.75;           // drift and shading per px from here up
	const DRIFT_MID_FROM = 0.35;            // per 2 px from here up, per 4 px below
	const DISTURB_FINE_FROM = 0.6;          // disturbance texels 2 px from here up, 4 px below
	const FOOTPRINT_THIN_BELOW = 0.5;       // under it: every second footprint only
	const TRAIL_THIN_BELOW = 0.5;           // under it: a narrower trail with no ridge
	const GLINT_CROSS_FROM = 0.7;           // a bright glint gets its 4-arm cross from here up
	const GLINT_BLOOM_FROM = 0.5;           // bloom from here up
	const GLINT_SPARSE_SCALE = 3;           // intensity 0: glint cells 3x wider (a ninth of the glints)
	// ---- disturbance ----
	const FIELD_N = 512, FIELD_MASK = FIELD_N - 1;   // the ring: 512 texels a side (1024 px at 2 px, 2048 at 4)
	const BLOCK_PX = 32;                    // the layer redraws disturbed ground in 32 px blocks
	// natural marks (user, 2026-12-08: "the snow walking through and footprints do not look nice"): soft profiles, no rims
	const FOOT_LEN = 4.5, FOOT_WIDTH = 2.6; // px half-axes of a footprint: a small soft oval
	const FOOT_DEPTH = 0.7;                 // a print presses 70 % of the snow at its centre, easing to nothing at its edge
	const FOOT_IN_TRAIL = 1;                // a print inside a trail presses all the way (it reads as a dent in the furrow)
	const TRAIL_HALF = 7;                   // px: a furrow's half width at its bottom (about body width)
	const TRAIL_WALL = 6;                   // px: its soft wall
	const TRAIL_WOBBLE = 0.18, TRAIL_WOBBLE_SCALE = 11;   // the width wanders +-18 % along the way (px noise scale)
	const SHOULDER_W = 6;                   // px: the low rounded shoulder of pushed snow beside the wall
	const TRAIL_THIN_SHARE = 0.7;
	const CRUMBS_PER_PX = 0.05, CRUMB_RIDGE = 0.9, CRUMB_SPREAD = 1.6;   // kicked-up crumbs: about one per 20 px, out to 1.6 half widths
	const TRAIL_SALT = 3301;
	const STAMP_EDGE = 1.5;                 // px of soft edge on a stamp
	// ---- glints ----
	const GLINT_CELL_PX = 7;                // one candidate per cell at density 1
	const GLINT_SHARPNESS = 28;             // how narrow a facet's angle window is
	const GLINT_LIGHT_TURN = 2;             // a light angle change turns the facets twice as fast (twinkle)
	const GLINT_VIEW_X = 0.071, GLINT_VIEW_Y = 0.053;   // per px of screen offset: panning moves the viewer, facets twinkle
	const GLINT_MIN = 0.04, GLINT_CROSS_MIN = 0.5, BLOOM_MIN = 0.45, BLOOM_RADIUS = 4, BLOOM_ALPHA = 0.45;
	const SHADOW_STEPS = 6, SHADOW_STEP_PX = 7;   // a glint is in shadow when object art lies toward the light within 42 px
	const SHAFT_BOOST = 2.2, SHAFT_OUTSIDE = 0.6, SHAFT_EDGE = 0.35;
	const SUN_GLINT = [255, 250, 232], MOON_GLINT = [176, 200, 255], MOON_GLINT_STRENGTH = 0.45;
	const PRESSED_NO_GLINT = 0.3;
	const BUILDS_PER_FRAME = 2, RENDERS_PER_FRAME = 4;
	const MAX_CHUNKS = 64;

	const M = { ready: false };
	const P = { level: 0, c: null, intensity: 1, theta: 225, sun: true, shaft: null, version: 0 };
	const chunks = new Map();
	const keyOf = (cx, cy) => cy * 65536 + cx;
	let snowCanvas = null, snowCtx = null;

	// ---- the map: per tile id grass masks (0 bare, 1 grass, 2 dense) from the grass table ----
	function rowsToMask(rows, out, value) {
		rows.forEach((r, y) => { const v = parseInt(r, 16) >>> 0; for (let x = 0; x < TILE; x++) if ((v >>> (31 - x)) & 1) out[y * TILE + x] = value; });
	}
	function maskOfEntry(t) {
		const m = new Uint8Array(TILE * TILE);
		if (t.full) m.fill(1); else rowsToMask(t.rows, m, 1);
		if (t.dense) { const d = new Uint8Array(TILE * TILE); rowsToMask(t.dense, d, 1); for (let i = 0; i < m.length; i++) if (m[i] && d[i]) m[i] = 2; }
		return m;
	}
	function setMap(data, frames) {
		chunks.clear();
		const masks = new Map(), water = new Map(), W = data.water || { keys: {}, flags: "" };
		for (const [k, t] of Object.entries(data.tiles)) masks.set(Number(k), maskOfEntry(t));
		for (const [k, rows] of Object.entries(W.keys)) { const m = new Uint8Array(TILE * TILE); if (rows === "full") m.fill(1); else rowsToMask(rows, m, 1); water.set(k, m); }
		Object.assign(M, { ready: true, map: data.map, w: data.w, h: data.h, W: data.w * TILE, H: data.h * TILE, cells: data.cells, masks, frames,
			water, waterFlags: W.flags, objects: data.objects, seed: SnowCore.mapSeed(data.map), art: new Map(), capCanvases: new Map(), objCanvases: new Map(), lipCanvases: new Map() });
		bases.clear();
		resetField();
	}
	function maskOf(id) { return M.masks.get(id) || null; }
	// cell i's water mask (the client's water table: water stays open), or null when it is dry
	function waterOf(i) { return M.water.get(M.cells[i] + (M.waterFlags[i] === "1" ? "!" : "")) || null; }

	// ---- params ----
	function tier() {
		const i = P.intensity;
		return { flat: i < FLAT_BELOW, texel: i >= DRIFT_FINE_FROM ? 1 : i >= DRIFT_MID_FROM ? 2 : 4, field: i >= DISTURB_FINE_FROM ? 2 : 4 };
	}
	function setParams(level, client, intensity, theta, sun, shaft, blanket) {
		const oldField = P.c ? tier().field : 0;
		Object.assign(P, { level, c: client, intensity, theta, sun, shaft, blanket: blanket || 0 });
		setTint(client, !sun);
		const th = theta * Math.PI / 180;
		P.lx = Math.cos(th); P.ly = Math.sin(th);
		if (tier().field !== oldField) resetField();
		P.baseKey = [level.toFixed(4), P.blanket.toFixed(4), JSON.stringify(client), tier().flat, tier().texel, theta, sun].join("|");
		P.key = P.baseKey + "|bank" + bankVersion;
		P.tintKey = SNOW_RGB.concat(SHADOW_RGB).map(v => v.toFixed(1)).join(",");
	}

	// ---- per chunk: grass flags, distance fields, depth ----
	function chamfer(seed, W, H) {   // distance (px x 3) to the nearest seed px, capped
		const INF = 65535, d = new Uint16Array(W * H);
		for (let i = 0; i < d.length; i++) d[i] = seed[i] ? 0 : INF;
		for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
			const i = y * W + x; let v = d[i];
			if (x > 0) v = Math.min(v, d[i - 1] + CHAMFER_STRAIGHT);
			if (y > 0) {
				v = Math.min(v, d[i - W] + CHAMFER_STRAIGHT);
				if (x > 0) v = Math.min(v, d[i - W - 1] + CHAMFER_DIAGONAL);
				if (x < W - 1) v = Math.min(v, d[i - W + 1] + CHAMFER_DIAGONAL);
			}
			d[i] = v;
		}
		for (let y = H - 1; y >= 0; y--) for (let x = W - 1; x >= 0; x--) {
			const i = y * W + x; let v = d[i];
			if (x < W - 1) v = Math.min(v, d[i + 1] + CHAMFER_STRAIGHT);
			if (y < H - 1) {
				v = Math.min(v, d[i + W] + CHAMFER_STRAIGHT);
				if (x < W - 1) v = Math.min(v, d[i + W + 1] + CHAMFER_DIAGONAL);
				if (x > 0) v = Math.min(v, d[i + W - 1] + CHAMFER_DIAGONAL);
			}
			d[i] = v;
		}
		return d;
	}
	// the same distance, plus which seed is nearest: own[i] = the owner value (non-zero) of the seed the distance came from
	function chamferOwned(seed, W, H) {
		const INF = 65535, d = new Uint16Array(W * H), own = new Int32Array(W * H);
		for (let i = 0; i < d.length; i++) { d[i] = seed[i] ? 0 : INF; own[i] = seed[i]; }
		const relax = (i, j, step) => { if (d[j] + step < d[i]) { d[i] = d[j] + step; own[i] = own[j]; } };
		for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) {
			const i = y * W + x;
			if (x > 0) relax(i, i - 1, CHAMFER_STRAIGHT);
			if (y > 0) {
				relax(i, i - W, CHAMFER_STRAIGHT);
				if (x > 0) relax(i, i - W - 1, CHAMFER_DIAGONAL);
				if (x < W - 1) relax(i, i - W + 1, CHAMFER_DIAGONAL);
			}
		}
		for (let y = H - 1; y >= 0; y--) for (let x = W - 1; x >= 0; x--) {
			const i = y * W + x;
			if (x < W - 1) relax(i, i + 1, CHAMFER_STRAIGHT);
			if (y < H - 1) {
				relax(i, i + W, CHAMFER_STRAIGHT);
				if (x < W - 1) relax(i, i + W + 1, CHAMFER_DIAGONAL);
				if (x > 0) relax(i, i + W - 1, CHAMFER_DIAGONAL);
			}
		}
		return { d, own };
	}
	function buildChunk(cx, cy) {
		const t0 = performance.now();
		// the region: the depth grid plus the widest reach, in map px
		const gx0 = cx * CHUNK_PX - GRID_MARGIN, gy0 = cy * CHUNK_PX - GRID_MARGIN, rx0 = gx0 - MAX_REACH_PX, ry0 = gy0 - MAX_REACH_PX, RW = S + 2 * MAX_REACH_PX;
		const grass = new Uint8Array(RW * RW), water = new Uint8Array(RW * RW), outside = new Uint8Array(RW * RW);
		let any = false;
		const tx0 = Math.floor(rx0 / TILE), ty0 = Math.floor(ry0 / TILE), tx1 = Math.floor((rx0 + RW - 1) / TILE), ty1 = Math.floor((ry0 + RW - 1) / TILE);
		for (let ty = ty0; ty <= ty1; ty++) for (let tx = tx0; tx <= tx1; tx++) {
			const off = tx < 0 || ty < 0 || tx >= M.w || ty >= M.h;
			const m = off ? null : maskOf(M.cells[ty * M.w + tx]), wm = off ? null : waterOf(ty * M.w + tx);
			if (m) any = true;
			for (let y = 0; y < TILE; y++) {
				const ry = ty * TILE + y - ry0;
				if (ry < 0 || ry >= RW) continue;
				for (let x = 0; x < TILE; x++) {
					const rx = tx * TILE + x - rx0;
					if (rx < 0 || rx >= RW) continue;
					const r = ry * RW + rx, i = y * TILE + x;
					if (off) outside[r] = 1;
					else if (m && m[i]) grass[r] = m[i];
					else if (wm && wm[i]) water[r] = 1;
				}
			}
		}
		const C = { cx, cy, gx0, gy0, empty: false, canvas: null, key: null, D: null };
		C.grass = new Uint8Array(S * S); C.water = new Uint8Array(S * S); C.dg = new Float32Array(S * S).fill(DIST_CAP); C.dn = new Float32Array(S * S);
		let toGrass = null, toBare = null;
		if (any) {
			// close the grass mask over holes and notches up to HOLE_CLOSE_PX (dilate, then erode): the bare specks inside a
			// field would otherwise read as round dents, and a stair-stepped edge as steps
			const R = HOLE_CLOSE_PX * CHAMFER_STRAIGHT, raw = chamfer(grass, RW, RW), notDil = new Uint8Array(RW * RW);
			for (let i = 0; i < notDil.length; i++) notDil[i] = raw[i] > R ? 1 : 0;
			const toNotDil = chamfer(notDil, RW, RW);
			for (let i = 0; i < grass.length; i++) if (!grass[i] && !water[i] && toNotDil[i] > R) grass[i] = 1;
			toGrass = chamfer(grass, RW, RW);
			const bare = new Uint8Array(RW * RW);
			for (let i = 0; i < bare.length; i++) bare[i] = grass[i] ? 0 : 1;
			toBare = chamfer(bare, RW, RW);
		}
		for (let y = 0; y < S; y++) for (let x = 0; x < S; x++) {
			const r = (y + MAX_REACH_PX) * RW + x + MAX_REACH_PX, o = y * S + x;
			C.grass[o] = grass[r];
			C.water[o] = water[r] || outside[r];
			if (any) { C.dg[o] = Math.min(DIST_CAP, toGrass[r] / CHAMFER_STRAIGHT); C.dn[o] = Math.min(DIST_CAP, toBare[r] / CHAMFER_STRAIGHT); }
		}
		// drifts against objects: the distance to the nearest object base px (the art's ground contact, baseOf)
		const bseed = new Int32Array(RW * RW);   // the owning display id per base px (its bank shade is per object)
		let anyBase = false;
		for (const o of GrassSim.objectsIn({ x0: rx0, y0: ry0, x1: rx0 + RW, y1: ry0 + RW })) {
			const B = baseOf(o);
			if (!B) continue;
			const ox = o.x * TILE + o.frame.pivot_x - rx0, oy = o.y * TILE + o.frame.pivot_y - ry0;
			for (let ax = 0; ax < B.w; ax++) {
				const yb = B.bottom[ax];
				if (yb < 0) continue;
				for (let r = 0; r < BASE_ROWS; r++) {
					const X = ox + ax, Y = oy + yb - r;
					if (X >= 0 && Y >= 0 && X < RW && Y < RW) { bseed[Y * RW + X] = o.d || 1; anyBase = true; }
				}
			}
		}
		C.db = new Float32Array(S * S).fill(DIST_CAP);
		C.bo = new Int32Array(S * S);
		if (anyBase) {
			const toBase = chamferOwned(bseed, RW, RW);
			for (let y = 0; y < S; y++) for (let x = 0; x < S; x++) {
				const r = (y + MAX_REACH_PX) * RW + x + MAX_REACH_PX;
				C.db[y * S + x] = Math.min(DIST_CAP, toBase.d[r] / CHAMFER_STRAIGHT);
				C.bo[y * S + x] = toBase.own[r];
			}
		}
		C.buildMs = performance.now() - t0;
		return C;
	}
	// ---- an object's base (snow.md sect. 4 "drifts against objects"): per art column, the lowest opaque px when it lands
	// on the ground inside the column's front-most footprint tile (so a canopy or an overhanging eave high above is not a
	// base), and whether it is on the camera-facing front edge (the footprint's lower outline). Cached per display id.
	const bases = new Map();
	function baseOf(o) {
		if (o.category === DECAL_CATEGORY) return null;
		if (bases.has(o.d)) return bases.get(o.d);
		const art = artOf(o.d);
		let B = null;
		if (art) {
			const fp = o.footprint == null ? [[0, 0]] : o.footprint, w = art.w, h = art.h;
			const fpBottom = new Int16Array(w).fill(-1);   // per column: the footprint's lowest ground row (art px)
			for (const [dx, dy] of fp) {
				const ax0 = dx * TILE - o.frame.pivot_x, ay1 = dy * TILE - o.frame.pivot_y + TILE - 1;
				for (let ax = Math.max(0, ax0); ax < Math.min(w, ax0 + TILE); ax++) fpBottom[ax] = Math.max(fpBottom[ax], ay1);
			}
			const bottom = new Int16Array(w).fill(-1), front = new Uint8Array(w);
			let any = false;
			for (let ax = 0; ax < w; ax++) {
				if (fpBottom[ax] < 0) continue;
				let yb = -1;
				for (let y = h - 1; y >= 0; y--) if (art.px[(y * w + ax) * 4 + 3] >= BASE_ALPHA) { yb = y; break; }
				if (yb < 0 || yb < fpBottom[ax] - TILE - BASE_SLACK_PX || yb > fpBottom[ax] + BASE_SLACK_PX) continue;
				bottom[ax] = yb; any = true;
				front[ax] = yb >= fpBottom[ax] - FRONT_SLACK_PX ? 1 : 0;
			}
			if (any) B = { w, h, bottom, front };
		}
		bases.set(o.d, B);
		return B;
	}
	// the snow mound standing in front of an object's base (user, 2026-12-08: "make the snow sit actually in front of the
	// building not just painted frost"): a heightfield strip along the front base, drawn after the object in its depth
	// slot so it hides the wall's foot and pillar feet and a body in front still covers it. Per base column a height
	// (wavy, lumpy crest), a lit top band, a darker blue-leaning front face, contact shadow on the wall above the crest,
	// the wall's own light side shading it, and a feathered foot that meets the ground bank. A short run of base columns
	// (a pillar or post foot) gets a dome: high at its front, falling round its sides. Canvas CAP_PAD px larger.
	function baseLip(o, D) {
		const c = P.c;
		if (!c || D <= 0 || tier().flat || c.wrap_height <= 0) return null;
		const B = baseOf(o);
		if (!B) return null;
		const key = [o.d, D.toFixed(3), c.wrap_height, c.depth_px, c.bank_height, edgeKey(), P.tintKey].join("|");
		const e = M.lipCanvases.get(o.d);
		if (e && e.key === key) return e.canvas;
		const art = artStats(artOf(o.d)), w = B.w, W = w + 2 * CAP_PAD, H = B.h + 2 * CAP_PAD, E = edgeParams(c);
		const canvas = document.createElement("canvas");
		canvas.width = W; canvas.height = H;
		const g = canvas.getContext("2d"), img = g.createImageData(W, H), out = img.data, seed = o.d * 17 + 5;
		const full = Math.min(MOUND_MAX_PX * E.height, c.wrap_height * D * c.depth_px * (1 + c.bank_height) * Math.min(1, B.h / LIP_FULL_ART_PX));
		const ref = globalRef(art), crestY = new Float32Array(w), heights = new Float32Array(w);
		// segments of neighbouring base columns: a narrow one is a post foot (dome), a wide one a wall (rounded ends only
		// where the base really ends, never at a step in the art's bottom: that drew teeth)
		for (let a0 = 0; a0 < w;) {
			if (B.bottom[a0] < 0) { a0++; continue; }
			let a1 = a0 + 1;
			while (a1 < w && B.bottom[a1] >= 0) a1++;
			const len = a1 - a0, post = len <= MOUND_POST_PX, raw = new Float32Array(len);
			for (let ax = a0; ax < a1; ax++) {
				const i = ax - a0 + 0.5;
				const shape = post ? Math.sqrt(Math.sin(Math.PI * i / len)) : SnowCore.ease(Math.min(i, len - i) / MOUND_END_PX);
				// one broad wave plus a faint finer one: a soft crest, never per-column streaks
				const crest = SnowCore.valueNoise(ax / MOUND_WAVE_PX, 0.5, seed) * (1 - MOUND_FINE_SHARE) + SnowCore.valueNoise(ax / (MOUND_WAVE_PX * MOUND_FINE_SCALE), 3.5, seed) * MOUND_FINE_SHARE;
				const lump = 1 + E.wave * (crest - 0.5) * 2 * LIP_WAVE;
				heights[ax] = Math.min(full, full * (B.front[ax] ? 1 : LIP_SIDE_SHARE) * shape * lump);   // capped before smoothing
				raw[ax - a0] = B.bottom[ax] + 1 - heights[ax];
			}
			// the crest line averaged along the segment: the art's stair-stepped bottom and its front/side switches become
			// one smooth, gently wavy line
			for (let ax = a0; ax < a1; ax++) {
				let s = 0, m = 0;
				for (let j = Math.max(a0, ax - MOUND_SMOOTH_PX); j <= Math.min(a1 - 1, ax + MOUND_SMOOTH_PX); j++) { s += raw[j - a0]; m++; }
				crestY[ax] = s / m;
			}
			a0 = a1;
		}
		const at = (x, y) => (y < -CAP_PAD || y >= B.h + CAP_PAD ? -1 : ((y + CAP_PAD) * W + x + CAP_PAD) * 4);
		const onWall = (x) => (y) => (y >= 0 && y < B.h && art.px[(y * w + x) * 4 + 3] ? at(x, y) : -1);
		for (let ax = 0; ax < w; ax++) {
			const yb = B.bottom[ax], top = Math.max(crestY[ax], yb + 1 - MOUND_MAX_PX * E.height * MOUND_OVER_CAP), h = yb + 1 - top;
			if (yb < 0 || h < LIP_MIN_PX) continue;
			// the wall's own shade side darkens the mound a little (its shadow side stays a shadow side)
			const base = (y) => (y >= 0 && y < B.h && art.px[(y * w + ax) * 4 + 3] ? 1 - LIP_ART_SHARE + LIP_ART_SHARE * Math.min(1, art.mean[y * w + ax] / ref) : 1);
			edgeStrip(out, at, ax, top, yb + 1, EDGE_UP, base, onWall(ax), E, { foot: MOUND_FOOT_PX, strength: Math.min(1, h / LIP_LINE_FULL_PX) });
		}
		g.putImageData(img, 0, 0);
		M.lipCanvases.set(o.d, { key, canvas });
		return canvas;
	}
	// a px's share of the level from where it lies: grass (eased in from the edge), water none, any other ground the
	// thin blanket b, with the step-down from the grass: step_count soft terraces over step_reach tiles, each edge
	// feathered and wandering with noise (thick edge .. medium .. down onto the blanket)
	// coverShare's step edge at the px it last ran for (0..1): the narrow shade at the top of a riser
	let stepEdgeLast = 0;
	// which way a step edge faces in screen space: -1 away from the camera (the top of the screen) .. 1 toward it, the
	// direction the distance from the grass grows
	function facingDown(C, o) {
		const x = o % S, y = (o / S) | 0, r = STEP_FACING_REACH_PX;
		const at = (ax, ay) => C.dg[Math.max(0, Math.min(S - 1, ay)) * S + Math.max(0, Math.min(S - 1, ax))];
		const gx = at(x + r, y) - at(x - r, y), gy = at(x, y + r) - at(x, y - r), len = Math.hypot(gx, gy);
		return len > STEP_FACING_FLOOR ? gy / len : 0;
	}
	function coverShare(C, o, c, b) {
		stepEdgeLast = 0;
		if (C.water[o]) return 0;
		if (C.grass[o]) return c.edge_light + (1 - c.edge_light) * SnowCore.ease(C.dn[o] / EDGE_SOFT_PX);
		const top = Math.max(b, c.edge_light), reach = c.step_reach * TILE, dg = C.dg[o];
		const feather = Math.max(0, c.step_feather === undefined ? STEP_FEATHER_DEFAULT : c.step_feather);
		if (reach <= 0 || dg >= reach + STEP_NOISE_PX + feather * (1 + STEP_GRAIN)) return b;
		const edgeW = Math.max(0, c.step_edge_px === undefined ? STEP_EDGE_PX_DEFAULT : c.step_edge_px);
		const wx = C.gx0 + o % S, wy = C.gy0 + ((o / S) | 0), seed = M.seed + STEP_SALT;
		const n = (1 - STEP_NOISE_FINE_SHARE) * SnowCore.valueNoise(wx / STEP_NOISE_SCALE, wy / STEP_NOISE_SCALE, seed)
			+ STEP_NOISE_FINE_SHARE * SnowCore.valueNoise(wx * STEP_NOISE_FINE / STEP_NOISE_SCALE, wy * STEP_NOISE_FINE / STEP_NOISE_SCALE, seed + 1);
		// the feather's grain: a fine per-px jitter of the distance, so each riser ends in a broken, thinning fringe
		const grain = feather > 0 ? (SnowCore.valueNoise(wx * STEP_GRAIN_FREQ, wy * STEP_GRAIN_FREQ, seed + 2) - 0.5) * 2 * feather * STEP_GRAIN : 0;
		const d = Math.max(0, dg + (2 * n - 1) * STEP_NOISE_PX + grain);
		// the step edge wanders with the risers' coarse noise only: their grain and fine wiggle would scratch a line
		const nCoarse = SnowCore.valueNoise(wx / STEP_NOISE_SCALE, wy / STEP_NOISE_SCALE, seed);
		const dEdge = Math.max(0, dg + (2 * nCoarse - 1) * STEP_NOISE_PX);
		// a riser facing the camera shows its face, so its edge is the thick line; one facing away shows only its lip
		// (user, 2026-12-08: "the thicker line needs to be the edge facing the camera, the thinner line being away")
		const front = c.step_edge_front === undefined ? STEP_EDGE_FRONT_DEFAULT : c.step_edge_front;
		const back = c.step_edge_back === undefined ? STEP_EDGE_BACK_DEFAULT : c.step_edge_back;
		const facing = edgeW > 0 && top > b ? SnowCore.ease(0.5 + 0.5 * facingDown(C, o)) : 0;
		const w = edgeW * (back + (front - back) * facing);
		const crisp = Math.max(STEP_CRISP_LOW, Math.min(0.5, c.step_edge_crisp === undefined ? STEP_EDGE_CRISP_DEFAULT : c.step_edge_crisp));
		const peak = 0.5 + (crisp - 0.5) * facing;
		const N = Math.max(1, Math.round(c.step_count)), tw = reach / N;
		// each terrace's riser eases over its last STEP_SOFT, widened by the feather on both sides; the outer risers widen
		// most (round 4, user: "a bit more faded so it doesn't have a harsh edge"). Feather 0 is round 3's step exactly
		let steps = 0, edge = 0;
		for (let j = 1; j <= N; j++) {
			const fw = feather * (STEP_FEATHER_INNER + (1 - STEP_FEATHER_INNER) * j / N), r0 = (j - STEP_SOFT) * tw - fw;
			steps += SnowCore.ease((d - r0) / (STEP_SOFT * tw + 2 * fw));
			// the step edge, at the first riser only (one per change in elevation): a sine-squared bump 2 x its width wide,
			// starting half its width above where the snow starts to drop and peaking at `peak` of its span
			if (j === 1 && w > 0) {
				const t = (dEdge - r0 + w * 0.5) / (2 * w);
				const u = t < peak ? 0.5 * t / peak : 0.5 + 0.5 * (t - peak) / (1 - peak);
				if (t > 0 && t < 1) edge = Math.max(edge, Math.sin(Math.PI * u) ** 2);
			}
		}
		if (top > b) stepEdgeLast = edge;
		return b + (top - b) * Math.max(0, 1 - steps / N);
	}
	// the grass bake's clump dome and bald grow under a chunk (sim.js holds them per chunk as colour.tintIn), or null
	function tinOf(C) {
		const G = GrassSim.chunk(C.cx, C.cy), col = G && G.colour;
		if (!col || !col.tintIn) return null;
		return { x0: col.x0, y0: col.y0, w: col.w, h: col.h, grow: col.tintIn.grow, dome: col.tintIn.dome };
	}
	// snow on grass at a px: bald ground holds less, a clump's dome carries a mound (the same terms the blade cut reads)
	function clumpHold(T, wx, wy) {
		if (!T) return 1;
		const x = Math.max(0, Math.min(T.w - 1, wx - T.x0)), y = Math.max(0, Math.min(T.h - 1, wy - T.y0)), q = y * T.w + x;
		const grow = T.grow[q], dome = T.dome[q];
		return SnowCore.holdOf(Number.isNaN(grow) ? 1 : grow) * SnowCore.moundOf(dome > 0 ? dome : 0);
	}
	let SHARE = null, SHARE_TMP = null, BANK = null;
	// a box blur of radius SHARE_BLUR_RADIUS along one axis of an S x S grid: step 1 = rows, step S = columns (edges clamp)
	function boxBlur(src, dst, step, lineStep, radius) {
		const r = radius || SHARE_BLUR_RADIUS, norm = 1 / (2 * r + 1);
		for (let line = 0; line < S; line++) {
			const base = line * lineStep;
			let sum = 0;
			for (let k = -r; k <= r; k++) sum += src[base + Math.max(0, Math.min(S - 1, k)) * step];
			for (let i = 0; i < S; i++) {
				dst[base + i * step] = sum * norm;
				sum += src[base + Math.min(S - 1, i + r + 1) * step] - src[base + Math.max(0, i - r) * step];
			}
		}
	}
	// the chunk's depth grid (px) at the current params
	function depthGrid(C) {
		const c = P.c, T = tier(), D = C.D || (C.D = new Float32Array(S * S)), lvl = P.level * c.depth_px;
		const SH = SHARE || (SHARE = new Float32Array(S * S)), TMP = SHARE_TMP || (SHARE_TMP = new Float32Array(S * S));
		const b = P.level > 0 ? Math.min(1, P.blanket / P.level) : 0;   // the blanket as a share of the level
		const E = C.E || (C.E = new Float32Array(S * S));
		for (let o = 0; o < S * S; o++) { SH[o] = lvl > 0 ? coverShare(C, o, c, b) : 0; E[o] = lvl > 0 ? stepEdgeLast : 0; }
		for (let k = 0; k < SHARE_BLUR_PASSES; k++) { boxBlur(SH, TMP, 1, S); boxBlur(TMP, SH, S, 1); }
		// the step edge only loses its grain speckle: a wider blur would widen it back into a band
		for (let k = 0; k < SHARE_BLUR_PASSES; k++) { boxBlur(E, TMP, 1, S, STEP_EDGE_BLUR_RADIUS); boxBlur(TMP, E, S, 1, STEP_EDGE_BLUR_RADIUS); }
		// the risers' share of the slope shading: the surface keeps the drift's relief in full and the share's at step_shade
		const riserKeep = 1 - Math.max(0, Math.min(1, c.step_shade === undefined ? STEP_SHADE_DEFAULT : c.step_shade));
		let n = 0.5, lastKey = -1;
		const BK = BANK || (BANK = new Float32Array(S * S));
		BK.fill(0);
		const tin = C.tin, Hs = C.Hs || (C.Hs = new Float32Array(S * S)), bankW = c.bank_width * TILE * (BANK_W_BASE + BANK_W_GROW * P.level);   // deeper snow widens the bank; the crest stays capped
		for (let y = 0; y < S; y++) for (let x = 0; x < S; x++) {
			const o = y * S + x, share = SH[o];
			if (share <= 0.002 || C.water[o]) { D[o] = 0; Hs[o] = 0; continue; }
			const wx = C.gx0 + x, wy = C.gy0 + y, hold = C.grass[o] ? clumpHold(tin, wx, wy) : 1;
			const thin = C.grass[o] ? SnowCore.thinOf(wx, wy, M.seed) : 1;
			let drift = 1;
			if (!T.flat) {
				const tx = Math.floor(wx / T.texel), ty = Math.floor(wy / T.texel), k = ty * 65536 + tx;
				if (k !== lastKey) { n = SnowCore.drift((tx + 0.5) * T.texel, (ty + 0.5) * T.texel, c.drift_scale, M.seed); lastKey = k; }
				drift = SnowCore.driftFactor(n, c.drift_strength);
			}
			// the surface the shading reads: no thin patches (they show, never dent). Its slope is the drift's
			// lvl * share * grad(hold * drift) in full plus lvl * (hold * drift - riserKeep) * grad(share): the risers at step_shade
			Hs[o] = lvl * share * (hold * drift - riserKeep);
			D[o] = lvl * share * hold * drift * thin;
			const db = C.db[o];
			if (db < bankW) {
				// a drift banked against an object's base: deepest at it, easing out over bank_width, a little uneven
				const uneven = T.flat ? 0 : c.unevenness * (SnowCore.valueNoise(wx / BANK_NOISE_PX, wy / BANK_NOISE_PX, M.seed + BANK_SALT) - 0.5) * 2;
				const bank = lvl * c.bank_height * (1 - db / bankW) * (1 - db / bankW) * (1 + uneven * 0.5) * (BANK_ROAD_SHARE + (1 - BANK_ROAD_SHARE) * Math.min(1, share));
				BK[o] = bank * bankShadeOf(C.bo[o]); D[o] += bank;   // the shading share is per object; the depth counts in full
			}
		}
		// the shading surface is smoothed wide: an edge or a terrace reads as a soft bank, never an outline
		for (let k = 0; k < SURFACE_BLUR_PASSES; k++) { boxBlur(Hs, TMP, 1, S, SURFACE_BLUR_RADIUS); boxBlur(TMP, Hs, S, 1, SURFACE_BLUR_RADIUS); }
		// the bank joins the surface after the blur: it is smooth already, and blurring it against the bare floor under the
		// object pulled its crest away from the wall (a lit gap, then a shaded stripe floating in front)
		// a light blur of its own only irons out the distance field's stair steps
		for (let k = 0; k < SURFACE_BLUR_PASSES; k++) { boxBlur(BK, TMP, 1, S, BANK_BLUR_RADIUS); boxBlur(TMP, BK, S, 1, BANK_BLUR_RADIUS); }
		for (let o = 0; o < S * S; o++) Hs[o] += BK[o];
		return D;
	}
	// the step edge at map px (x, y) from a held chunk at the current params (0 when not held yet)
	function baseEdge(x, y) {
		if (!M.ready || x < 0 || y < 0 || x >= M.W || y >= M.H) return 0;
		const C = chunks.get(keyOf((x / CHUNK_PX) | 0, (y / CHUNK_PX) | 0));
		if (!C || !C.E || C.key !== P.key) return 0;
		return C.E[(y - C.gy0) * S + (x - C.gx0)];
	}
	// the smoothed shading surface at map px (x, y) from a held chunk at the current params (0 when not held yet)
	function baseSurface(x, y) {
		if (!M.ready || x < 0 || y < 0 || x >= M.W || y >= M.H) return 0;
		const C = chunks.get(keyOf((x / CHUNK_PX) | 0, (y / CHUNK_PX) | 0));
		if (!C || !C.Hs || C.key !== P.key) return 0;
		return C.Hs[(y - C.gy0) * S + (x - C.gx0)];
	}
	const clampSlope = (v, max) => (v < -max ? -max : v > max ? max : v);
	// one px's RGBA from its depth h and slopes hx, hy (px / px, already clamped by the caller); packed: how pressed it is
	// floor: the thin blanket's opacity off grass (dustFloor), so a road reads evenly dusted, not speckled
	// edge: the step edge here (0..1, depthGrid's E), a light-independent shade
	function shadePx(h, hx, hy, wx, wy, out, i, flat, packed, floor, edge) {
		const c = P.c;
		if (h <= 0) { out[i + 3] = 0; return; }
		const grainN = flat ? 0 : SnowCore.hash(wx, wy, GRAIN_SALT);
		const cover = Math.max(floor || 0, SnowCore.clamp01((h - grainN * c.grain * c.cover_px * GRAIN_BREAKUP) / c.cover_px));
		if (cover <= 0) { out[i + 3] = 0; return; }
		let s = FLAT_TONE, tone = 1;
		if (!flat) {
			// low contrast: a slope away from the light shades soft blue-grey, one toward it brightens only a little (no
			// rim highlights), and thin snow takes almost no shading (no outlines where it feathers out)
			const thick = SnowCore.clamp01(h / (c.cover_px * THICK_SHADE_COVERS));
			const lit = -(hx * P.lx + hy * P.ly) * thick;
			const edgeShade = (edge || 0) * thick * (c.step_edge_shade === undefined ? STEP_EDGE_SHADE_DEFAULT : c.step_edge_shade);
			s = Math.max(SHADE_MIN, Math.min(SHADE_MAX, 1 + c.shade * SHADE_GAIN * (lit > 0 ? lit * BRIGHT_SHARE : lit) - (packed || 0) * PACKED_DARKEN - edgeShade));
			tone = 1 + (SnowCore.hash(wx, wy, TONE_SALT) - 0.5) * c.grain * GRAIN_TONE;
		}
		const k = s * tone * (1 - THIN_TONE + THIN_TONE * SnowCore.clamp01(h / (c.cover_px * 3)));
		const blue = Math.max(s < 1 ? (1 - s) / (1 - SHADE_MIN) * SHADOW_BLUE : 0, (packed || 0) * PACKED_BLUE);
		out[i] = (SNOW_RGB[0] + (SHADOW_RGB[0] - SNOW_RGB[0]) * blue) * k;
		out[i + 1] = (SNOW_RGB[1] + (SHADOW_RGB[1] - SNOW_RGB[1]) * blue) * k;
		out[i + 2] = (SNOW_RGB[2] + (SHADOW_RGB[2] - SNOW_RGB[2]) * blue) * k;
		out[i + 3] = cover * MAX_ALPHA * 255;
	}
	// the thin blanket's opacity floor off grass: reached at DUST_FULL_PX of snow, scaled by blanket_opacity
	function dustFloor(h, grass) { return grass || h <= 0 ? 0 : P.c.blanket_opacity * SnowCore.ease(h / DUST_FULL_PX); }
	let lastBaking = 0;
	function renderChunk(C) {
		C.tin = tinOf(C);
		const D = depthGrid(C), T = tier(), H = C.Hs;
		if (!C.canvas) { C.canvas = document.createElement("canvas"); C.canvas.width = C.canvas.height = CHUNK_PX; }
		const g = C.canvas.getContext("2d"), img = g.createImageData(CHUNK_PX, CHUNK_PX), px = img.data;
		for (let y = 0; y < CHUNK_PX; y++) for (let x = 0; x < CHUNK_PX; x++) {
			const o = (y + GRID_MARGIN) * S + x + GRID_MARGIN;
			const h = D[o];
			if (h <= 0) continue;
			shadePx(h, clampSlope((H[o + 1] - H[o - 1]) * 0.5, SLOPE_MAX), clampSlope((H[o + S] - H[o - S]) * 0.5, SLOPE_MAX), C.gx0 + x + GRID_MARGIN, C.gy0 + y + GRID_MARGIN, px, (y * CHUNK_PX + x) * 4, T.flat, 0, dustFloor(h, C.grass[o]), C.E[o]);
		}
		g.putImageData(img, 0, 0);
		C.key = P.key;
	}
	function chunkAt(cx, cy, build) {
		const k = keyOf(cx, cy);
		let C = chunks.get(k);
		if (!C && build) {
			C = buildChunk(cx, cy);
			chunks.set(k, C);
			while (chunks.size > MAX_CHUNKS) chunks.delete(chunks.keys().next().value);
		}
		return C || null;
	}
	// base depth in px at map px (x, y), from a held chunk at the current params (0 when not held yet)
	function baseDepth(x, y) {
		if (!M.ready || x < 0 || y < 0 || x >= M.W || y >= M.H) return 0;
		const C = chunks.get(keyOf((x / CHUNK_PX) | 0, (y / CHUNK_PX) | 0));
		if (!C || C.empty || !C.D || C.key !== P.key) return 0;
		return C.D[(y - C.gy0) * S + (x - C.gx0)];
	}
	function onGrass(x, y) {
		const C = chunks.get(keyOf((x / CHUNK_PX) | 0, (y / CHUNK_PX) | 0));
		return !!(C && !C.empty && C.grass[(y - C.gy0) * S + (x - C.gx0)]);
	}

	// ---- the disturbance field ----
	const F = {};
	function resetField() {
		const ts = P.c ? tier().field : 2;
		Object.assign(F, { ts, p0: new Float32Array(FIELD_N * FIELD_N), pt: new Float32Array(FIELD_N * FIELD_N), r0: new Float32Array(FIELD_N * FIELD_N),
			rt: new Float32Array(FIELD_N * FIELD_N), own: new Int32Array(FIELD_N * FIELD_N).fill(-1), blocks: new Map() });
	}
	const refillMs = () => P.c.refill_s * 1000;
	function fieldValue(a0, at, i, now) {
		const age = now - at[i], R = refillMs();
		return age >= R ? 0 : a0[i] * SnowCore.ease(1 - age / R);
	}
	function texelValues(tx, ty, now, out) {
		const i = (ty & FIELD_MASK) * FIELD_N + (tx & FIELD_MASK);
		if (F.own[i] !== ty * 65536 + tx) { out[0] = 0; out[1] = 0; return; }
		out[0] = fieldValue(F.p0, F.pt, i, now); out[1] = fieldValue(F.r0, F.rt, i, now);
	}
	const TV = [0, 0], SAMPLE = [0, 0];
	// bilinear press / ridge at map px (x, y)
	function sample(x, y, now) {
		const ts = F.ts, fx = x / ts - 0.5, fy = y / ts - 0.5, tx = Math.floor(fx), ty = Math.floor(fy), ax = fx - tx, ay = fy - ty;
		let p = 0, r = 0;
		for (let k = 0; k < 4; k++) {
			const dx = k & 1, dy = k >> 1, w = (dx ? ax : 1 - ax) * (dy ? ay : 1 - ay);
			if (w <= 0) continue;
			texelValues(tx + dx, ty + dy, now, TV);
			p += TV[0] * w; r += TV[1] * w;
		}
		SAMPLE[0] = p; SAMPLE[1] = r;
		return SAMPLE;
	}
	function stampTexel(tx, ty, press, ridge, now) {
		if (tx < 0 || ty < 0) return;
		const i = (ty & FIELD_MASK) * FIELD_N + (tx & FIELD_MASK), key = ty * 65536 + tx;
		if (F.own[i] !== key) { F.own[i] = key; F.p0[i] = 0; F.pt[i] = -1e9; F.r0[i] = 0; F.rt[i] = -1e9; }
		if (press > 0) { const cur = fieldValue(F.p0, F.pt, i, now); if (press >= cur) { F.p0[i] = press; F.pt[i] = now; } }
		if (ridge > 0) { const cur = fieldValue(F.r0, F.rt, i, now); if (ridge >= cur) { F.r0[i] = ridge; F.rt[i] = now; } }
	}
	function markBlocks(x0, y0, x1, y1, now) {
		const until = now + refillMs(), m = TRAIL_FEATHER_REACH_PX;   // the feather reads marks this far away: their blocks redraw too
		x0 -= m; y0 -= m; x1 += m; y1 += m;
		for (let by = Math.floor(y0 / BLOCK_PX); by <= Math.floor(y1 / BLOCK_PX); by++) for (let bx = Math.floor(x0 / BLOCK_PX); bx <= Math.floor(x1 / BLOCK_PX); bx++) F.blocks.set(by * 65536 + bx, until);
	}
	// a footprint at map px (x, y), its long axis along (dx, dy)
	// deep: a print inside a trail (presses through to the ground); otherwise a light-snow print
	function stampFoot(x, y, dx, dy, now, deep, footLen, footWidth) {
		if (tier().flat) return;
		const FL = footLen || FOOT_LEN, FW = footWidth || FOOT_WIDTH;
		const ts = F.ts, r = FL + STAMP_EDGE, depth = deep ? FOOT_IN_TRAIL : FOOT_DEPTH;
		for (let ty = Math.floor((y - r) / ts); ty <= Math.floor((y + r) / ts); ty++) for (let tx = Math.floor((x - r) / ts); tx <= Math.floor((x + r) / ts); tx++) {
			const px = (tx + 0.5) * ts - x, py = (ty + 0.5) * ts - y, u = px * dx + py * dy, v = -px * dy + py * dx;
			const q = Math.sqrt((u / FL) ** 2 + (v / FW) ** 2);
			if (q < 1) stampTexel(tx, ty, depth * SnowCore.ease(1 - q), 0, now);   // a soft oval dent, no rim
		}
		markBlocks(x - r - ts, y - r - ts, x + r + ts, y + r + ts, now);
	}
	// a furrow along the walked path from (x0, y0) to (x1, y1) (called every frame, so it curves as the walker turns): a
	// soft wall that wanders in width, a low rounded shoulder of pushed snow, and now and then a kicked-up crumb
	function stampTrail(x0, y0, x1, y1, now) {
		if (tier().flat) return;
		const thin = P.intensity < TRAIL_THIN_BELOW, half0 = TRAIL_HALF * (thin ? TRAIL_THIN_SHARE : 1), shoulder = thin ? 0 : SHOULDER_W;
		const ts = F.ts, reach = half0 * (1 + TRAIL_WOBBLE) + TRAIL_WALL / 2 + shoulder, sx = x1 - x0, sy = y1 - y0, len2 = sx * sx + sy * sy || 1;
		const bx0 = Math.min(x0, x1) - reach, by0 = Math.min(y0, y1) - reach, bx1 = Math.max(x0, x1) + reach, by1 = Math.max(y0, y1) + reach;
		for (let ty = Math.floor(by0 / ts); ty <= Math.floor(by1 / ts); ty++) for (let tx = Math.floor(bx0 / ts); tx <= Math.floor(bx1 / ts); tx++) {
			const px = (tx + 0.5) * ts, py = (ty + 0.5) * ts;
			const t = Math.max(0, Math.min(1, ((px - x0) * sx + (py - y0) * sy) / len2));
			const d = Math.hypot(px - (x0 + sx * t), py - (y0 + sy * t));
			const half = half0 * (1 + TRAIL_WOBBLE * (2 * SnowCore.valueNoise(px / TRAIL_WOBBLE_SCALE, py / TRAIL_WOBBLE_SCALE, M.seed + TRAIL_SALT) - 1));
			const press = P.c.trail_depth * SnowCore.ease((half + TRAIL_WALL / 2 - d) / TRAIL_WALL);
			const u = (d - half - TRAIL_WALL / 2) / shoulder;
			const ridge = shoulder > 0 && u > -0.5 && u < 1 ? 0.5 * (1 + Math.cos(Math.PI * (u - 0.25) / 0.75)) : 0;
			if (press > 0.002 || ridge > 0.002) stampTexel(tx, ty, press, ridge, now);
		}
		// crumbs: single soft bumps scattered a little past the furrow
		const len = Math.sqrt(len2);
		if (!thin && Math.random() < len * CRUMBS_PER_PX) {
			const side = Math.random() < 0.5 ? -1 : 1, off = half0 * (0.6 + Math.random() * (CRUMB_SPREAD - 0.6)), t = Math.random();
			const cx = x0 + sx * t - sy / len * off * side, cy = y0 + sy * t + sx / len * off * side;
			stampTexel(Math.floor(cx / ts), Math.floor(cy / ts), 0, CRUMB_RIDGE, now);
		}
		markBlocks(bx0 - ts, by0 - ts, bx1 + ts, by1 + ts, now);
	}
	// a walker's leg shape pressed in at map px (x, y) (called every frame along the walked path, so the furrow is the union of
	// the legs' shapes as they swing): shape = { x0, y0, w, h, press, ridge } on a 1 px grid round the feet (app.js legShape)
	function stampShape(x, y, shape, now) {
		if (tier().flat) return;
		const ts = F.ts, depth = P.c.trail_depth, X0 = x + shape.x0, Y0 = y + shape.y0;
		for (let ty = Math.floor(Y0 / ts); ty <= Math.floor((Y0 + shape.h) / ts); ty++) for (let tx = Math.floor(X0 / ts); tx <= Math.floor((X0 + shape.w) / ts); tx++) {
			const sx = Math.floor((tx + 0.5) * ts - X0), sy = Math.floor((ty + 0.5) * ts - Y0);
			if (sx < 0 || sy < 0 || sx >= shape.w || sy >= shape.h) continue;
			const i = sy * shape.w + sx, press = shape.press[i] * depth, ridge = shape.ridge[i];
			if (press > 0.002 || ridge > 0.002) stampTexel(tx, ty, press, ridge, now);
		}
		markBlocks(X0 - ts, Y0 - ts, X0 + shape.w + ts, Y0 + shape.h + ts, now);
	}
	// a disturbed block: the base slopes clamped as the chunk's, the disturbance's own slopes clamped far wider (a print or a
	// trail wall must read), and pressed snow a little darker
	const TRAIL_FEATHER_DEFAULT = 2, TRAIL_FEATHER_STEP = 0.75, TRAIL_FEATHER_REACH_PX = 7;   // 7 = the slider's 8 px x 0.75, rounded up
	const BLOCK_N = (BLOCK_PX + 2) * (BLOCK_PX + 2), FEATHER_N = (BLOCK_PX + 2 + 2 * TRAIL_FEATHER_REACH_PX) ** 2;
	const FEATHER_P = new Float32Array(FEATHER_N), FEATHER_R = new Float32Array(FEATHER_N), FEATHER_T = new Float32Array(FEATHER_N);
	const BLOCK_H = new Float32Array(BLOCK_N), BLOCK_B = new Float32Array(BLOCK_N), BLOCK_P = new Float32Array(BLOCK_N), BLOCK_S = new Float32Array(BLOCK_N);
	function renderBlock(bx, by, clip, now) {
		const x0 = bx * BLOCK_PX, y0 = by * BLOCK_PX, W2 = BLOCK_PX + 2;
		// trail_feather (round 4, user: "it shouldn't have super hard edges like this"): the marks are read through a box blur
		// of +-(TRAIL_FEATHER_STEP x feather) px, so a wall's foot and rim fall off over a few px; the stamped shape is unchanged
		const fw = Math.max(0, P.c.trail_feather === undefined ? TRAIL_FEATHER_DEFAULT : P.c.trail_feather) * TRAIL_FEATHER_STEP;
		const m = Math.min(TRAIL_FEATHER_REACH_PX, Math.round(fw)), WE = W2 + 2 * m;
		// the marks sampled once per px on the block grid plus the blur's reach, then a separable box of +-m px (every px in
		// reach counts, so a print never doubles into ghost copies)
		for (let y = 0; y < WE; y++) for (let x = 0; x < WE; x++) {
			const s = sample(x0 + x - 1 - m, y0 + y - 1 - m, now), q = y * WE + x;
			FEATHER_P[q] = s[0]; FEATHER_R[q] = s[1];
		}
		if (m > 0) for (const A of [FEATHER_P, FEATHER_R]) {
			const k = 1 / (2 * m + 1);
			for (let y = 0; y < WE; y++) {
				const row = y * WE;
				let s = 0;
				for (let x = 0; x < 2 * m + 1; x++) s += A[row + x];
				for (let x = m; x < WE - m; x++) { FEATHER_T[row + x] = s * k; if (x + m + 1 < WE) s += A[row + x + m + 1] - A[row + x - m]; }
			}
			for (let x = m; x < WE - m; x++) {
				let s = 0;
				for (let y = 0; y < 2 * m + 1; y++) s += FEATHER_T[y * WE + x];
				for (let y = m; y < WE - m; y++) { A[y * WE + x] = s * k; if (y + m + 1 < WE) s += FEATHER_T[(y + m + 1) * WE + x] - FEATHER_T[(y - m) * WE + x]; }
			}
		}
		for (let y = 0; y < W2; y++) for (let x = 0; x < W2; x++) {
			const o = y * W2 + x, wx = x0 + x - 1, wy = y0 + y - 1, d = baseDepth(wx, wy);
			BLOCK_B[o] = d; BLOCK_S[o] = baseSurface(wx, wy);
			if (d <= 0) { BLOCK_H[o] = 0; BLOCK_P[o] = 0; continue; }
			const q = (y + m) * WE + x + m, sp = FEATHER_P[q], sr = FEATHER_R[q];
			const keep = 1 - sp;
			BLOCK_H[o] = d * keep + d * RIDGE_GAIN * P.c.ridge * sr * keep;
			BLOCK_P[o] = sp;
		}
		const img = snowCtx.createImageData(BLOCK_PX, BLOCK_PX), px = img.data;
		for (let y = 0; y < BLOCK_PX; y++) for (let x = 0; x < BLOCK_PX; x++) {
			// the base slopes from the smoothed surface (as the chunk shades), plus the mark's own slopes (wider clamp: a wall reads)
			const o = (y + 1) * W2 + x + 1, H = BLOCK_H, B = BLOCK_B, Sf = BLOCK_S;
			const bxs = (B[o + 1] - B[o - 1]) * 0.5, bys = (B[o + W2] - B[o - W2]) * 0.5;
			const hx = clampSlope((Sf[o + 1] - Sf[o - 1]) * 0.5, SLOPE_MAX) + clampSlope((H[o + 1] - H[o - 1]) * 0.5 - bxs, DISTURB_SLOPE_MAX);
			const hy = clampSlope((Sf[o + W2] - Sf[o - W2]) * 0.5, SLOPE_MAX) + clampSlope((H[o + W2] - H[o - W2]) * 0.5 - bys, DISTURB_SLOPE_MAX);
			// a print on a road still shows: the dust floor lifts with the press
			shadePx(H[o], hx, hy, x0 + x, y0 + y, px, (y * BLOCK_PX + x) * 4, false, BLOCK_P[o], dustFloor(H[o], onGrass(x0 + x, y0 + y)) * (1 - BLOCK_P[o]), baseEdge(x0 + x, y0 + y));
		}
		snowCtx.putImageData(img, x0 - clip.x, y0 - clip.y);
	}

	// ---- caps: the painted mask per display id, drawn over the object at the level ----
	const CAP_SHADE_TONE = 0.76;           // cap snow on the art's darkest face reads 76 % bright, a soft blue-grey
	const CAP_REF_PERCENTILE = 0.9, CAP_REF_MIN = 0.08;   // the edge lip's lit reference: the art's 90th luminance percentile
	// the wide shade (the face map's fallback for px painted since it was measured): a masked median keeps face edges and
	// drops tile weathering
	const CAP_MEDIAN_RADIUS = 6, CAP_MEDIAN_PASSES = 2, CAP_MEDIAN_BINS = 64;
	const CAP_SHADE_RADIUS = 3, CAP_SHADE_PASSES = 2;   // then a light blur, so the face edges are soft
	const CAP_VALUE_SMOOTH = 2;            // painted values are averaged over +-2 px, so a brush seam never cuts a straight line at a dusting
	const CAP_RELIEF_RADIUS = 3, CAP_RELIEF_GAIN = 0.9, CAP_RELIEF_MAX = 0.06;   // tile rows and seams show as +-6 % relief
	const CAP_SHADE_BLUE = 0.75, CAP_TONE_MAX = 1.04;
	const CAP_PAD = 8;                     // px round a cap canvas: room for the overhang past the silhouette
	const OVERHANG_FROM = 0.12, OVERHANG_RAMP = 0.35;   // no overhang at a dusting; full from depth 0.47
	const OVERHANG_PX = 4;                 // the lip's length at overhang 1, full cover
	const OVERHANG_WAVE = 0.45, OVERHANG_WAVE_PX = 7;    // its length wanders +-45 % (x unevenness) over about 7 px
	const OVERHANG_SAG_FROM = 0.7, OVERHANG_SAG_PX = 3, OVERHANG_SAG_SCALE = 18;   // small sags at full depth
	const OVERHANG_EDGE_COV = 0.5, OVERHANG_MIN_PX = 0.6;
	const OVERHANG_THICK_SHARE = 0.5;      // half the cap's thickness shows as the overhang's side face
	const CAP_OPAQUE_SPAN = 0.15;          // cover this far past a px's value is opaque; below it the art shows through (a dusting)
	const CAP_DUST_ALPHA = 0.55;           // a fresh dusting's opacity
	const CAP_THICK_RAMP = 0.4;            // the layer reaches cap_thickness this far past a px's value
	const CAP_HARD_TAG = "hard";
	// the cap's own volume (user, 2026-12-08: "add depth to the snow on the roof ... similar to the sloped sections"): a
	// height field over the capped px, shaded by the ground snow's light and slope rule (shadePx), so fine relief is the
	// snow's own and never the art's tile rows
	// the faces carry the form now (faceMap), so the relief stays low and rounds gently: at 6 px over 12 its edge rounding
	// and column runs showed as dark halos along top edges, pits in inner corners and grey streaks (2026-12-08 review)
	const CAP_RELIEF_PX = 1.2;             // px of snow relief at full cover, in a face's middle
	const CAP_ROUND_PX = 24;               // the relief rounds down over this far from the cap's edges (ridge, eave, a wall)
	const CAP_DOWNSLOPE_LIFT = 0.35;       // a run's lower part (toward the eave) stands up to 35 % thicker than its top
	const CAP_WAVE_PX = 70, CAP_WAVE_STRETCH = 1.8, CAP_WAVE_AMP = 0.12;   // broad, gentle undulation (wider than tall)
	const CAP_WAVE_SALT = 917;
	// the relief darkens a cap by at most 3 % (the ground's floor is SHADE_MIN): two edge slopes meeting in an inner corner
	// add up, and past this they read as a dark pit (the aisle's stepped top edge)
	const CAP_RELIEF_SHADE_MIN = 0.97;
	// the roll over the eave (the lower end of each column run): the snow rounds down toward the overhang, so the eave
	// keeps the soft shaded band it had at 6 px over 12 px (2026-12-08 review: "the snow edges are great")
	const CAP_EAVE_ROLL_PX = 6, CAP_EAVE_ROLL_SPAN_PX = 12;
	const CAP_HEIGHT_SMOOTH = 4, CAP_HEIGHT_PASSES = 2;   // the height field is box-blurred over +-4 px, two passes
	// the height field is built this far past its window, so the blur never clamps inside it and a stroke's local repaint
	// matches a whole render
	const CAP_HEIGHT_MARGIN = CAP_HEIGHT_SMOOTH * CAP_HEIGHT_PASSES;
	// a mask change moves the relief this far sideways and down its whole column run: a repaint of the changed columns
	// widened by this, at full art height, matches a whole render exactly (the scene's live patch, setCap)
	const CAP_COLUMN_REACH = CAP_ROUND_PX + CAP_HEIGHT_MARGIN + 1;
	// ---- drifts against objects (snow.md sect. 4) ----
	const DECAL_CATEGORY = 4;              // flat ground decals stand in nothing
	const BASE_ALPHA = 128, BASE_ROWS = 3; // an opaque px; the bank seeds from a column's bottom 3 px
	const BASE_SLACK_PX = 10;              // a column's bottom may sit this far past its footprint tile and still be a base
	const FRONT_SLACK_PX = 24;             // within this of the footprint's lower outline, a base is on the camera-facing front
	// the bank falls as (1 - d / width)^2: steepest at the wall, so its shaded face stays attached to it; flat at the toe
	// the bank shades at a third of its height (user, 2026-12-08: "for this object specifically the shadow is too deep"):
	// its face stays soft and faintly blue and meets the mound's face without a seam; its depth still counts in full
	// Round 4: the share is per object (bank_shade in its cap entry, set in the cap editor); objects without one take
	// BANK_SHADE_DEFAULT, lighter than round 3's 0.35
	const BANK_SHADE_DEFAULT = 0.2;
	let bankShades = new Map(), bankDefault = BANK_SHADE_DEFAULT, bankVersion = 0;
	function bankShadeOf(d) { const v = bankShades.get(d); return v === undefined ? bankDefault : v; }
	function bankChanged() { bankVersion++; if (P.baseKey !== undefined) P.key = P.baseKey + "|bank" + bankVersion; }
	function setBankShades(map, fallback) { bankShades = new Map(map); bankDefault = Number.isFinite(fallback) ? fallback : BANK_SHADE_DEFAULT; bankChanged(); }
	function setBankShade(d, v) { bankShades = new Map(bankShades); bankShades.set(d, v); bankChanged(); }
	const BANK_BLUR_RADIUS = 3;            // the bank's own light smoothing in the shading surface (the ground's is 6)
	const BANK_W_BASE = 0.7, BANK_W_GROW = 0.6;   // bank width x (0.7 + 0.6 x depth): 1.3x bank_width at full depth
	const BANK_NOISE_PX = 22, BANK_ROAD_SHARE = 0.5;   // its wander scale; off grass a bank holds half its height plus half the share
	const LIP_WAVE = 0.55;                 // the crest's swing (x edge_wave)
	const LIP_SIDE_SHARE = 0.35;           // side and back edges: a dusting at the base, a third of the front lip
	const LIP_MIN_PX = 0.8;
	const LIP_FULL_ART_PX = 90;            // art shorter than this gets a proportionally smaller mound
	const LIP_ART_SHARE = 0.05;            // the wall's light side shades the mound only faintly (its foot must meet the bank)
	const LIP_LINE_FULL_PX = 4;            // the contact line reaches full strength once the mound is this tall
	const MOUND_OVER_CAP = 1.3;            // a crest averaged across a step in the base may stand up to 1.3x the cap
	const MOUND_MAX_PX = 14;               // the front mound never stands taller than this (about 12 px at 0.65)
	const MOUND_POST_PX = 26;              // a run this narrow is a pillar or post foot: it gets a dome
	const MOUND_END_PX = 5;                // a wall's mound rounds off over its last 5 px
	const MOUND_FOOT_PX = 2;               // the mound's foot feathers 2 px past the art's bottom into the ground bank
	// ---- the shared edge rule (edgeStrip) ----
	const EDGE_UP = -1, EDGE_DOWN = 1;     // a strip grows up from its anchor (a drift) or hangs down (an overhang)
	const EDGE_MIN_SPAN = 0.5;
	const EDGE_TOP_SHARE = 0.35, EDGE_TOP_TONE = 1.02;   // the upper 35 % faces the sky: lit, near white
	const EDGE_FACE_DROP = 0.14;           // edge_shade 1 = the face's lower end at 86 % (0.5 default: 93 %), leaning blue
	const EDGE_CONTACT_PX = 2, EDGE_CONTACT_TONE = 0.45, EDGE_CONTACT_ALPHA = 0.6;   // the thin contact line past the free end
	const MOUND_WAVE_PX = 16, MOUND_FINE_SCALE = 0.45, MOUND_FINE_SHARE = 0.2;   // the crest's broad wave and a faint finer one
	const MOUND_SMOOTH_PX = 6;             // the crest line is averaged over +-6 columns of its segment
	let caps = new Map(), capsVersion = 0;
	const pinned = new Map();
	function setCaps(map) { caps = map; pinned.clear(); capsVersion++; M.capCanvases && M.capCanvases.clear(); M.objCanvases && M.objCanvases.clear(); }
	// one display id's mask replaced live (the editor's unsaved strokes), or removed with null; only its caches drop
	// range: the editor's face map for this mask (capRange's result), so the scene skips measuring them again
	// rect: every art px changed since the last setCap of d (exclusive end); with the same range the cached cap is patched
	// over those columns at its next draw instead of rendered whole
	// rendered: { img, D, hard, edge } when the editor has just drawn this mask and range whole; at the scene's own inputs
	// the scene takes a copy instead of drawing it again
	function setCap(d, values, range, rect, rendered) {
		const e = M.capCanvases ? M.capCanvases.get(d) : null;
		const patch = !!(e && e.img && values && range && rect && sameRange(e.range, range) && sameOutside(e.values, values, e.img.width - 2 * CAP_PAD, rect));
		caps = new Map(caps);
		if (values) caps.set(d, values); else caps.delete(d);
		if (values && range) pinned.set(d, range); else pinned.delete(d);
		capsVersion++;
		if (patch) {
			e.range = range; e.values = values;
			e.dirty = e.dirty ? { x0: Math.min(e.dirty.x0, rect.x0), x1: Math.max(e.dirty.x1, rect.x1) } : { x0: rect.x0, x1: rect.x1 };
		} else if (M.capCanvases) {
			M.capCanvases.delete(d);
			if (values && range && rendered) adoptCap(d, values, range, rendered);
		}
		if (M.objCanvases) M.objCanvases.clear();
	}
	// two face maps that draw the same (the same object, or equal levels and face values)
	function sameRange(a, b) {
		if (a === b) return true;
		if (!a || !b || a.lo !== b.lo || a.hi !== b.hi || a.sig !== b.sig || a.glo !== b.glo || a.gspan !== b.gspan) return false;
		if (!a.face || !b.face) return a.face === b.face;
		if (a.face.length !== b.face.length) return false;
		for (let i = 0; i < a.face.length; i++) if (a.face[i] !== b.face[i]) return false;
		return true;
	}
	// the cached cap was drawn from mask a; b may differ from it only inside the rect's columns (anything else, such as
	// a reload of the saved caps between previews, renders whole)
	function sameOutside(a, b, w, rect) {
		if (!a || !b || a.length !== b.length || !w) return false;
		for (let i = 0; i < a.length; i++) {
			if (a[i] === b[i]) continue;
			const x = i % w;
			if (x < rect.x0 || x >= rect.x1) return false;
		}
		return true;
	}
	function adoptCap(d, values, range, r) {
		const art = artOf(d);
		if (!P.c || !art || values.length !== art.w * art.h || r.D !== P.level || P.level <= 0 || r.hard !== tier().flat || r.edge !== P.c.cap_edge) return;
		const W = art.w + 2 * CAP_PAD, H = art.h + 2 * CAP_PAD;
		if (r.img.width !== W || r.img.height !== H) return;
		const canvas = document.createElement("canvas");
		canvas.width = W; canvas.height = H;
		const img = new ImageData(new Uint8ClampedArray(r.img.data), W, H);
		canvas.getContext("2d").putImageData(img, 0, 0);
		M.capCanvases.set(d, { key: capKey(P.level), canvas, img, D: P.level, range, values, dirty: null, adopted: true });
	}
	// the front mound at the base of display id d at depth D (the first placed object of it on this map), or null
	function lipFor(d, D) {
		const o = (M.objects || []).find(q => q.d === d);
		return o ? baseLip(o, D) : null;
	}
	function artOf(d) {
		if (M.art.has(d)) return M.art.get(d);
		const img = M.frames[d];
		let a = null;
		if (img) {
			const c = document.createElement("canvas");
			c.width = img.naturalWidth; c.height = img.naturalHeight;
			const g = c.getContext("2d", { willReadFrequently: true });
			g.drawImage(img, 0, 0);
			a = { w: c.width, h: c.height, px: g.getImageData(0, 0, c.width, c.height).data };
		}
		M.art.set(d, a);
		return a;
	}
	// per art: luminance, its local mean (the relief reference), the wide shade and per mask the face map (cached)
	function artStats(art) {
		if (art.lum) return art;
		const n = art.w * art.h, lum = new Float32Array(n), a = art.px;
		for (let i = 0; i < n; i++) lum[i] = (0.3 * a[i * 4] + 0.59 * a[i * 4 + 1] + 0.11 * a[i * 4 + 2]) / 255;
		art.lum = lum;
		art.mean = boxBlurWH(lum, art.w, art.h, CAP_RELIEF_RADIUS);
		// the wide shade (round 4, user: "Remove the cloudy grey blotches"): a masked median of the luminance keeps a roof
		// face's edge and drops tile weathering and small dark art (a chimney side) that a plain blur smeared into clouds;
		// then a light alpha-weighted blur softens the face edges
		const mask = new Uint8Array(n);
		for (let i = 0; i < n; i++) mask[i] = a[i * 4 + 3] ? 1 : 0;
		let med = lum;
		for (let k = 0; k < CAP_MEDIAN_PASSES; k++) med = maskedMedian(med, mask, art.w, art.h, CAP_MEDIAN_RADIUS);
		const wl = new Float32Array(n), wa = new Float32Array(n);
		for (let i = 0; i < n; i++) { wl[i] = med[i] * mask[i]; wa[i] = mask[i]; }
		let bl = wl, ba = wa;
		for (let k = 0; k < CAP_SHADE_PASSES; k++) { bl = boxBlurWH(bl, art.w, art.h, CAP_SHADE_RADIUS); ba = boxBlurWH(ba, art.w, art.h, CAP_SHADE_RADIUS); }
		art.shade = new Float32Array(n);
		for (let i = 0; i < n; i++) art.shade[i] = ba[i] > 0 ? bl[i] / ba[i] : lum[i];
		art.refs = new WeakMap();
		return art;
	}
	// a median over the masked px (src in 0..1) of a (2r+1)^2 window (Huang's sliding histogram, bins levels, default
	// CAP_MEDIAN_BINS); unmasked px neither count nor change
	function maskedMedian(src, mask, w, h, r, bins) {
		const B = bins || CAP_MEDIAN_BINS, out = new Float32Array(w * h), hist = new Int32Array(B), q = new Uint8Array(w * h);
		for (let i = 0; i < w * h; i++) q[i] = Math.min(B - 1, Math.max(0, Math.floor(src[i] * B)));
		const column = (x, y0, y1, d) => { if (x < 0 || x >= w) return 0; let c = 0; for (let y = y0; y <= y1; y++) { const i = y * w + x; if (mask[i]) { hist[q[i]] += d; c += d; } } return c; };
		for (let y = 0; y < h; y++) {
			const y0 = Math.max(0, y - r), y1 = Math.min(h - 1, y + r);
			hist.fill(0);
			let count = 0;
			for (let x = 0; x <= r; x++) count += column(x, y0, y1, 1);
			for (let x = 0; x < w; x++) {
				if (x > 0) { count += column(x - r - 1, y0, y1, -1); count += column(x + r, y0, y1, 1); }
				const i = y * w + x;
				if (!mask[i] || count <= 0) { out[i] = src[i]; continue; }
				let c = 0, b = 0;
				const half = count / 2;
				while (b < B - 1 && c + hist[b] < half) c += hist[b++];
				out[i] = (b + 0.5) / B;
			}
		}
		return out;
	}
	// an edge-preserving smooth over the masked px (src in 0..1): a separable bilateral, each axis steered by the values it
	// starts from, iterated `passes` times. Steps larger than about 2 x sigma survive (a face's edge, a hip); smaller
	// variation (tile shading, weathering) flows together. Unmasked px neither count nor change
	const BILATERAL_LUT_SIZE = 256, BILATERAL_LUT_SIGMAS = 3;   // weights tabled out to 3 sigma; past it a px does not count
	function maskedBilateral(src, mask, w, h, r, sigma, passes) {
		const span = BILATERAL_LUT_SIGMAS * sigma, scale = BILATERAL_LUT_SIZE / span, lut = new Float32Array(BILATERAL_LUT_SIZE);
		for (let j = 0; j < BILATERAL_LUT_SIZE; j++) { const d = (j + 0.5) / scale; lut[j] = Math.exp(-d * d / (2 * sigma * sigma)); }
		let cur = Float32Array.from(src), nxt = new Float32Array(w * h);
		const axis = (horizontal) => {
			for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
				const i = y * w + x;
				if (!mask[i]) { nxt[i] = cur[i]; continue; }
				const g = cur[i], c = horizontal ? x : y, last = horizontal ? w - 1 : h - 1, step = horizontal ? 1 : w;
				let s = 0, ws = 0;
				for (let t = Math.max(0, c - r); t <= Math.min(last, c + r); t++) {
					const j = i + (t - c) * step;
					if (!mask[j]) continue;
					const q = Math.floor(Math.abs(cur[j] - g) * scale);
					if (q >= BILATERAL_LUT_SIZE) continue;
					s += lut[q] * cur[j]; ws += lut[q];
				}
				nxt[i] = s / ws;   // ws > 0: the px itself always counts
			}
			const t = cur; cur = nxt; nxt = t;
		};
		for (let k = 0; k < passes; k++) { axis(true); axis(false); }
		return cur;
	}
	function boxBlurWH(src, w, h, r) {   // a separable box blur over a w x h grid (edges clamp), returned new
		const tmp = new Float32Array(w * h), out = new Float32Array(w * h), k = 1 / (2 * r + 1);
		// the interior skips the clamps; the taps are summed in the same order, so the result is bit for bit the same
		for (let y = 0; y < h; y++) {
			const row = y * w;
			for (let x = 0; x < w; x++) {
				let s = 0;
				if (x >= r && x + r < w) for (let d = -r, j = row + x - r; d <= r; d++, j++) s += src[j];
				else for (let d = -r; d <= r; d++) s += src[row + Math.max(0, Math.min(w - 1, x + d))];
				tmp[row + x] = s * k;
			}
		}
		for (let y = 0; y < h; y++) {
			const inside = y >= r && y + r < h;
			for (let x = 0; x < w; x++) {
				let s = 0;
				if (inside) for (let d = -r, j = (y - r) * w + x; d <= r; d++, j += w) s += tmp[j];
				else for (let d = -r; d <= r; d++) s += tmp[Math.max(0, Math.min(h - 1, y + d)) * w + x];
				out[y * w + x] = s * k;
			}
		}
		return out;
	}
	function globalRef(art) {
		if (art.gref) return art.gref;
		const ls = [];
		for (let i = 0; i < art.lum.length; i++) if (art.px[i * 4 + 3]) ls.push(art.lum[i]);
		ls.sort((p, q) => p - q);
		art.gref = ls.length ? Math.max(CAP_REF_MIN, ls[Math.floor(ls.length * CAP_REF_PERCENTILE)]) : 1;
		return art.gref;
	}
	// the cap's shading over its capped px (cached per values array: callers that mutate a mask pass a fresh copy or
	// opts.range): { lo, hi (the face map's shade and lit levels, 0 / 1 without one), face, sig, glo, gspan } - see faceMap
	function capRange(art, values) {
		artStats(art);
		let r = art.refs.get(values);
		if (r !== undefined) return r;
		let n = 0;
		for (let i = 0; i < values.length; i++) if (values[i] && art.px[i * 4 + 3]) n++;
		r = faceMap(art, values, n);
		art.refs.set(values, r);
		return r;
	}
	// the faces (user, 2026-12-08: "The snow still needs to take on the depth which is lost on some area's - we want to
	// match the relative brightness of the underlying pixels - the snow edges are great though"): every face, hip and ridge
	// of the roof keeps its brightness against its neighbours, with no fixed number of planes. The capped px's light, read
	// as a ratio (log) on 2 x 2 cells, goes through a masked median (tile seams, speckle) and an edge-preserving bilateral
	// (tile shading, weathering), then the cap's own range is remapped into the snow's: its FACE_LO percentile is the full
	// shade (CAP_SHADE_TONE), its FACE_HI percentile and above full lit, eased between. Only capped px count, so an uncapped
	// chimney or wall never darkens the cap. face: Float32 0 shade .. 1 lit per art px, -1 where uncapped (or null: one lit
	// face); sig changes when the map does
	const FACE_MIN_CAP_PX = 1200;          // a cap this small (a lamp, first strokes) is one lit face
	const FACE_CELL = 2;                   // the map runs on 2 x 2 px cells: faces span tens of px, and it costs a quarter
	const FACE_LOG_FLOOR = 0.01;           // light is read as log(lum + 0.01): faces differ by ratio, on a dark roof as on a bright one
	// the log light is normalized over (and clamped to) these percentiles of the capped cells: a thin dark line the mask
	// takes in at its rim (an eave, a wall's top) counts no darker than the darkest face, so it never pools into a halo
	const FACE_RANGE_LO = 0.05, FACE_RANGE_HI = 0.99;
	const FACE_MEDIAN_RADIUS = 5, FACE_MEDIAN_PASSES = 2, FACE_MEDIAN_BINS = 128;   // cells: about 21 px, twice
	const FACE_SMOOTH_RADIUS = 8, FACE_SMOOTH_PASSES = 4;   // cells: the bilateral's reach (about 34 px) and iterations
	const FACE_SIGMA_LOG = 0.15;           // light steps well under ~15 % flow together; a face's step (1028's tower: x1.5 to x3) stays
	// the smoothed light's percentiles that read full shade and full lit: the main lit face (1028's nave, about the 70th
	// to 85th) stays near white, and only the faces clearly darker than it go blue-grey
	const FACE_LO = 0.03, FACE_HI = 0.85;
	const FACE_SPAN_MIN = 0.02;            // a flat cap (one face) keeps a span, so it reads lit rather than noisy
	const FACE_SIG_LEVELS = 255, FACE_SIG_SPREAD = 97;
	const ONE_FACE = { lo: 0, hi: 1, face: null, sig: 0, glo: 0, gspan: 1 };
	function faceMap(art, values, n) {
		if (n < FACE_MIN_CAP_PX) return ONE_FACE;
		const w = art.w, h = art.h, C = FACE_CELL, cw = Math.ceil(w / C), ch = Math.ceil(h / C), cn = cw * ch;
		const sum = new Float32Array(cn), cnt = new Float32Array(cn), cell = new Uint8Array(cn), G = new Float32Array(cn);
		for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
			const i = y * w + x;
			if (!values[i] || !art.px[i * 4 + 3]) continue;
			const c = Math.floor(y / C) * cw + Math.floor(x / C);
			sum[c] += art.lum[i]; cnt[c]++;
		}
		for (let c = 0; c < cn; c++) if (cnt[c]) { cell[c] = 1; G[c] = Math.log(sum[c] / cnt[c] + FACE_LOG_FLOOR); }
		const [glo, ghi] = percentilesOf(G, cell, [FACE_RANGE_LO, FACE_RANGE_HI]), gspan = Math.max(FACE_SPAN_MIN, ghi - glo);
		for (let c = 0; c < cn; c++) if (cell[c]) G[c] = SnowCore.clamp01((G[c] - glo) / gspan);
		let J = G;
		for (let k = 0; k < FACE_MEDIAN_PASSES; k++) J = maskedMedian(J, cell, cw, ch, FACE_MEDIAN_RADIUS, FACE_MEDIAN_BINS);
		J = maskedBilateral(J, cell, cw, ch, FACE_SMOOTH_RADIUS, FACE_SIGMA_LOG / gspan, FACE_SMOOTH_PASSES);
		const [lo, hiRaw] = percentilesOf(J, cell, [FACE_LO, FACE_HI]), hi = Math.max(lo + FACE_SPAN_MIN, hiRaw);
		const r = { lo, hi, face: null, sig: n, glo, gspan };
		const lit = new Float32Array(cn);
		for (let c = 0; c < cn; c++) if (cell[c]) { lit[c] = faceLit(r, J[c]); r.sig += Math.round(lit[c] * FACE_SIG_LEVELS) * (c % FACE_SIG_SPREAD + 1); }
		// per art px: bilinear over the capped cells round it, so a face edge is a soft crease and never a cell step
		const face = new Float32Array(w * h).fill(-1);
		for (let y = 0; y < h; y++) {
			const fy = Math.min(ch - 1, Math.max(0, (y + 0.5) / C - 0.5)), y0 = Math.floor(fy), y1 = Math.min(ch - 1, y0 + 1), ty = fy - y0;
			for (let x = 0; x < w; x++) {
				const i = y * w + x;
				if (!values[i] || !art.px[i * 4 + 3]) continue;
				const fx = Math.min(cw - 1, Math.max(0, (x + 0.5) / C - 0.5)), x0 = Math.floor(fx), x1 = Math.min(cw - 1, x0 + 1), tx = fx - x0;
				let s = 0, ws = 0;
				const add = (c, wt) => { if (cell[c] && wt > 0) { s += lit[c] * wt; ws += wt; } };
				add(y0 * cw + x0, (1 - tx) * (1 - ty)); add(y0 * cw + x1, tx * (1 - ty)); add(y1 * cw + x0, (1 - tx) * ty); add(y1 * cw + x1, tx * ty);
				face[i] = ws > 0 ? s / ws : lit[Math.floor(y / C) * cw + Math.floor(x / C)];
			}
		}
		r.face = softenFace(face, w, h);
		return r;
	}
	// the face map softened over the capped px (+-FACE_SOFT_RADIUS, twice) inside their bounding box, so a diagonal face
	// edge reads as a soft crease and never as the cell grid's stair steps
	const FACE_SOFT_RADIUS = 2, FACE_SOFT_PASSES = 2;
	function softenFace(face, w, h) {
		let x0 = w, y0 = h, x1 = -1, y1 = -1;
		for (let i = 0; i < face.length; i++) if (face[i] >= 0) { const x = i % w, y = (i - x) / w; x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y); }
		if (x1 < 0) return face;
		const bw = x1 - x0 + 1, bh = y1 - y0 + 1;
		let bl = new Float32Array(bw * bh), ba = new Float32Array(bw * bh);
		for (let y = 0; y < bh; y++) for (let x = 0; x < bw; x++) { const v = face[(y + y0) * w + x + x0]; if (v >= 0) { bl[y * bw + x] = v; ba[y * bw + x] = 1; } }
		for (let k = 0; k < FACE_SOFT_PASSES; k++) { bl = boxBlurWH(bl, bw, bh, FACE_SOFT_RADIUS); ba = boxBlurWH(ba, bw, bh, FACE_SOFT_RADIUS); }
		for (let y = 0; y < bh; y++) for (let x = 0; x < bw; x++) { const i = (y + y0) * w + x + x0; if (face[i] >= 0) face[i] = bl[y * bw + x] / ba[y * bw + x]; }
		return face;
	}
	// a smoothed, normalized light level (faceMap's J) -> 0 shade .. 1 lit
	function faceLit(r, v) { return SnowCore.ease((v - r.lo) / (r.hi - r.lo)); }
	// the ps quantiles of src over its masked entries (sorted), in order
	function percentilesOf(src, mask, ps) {
		let n = 0;
		for (let i = 0; i < src.length; i++) if (mask[i]) n++;
		if (!n) return ps.map(() => 0);
		const v = new Float32Array(n);
		for (let i = 0, k = 0; i < src.length; i++) if (mask[i]) v[k++] = src[i];
		v.sort();
		return ps.map(p => v[Math.min(n - 1, Math.floor(p * n))]);
	}
	// snow over an art px, shaded by the art under it: its face's relative light (faceMap), the art's own relief only while
	// the cover is a dusting (show = 1 .. 0 as the cover thickens). A px painted since the map was measured reads the wide
	// shade (art.shade) through the same normalization
	function capTone(art, i, range, show) {
		let lit = 1;
		if (range.face) lit = range.face[i] >= 0 ? range.face[i] : faceLit(range, SnowCore.clamp01((Math.log(art.shade[i] + FACE_LOG_FLOOR) - range.glo) / range.gspan));
		const tone = CAP_SHADE_TONE + (1 - CAP_SHADE_TONE) * lit;
		const relief = Math.max(-CAP_RELIEF_MAX, Math.min(CAP_RELIEF_MAX, (art.lum[i] - art.mean[i]) * CAP_RELIEF_GAIN));
		return tone + relief * (show || 0);
	}
	// cap snow takes CAP_TINT_SHARE of the look's blue tint (round 4 brief: a faint blue, about +6 to +9 B over R on the lit
	// face at the default look), so a roof reads white beside the bluer ground
	const CAP_TINT_SHARE = 0.45;
	// tint: the share of the look's tint (1 = the ground's; caps and their overhangs pass CAP_TINT_SHARE, the base mound 1 so it
	// meets the ground bank without a seam)
	function putSnow(out, q, k, alpha, tint) {
		const blue = SnowCore.clamp01((1 - k) / (1 - CAP_SHADE_TONE)) * CAP_SHADE_BLUE, kk = Math.min(CAP_TONE_MAX, k), t = tint === undefined ? 1 : tint;
		for (let c = 0; c < 3; c++) {
			const lit = WHITE_RGB[c] + (SNOW_RGB[c] - WHITE_RGB[c]) * t, shade = GREY_RGB[c] + (SHADOW_RGB[c] - GREY_RGB[c]) * t;
			out[q + c] = (lit + (shade - lit) * blue) * kk;
		}
		out[q + 3] = alpha * 255;
	}
	// the cap layer of art d at depth D: values (Uint8, 0 none, else the depth / 255 it gathers snow from). The canvas is
	// CAP_PAD px larger on every side: the overhang rolls past the art's silhouette (user, 2026-12-08: "Snow on top of the
	// roofs should also bulge over the edges"). opts = { overhang, uneven } (0 = none; the flat tier passes none)
	function capImage(art, values, D, hard, edge, opts) {
		const W = art.w + 2 * CAP_PAD, H = art.h + 2 * CAP_PAD, c = document.createElement("canvas");
		c.width = W; c.height = H;
		const g = c.getContext("2d"), img = g.createImageData(W, H);
		if (D <= 0) return c;
		capRender(art, values, D, hard, edge, opts, img, null);
		g.putImageData(img, 0, 0);
		return c;
	}
	// the cap of art at depth D into img (an ImageData of the padded cap canvas), whole, or only inside region { x0, y0, x1,
	// y1 } (art px, exclusive end; the painted rectangle): the area that region's snow can reach is cleared and drawn again
	// from every px whose snow or edge strips land in it, so a stroke repaints in a frame. Returns the padded-canvas rect
	// that changed. opts.range pins the face map (a stroke keeps the one its mask had when it started).
	function capRender(art, values, D, hard, edge, opts, img, region) {
		const w = art.w, h = art.h, W = w + 2 * CAP_PAD, out = img.data, a = art.px;
		artStats(art);
		const R = region || { x0: 0, y0: 0, x1: w, y1: h };
		const reach = CAP_PAD + CAP_VALUE_SMOOTH;
		// clip: what is cleared and written (padded coords); work: the px whose snow can land in the clip
		const cx0 = Math.max(-CAP_PAD, R.x0 - reach), cy0 = Math.max(-CAP_PAD, R.y0 - reach), cx1 = Math.min(w + CAP_PAD, R.x1 + reach), cy1 = Math.min(h + CAP_PAD, R.y1 + reach);
		const wx0 = Math.max(0, cx0 - CAP_PAD), wy0 = Math.max(0, cy0 - CAP_PAD), wx1 = Math.min(w, cx1 + CAP_PAD), wy1 = Math.min(h, cy1 + CAP_PAD);
		for (let y = cy0; y < cy1; y++) out.fill(0, ((y + CAP_PAD) * W + cx0 + CAP_PAD) * 4, ((y + CAP_PAD) * W + cx1 + CAP_PAD) * 4);
		const changed = { x: cx0 + CAP_PAD, y: cy0 + CAP_PAD, w: cx1 - cx0, h: cy1 - cy0 };
		if (D <= 0) return changed;
		const range = (opts && opts.range) || capRange(art, values), maxThick = hard || !opts ? 0 : opts.thickness * opts.edge.height;
		// the work window's values, smoothed over +-CAP_VALUE_SMOOTH among capped px (an uncapped px stays uncapped)
		const ww = wx1 - wx0, wh = wy1 - wy0, n = ww * wh;
		const cov = new Float32Array(n), thick = new Float32Array(n), opaque = new Float32Array(n);
		const t = smoothValues(values, a, w, h, wx0, wy0, ww, wh);
		const rim = hard ? null : rimCover(values, a, w, h, wx0, wy0, ww, wh);
		for (let k = 0; k < n; k++) {
			if (t[k] < 0) continue;
			cov[k] = hard ? (D >= t[k] ? 1 : 0) : SnowCore.clamp01((D - t[k]) / edge + 0.5);
			// a dusting lets the art through; past CAP_OPAQUE_SPAN of cover the snow is opaque (only its shade shows)
			opaque[k] = hard ? 1 : SnowCore.ease((D - t[k]) / CAP_OPAQUE_SPAN);
			thick[k] = maxThick * SnowCore.ease((D - t[k]) / CAP_THICK_RAMP);   // the painted value plus depth make the layer thick
		}
		const at = (x, y) => (x < cx0 || x >= cx1 || y < cy0 || y >= cy1 ? -1 : ((y + CAP_PAD) * W + x + CAP_PAD) * 4);
		const relief = hard || !P.c ? null : capHeight(values, a, w, h, wx0, wy0, ww, wh);
		const shadeOf = (lit, floor) => Math.max(floor, Math.min(SHADE_MAX, 1 + P.c.shade * SHADE_GAIN * (lit > 0 ? lit * BRIGHT_SHARE : lit)));
		for (let y = Math.max(wy0, cy0); y < Math.min(wy1, cy1); y++) for (let x = Math.max(wx0, cx0); x < Math.min(wx1, cx1); x++) {
			const k = (y - wy0) * ww + x - wx0, i = y * w + x;
			if (!(cov[k] > 0)) continue;
			// the snow's own volume, grown with the cover past the px's value: its slopes shaded by the ground's light rule
			let vol = 1;
			if (relief) {
				const grow = SnowCore.ease((D - t[k]) / CAP_THICK_RAMP) * opaque[k], R = relief.height, EV = relief.eave;
				const inX = x > wx0 && x < wx1 - 1, inY = y > wy0 && y < wy1 - 1;
				const hx = inX ? (R[k + 1] - R[k - 1]) * 0.5 * grow : 0;
				const hy = inY ? (R[k + ww] - R[k - ww]) * 0.5 * grow : 0;
				// the eave's roll is a vertical slope only, so it shades at the ground's full floor without corner pits
				const ey = inY ? (EV[k + ww] - EV[k - ww]) * 0.5 * grow : 0;
				vol = shadeOf(-(clampSlope(hx, SLOPE_MAX) * P.lx + clampSlope(hy, SLOPE_MAX) * P.ly), CAP_RELIEF_SHADE_MIN) * shadeOf(-clampSlope(ey, SLOPE_MAX) * P.ly, SHADE_MIN);
			}
			// the rim cover only feathers the drawn alpha; the edge strips still read the plain cover
			putSnow(out, at(x, y), capTone(art, i, range, 1 - opaque[k]) * vol, cov[k] * (rim ? rim[k] : 1) * (CAP_DUST_ALPHA + (1 - CAP_DUST_ALPHA) * opaque[k]) * a[i * 4 + 3] / 255, CAP_TINT_SHARE);
		}
		const amount = hard || !opts ? 0 : opts.overhang * SnowCore.ease((D - OVERHANG_FROM) / OVERHANG_RAMP);
		if (amount > 0 || maxThick > 0) overhangs(art, { cov, thick, x0: wx0, y0: wy0, w: ww, h: wh }, D, amount, opts.edge, out, at, range);
		return changed;
	}
	// per work px: the cap's snow height (px) at full cover, or 0 where uncapped. Rounds down near the cap's edges (a
	// chamfer distance over the window plus CAP_ROUND_PX), stands thicker toward the lower end of its column run (the
	// eave), and undulates broadly. Built over the window plus CAP_HEIGHT_MARGIN (the blur's reach) and cropped to it, so a
	// stroke repaints locally and matches a whole render
	function capHeight(values, a, w, h, x0, y0, ww, wh) {
		const bx0 = Math.max(0, x0 - CAP_HEIGHT_MARGIN), by0 = Math.max(0, y0 - CAP_HEIGHT_MARGIN);
		const bw = Math.min(w, x0 + ww + CAP_HEIGHT_MARGIN) - bx0, bh = Math.min(h, y0 + wh + CAP_HEIGHT_MARGIN) - by0;
		const big = capHeightRaw(values, a, w, h, bx0, by0, bw, bh), height = new Float32Array(ww * wh), eave = new Float32Array(ww * wh);
		for (let y = 0; y < wh; y++) for (let x = 0; x < ww; x++) {
			const j = (y + y0 - by0) * bw + x + x0 - bx0;
			height[y * ww + x] = big.height[j]; eave[y * ww + x] = big.eave[j];
		}
		return { height, eave };
	}
	function capHeightRaw(values, a, w, h, x0, y0, ww, wh) {
		const M = CAP_ROUND_PX, ex0 = Math.max(0, x0 - M), ey0 = Math.max(0, y0 - M), ex1 = Math.min(w, x0 + ww + M), ey1 = Math.min(h, y0 + wh + M);
		const EW = ex1 - ex0, EH = ey1 - ey0, d = new Float32Array(EW * EH), DIAG = Math.SQRT2;
		const capped = (X, Y) => values[Y * w + X] && a[(Y * w + X) * 4 + 3];
		for (let y = 0; y < EH; y++) for (let x = 0; x < EW; x++) d[y * EW + x] = capped(ex0 + x, ey0 + y) ? M : 0;
		// two-pass chamfer: the distance to the nearest uncapped px, capped at M (the window's border counts as capped)
		for (let y = 0; y < EH; y++) for (let x = 0; x < EW; x++) {
			const o = y * EW + x;
			if (!d[o]) continue;
			let v = d[o];
			if (x > 0) v = Math.min(v, d[o - 1] + 1);
			if (y > 0) { v = Math.min(v, d[o - EW] + 1); if (x > 0) v = Math.min(v, d[o - EW - 1] + DIAG); if (x < EW - 1) v = Math.min(v, d[o - EW + 1] + DIAG); }
			d[o] = v;
		}
		for (let y = EH - 1; y >= 0; y--) for (let x = EW - 1; x >= 0; x--) {
			const o = y * EW + x;
			if (!d[o]) continue;
			let v = d[o];
			if (x < EW - 1) v = Math.min(v, d[o + 1] + 1);
			if (y < EH - 1) { v = Math.min(v, d[o + EW] + 1); if (x < EW - 1) v = Math.min(v, d[o + EW + 1] + DIAG); if (x > 0) v = Math.min(v, d[o + EW - 1] + DIAG); }
			d[o] = v;
		}
		const H = new Float32Array(ww * wh), EV = new Float32Array(ww * wh);
		for (let x = 0; x < ww; x++) {
			const X = x0 + x;
			// the column's capped runs through the window: each px's share of the way down its run
			let y = 0;
			while (y < wh) {
				if (!capped(X, y0 + y)) { y++; continue; }
				let top = y0 + y, bot = y0 + y;
				while (top > 0 && capped(X, top - 1)) top--;
				while (bot < h - 1 && capped(X, bot + 1)) bot++;
				const span = Math.max(1, bot - top);
				for (; y < wh && y0 + y <= bot; y++) {
					const Y = y0 + y, s = (Y - top) / span;
					const round = SnowCore.ease(d[(Y - ey0) * EW + X - ex0] / M);
					const wave = 1 + CAP_WAVE_AMP * (SnowCore.valueNoise(X / CAP_WAVE_PX, Y / (CAP_WAVE_PX / CAP_WAVE_STRETCH), CAP_WAVE_SALT) * 2 - 1);
					H[y * ww + x] = CAP_RELIEF_PX * round * (1 + CAP_DOWNSLOPE_LIFT * SnowCore.ease(s)) * wave;
					EV[y * ww + x] = CAP_EAVE_ROLL_PX * SnowCore.ease((bot - Y) / CAP_EAVE_ROLL_SPAN_PX);
				}
			}
		}
		let out = H, eave = EV;
		for (let k = 0; k < CAP_HEIGHT_PASSES; k++) { out = boxBlurWH(out, ww, wh, CAP_HEIGHT_SMOOTH); eave = boxBlurWH(eave, ww, wh, CAP_HEIGHT_SMOOTH); }
		return { height: out, eave };
	}
	// per work px: how much of the px the cap covers at the mask's rim, from the share of capped px in its 3 x 3 (1 inside;
	// a straight edge ~0.8, a stair step's outer corner ~0.4), so a diagonal mask edge renders anti-aliased instead of as
	// px stairs (user, 2026-12-08: "mitigate the hard right angles"). Uncapped px stay uncapped
	const RIM_FROM = 0.25, RIM_SPAN = 0.6;
	function rimCover(values, a, w, h, x0, y0, ww, wh) {
		const out = new Float32Array(ww * wh);
		// a transparent neighbour counts as capped: the art's own silhouette is the edge there, and the edge strips draw it
		const capped = (X, Y) => (X < 0 || Y < 0 || X >= w || Y >= h || !a[(Y * w + X) * 4 + 3] || values[Y * w + X] ? 1 : 0);
		for (let y = 0; y < wh; y++) for (let x = 0; x < ww; x++) {
			const X = x0 + x, Y = y0 + y, i = Y * w + X;
			if (!values[i] || !a[i * 4 + 3]) continue;
			let s = 0;
			if (X > 0 && Y > 0 && X < w - 1 && Y < h - 1) {
				// inside the art: no bounds to test (the same count)
				for (let dy = -w; dy <= w; dy += w) for (let j = i + dy - 1; j <= i + dy + 1; j++) s += !a[j * 4 + 3] || values[j] ? 1 : 0;
			} else for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) s += capped(X + dx, Y + dy);
			out[y * ww + x] = s === 9 ? 1 : SnowCore.clamp01((s / 9 - RIM_FROM) / RIM_SPAN);
		}
		return out;
	}
	// per work px: the painted value / 255 averaged over the capped px within CAP_VALUE_SMOOTH, or -1 where uncapped
	function smoothValues(values, a, w, h, x0, y0, ww, wh) {
		const r = CAP_VALUE_SMOOTH, t = new Float32Array(ww * wh);
		// summed-area tables of the values and of the capped count over the window plus r: integer sums, so exact
		const ex0 = Math.max(0, x0 - r), ey0 = Math.max(0, y0 - r), EW = Math.min(w, x0 + ww + r) - ex0, EH = Math.min(h, y0 + wh + r) - ey0, SW = EW + 1;
		const S = new Int32Array(SW * (EH + 1)), N = new Int32Array(SW * (EH + 1));
		for (let y = 0; y < EH; y++) {
			const src = (ey0 + y) * w + ex0, o = (y + 1) * SW;
			let rs = 0, rn = 0;
			for (let x = 0; x < EW; x++) {
				const v = values[src + x];
				rs += v; if (v) rn++;
				S[o + x + 1] = S[o - SW + x + 1] + rs; N[o + x + 1] = N[o - SW + x + 1] + rn;
			}
		}
		for (let y = 0; y < wh; y++) for (let x = 0; x < ww; x++) {
			const X = x0 + x, Y = y0 + y, i = Y * w + X;
			if (!values[i] || !a[i * 4 + 3]) { t[y * ww + x] = -1; continue; }
			const xa = Math.max(0, X - r) - ex0, xb = Math.min(w - 1, X + r) - ex0 + 1, ya = (Math.max(0, Y - r) - ey0) * SW, yb = (Math.min(h - 1, Y + r) - ey0 + 1) * SW;
			const s = S[yb + xb] - S[ya + xb] - S[yb + xa] + S[ya + xa], m = N[yb + xb] - N[ya + xb] - N[yb + xa] + N[ya + xa];
			t[y * ww + x] = s / m / 255;
		}
		return t;
	}
	// the cap's edges through the shared edge rule: below each capped edge px whose lower neighbour is not capped, an
	// overhang hanging OVERHANG_PX x amount (wavy, sagging at full depth) plus the cap's thickness as its side face; above
	// each capped px whose upper neighbour is not capped, the cap stands thick px proud of the roof (a raised layer, lit).
	// G = the work window { cov, thick, x0, y0, w, h }; px outside it count as uncapped only past the art's edge
	function overhangs(art, G, D, amount, E, out, at, range) {
		const w = art.w, h = art.h, a = art.px, seed = art.w * 131 + art.h;
		const covAt = (x, y) => (x < G.x0 || y < G.y0 || x >= G.x0 + G.w || y >= G.y0 + G.h ? 0 : G.cov[(y - G.y0) * G.w + x - G.x0]);
		const below = (x) => (y) => (y < h && a[(y * w + x) * 4 + 3] && !(covAt(x, y) > 0) ? at(x, y) : -1);
		const none = () => -1;
		for (let x = G.x0; x < G.x0 + G.w; x++) for (let y = G.y0; y < G.y0 + G.h; y++) {
			const i = y * w + x, k = (y - G.y0) * G.w + x - G.x0;
			if (G.cov[k] < OVERHANG_EDGE_COV) continue;
			// an edge px at the work window's border: its neighbour outside is judged from the values (inside the art)
			const up = y === 0 ? 0 : y - 1 < G.y0 ? 1 : G.cov[k - G.w], down = y + 1 >= h ? 0 : y + 1 >= G.y0 + G.h ? 1 : G.cov[k + G.w];
			const tone = capTone(art, i, range), base = () => tone, th = G.thick[k];
			// the raised top: the snow layer's own thickness standing above the roof's upper edge, lit from the sky
			if (th >= OVERHANG_MIN_PX && up < OVERHANG_EDGE_COV) edgeStrip(out, at, x, y - th, y, EDGE_UP, base, none, E, { lit: true, tint: CAP_TINT_SHARE });
			if (down >= OVERHANG_EDGE_COV) continue;
			const wave = SnowCore.valueNoise(x / OVERHANG_WAVE_PX, y / OVERHANG_WAVE_PX, seed);
			const sag = D > OVERHANG_SAG_FROM ? OVERHANG_SAG_PX * SnowCore.ease((D - OVERHANG_SAG_FROM) / (1 - OVERHANG_SAG_FROM)) * Math.max(0, SnowCore.valueNoise(x / OVERHANG_SAG_SCALE, 0.5, seed + 3) * 2 - 1) : 0;
			const len = Math.min(CAP_PAD - 1, amount * G.cov[k] * (OVERHANG_PX * E.height * (1 + E.wave * (wave - 0.5) * 2 * OVERHANG_WAVE) + sag) + th * OVERHANG_THICK_SHARE);
			if (len < OVERHANG_MIN_PX) continue;
			edgeStrip(out, at, x, y + 1, y + 1 + len, EDGE_DOWN, base, below(x), E, { strength: amount, tint: CAP_TINT_SHARE });
		}
	}
	// one rule for every snow edge (snow.md sect. 4, user 2026-12-08: "This effectively breaks up the edge of the object -
	// this logic can be moved to all aspects"): the boundary is a small soft volume, never a painted line. One column of
	// `out` from ylo (top, fractional) to yhi (bottom, fractional): the sky-facing upper share is lit, the face below falls
	// off gradually toward edge_shade with a faint blue (putSnow leans blue below full tone), both ends anti-aliased, an
	// optional feathered foot past yhi, and a thin contact line past the free end (above for EDGE_UP, below for EDGE_DOWN)
	// where shadowAt(y) gives an art px. opts: { foot, lit (no face falloff), strength (contact scale), tint (putSnow's) }.
	function edgeStrip(out, at, x, ylo, yhi, dir, base, shadowAt, E, opts) {
		const foot = (opts && opts.foot) || 0, lit = opts && opts.lit, strength = opts && opts.strength !== undefined ? opts.strength : 1;
		const span = Math.max(EDGE_MIN_SPAN, yhi - ylo), y0 = Math.floor(ylo), y1 = Math.ceil(yhi) - 1;
		for (let yy = y0; yy <= y1 + foot; yy++) {
			const q = at(x, yy);
			if (q < 0) continue;
			const alpha = yy > y1 ? 1 - (yy - y1) / (foot + 1) : Math.min(SnowCore.clamp01(yy + 1 - ylo), SnowCore.clamp01(yhi - yy));
			if (alpha <= 0) continue;
			const s = SnowCore.clamp01((yy + 0.5 - ylo) / span);
			const tone = lit || s < EDGE_TOP_SHARE ? EDGE_TOP_TONE : EDGE_TOP_TONE + (E.face - EDGE_TOP_TONE) * SnowCore.ease((s - EDGE_TOP_SHARE) / (1 - EDGE_TOP_SHARE));
			putSnow(out, q, tone * base(yy), alpha, opts && opts.tint);
		}
		const n = Math.round(EDGE_CONTACT_PX * E.height);
		for (let j = 0; j < n; j++) {
			const q = shadowAt(dir === EDGE_UP ? y0 - 1 - j : y1 + 1 + j);
			if (q < 0) break;
			if (out[q + 3]) continue;
			out[q] = SHADOW_RGB[0] * EDGE_CONTACT_TONE; out[q + 1] = SHADOW_RGB[1] * EDGE_CONTACT_TONE; out[q + 2] = SHADOW_RGB[2] * EDGE_CONTACT_TONE;
			out[q + 3] = 255 * E.contact * EDGE_CONTACT_ALPHA * strength * (1 - j / n);
		}
	}
	// the shared edge sliders (crest height, waviness, shade, contact shadow) as edgeStrip reads them
	function edgeParams(c) {
		return { height: c.edge_height, wave: c.edge_wave, face: 1 - c.edge_shade * EDGE_FACE_DROP, contact: c.edge_contact };
	}
	function edgeKey() { const c = P.c; return [c.edge_height, c.edge_wave, c.edge_shade, c.edge_contact, c.cap_thickness].join(","); }
	function capOpts() { return { overhang: P.c.overhang, thickness: P.c.cap_thickness, edge: edgeParams(P.c) }; }
	function capKey(D) { return D.toFixed(3) + (tier().flat ? CAP_HARD_TAG : P.c.cap_edge + "|" + P.c.overhang + "|" + edgeKey()) + "|" + P.tintKey + "|" + P.baseKey; }   // baseKey: light (theta, sun, shade) too, so a patch never mixes lightings
	function capCanvas(d, D) {
		const values = caps.get(d);
		if (!values || D <= 0) return null;
		const art = artOf(d);
		if (!art || values.length !== art.w * art.h) return null;
		const hard = tier().flat, key = capKey(D);
		const e = M.capCanvases.get(d);
		const opts = capOpts();
		if (pinned.has(d)) opts.range = pinned.get(d);
		// the live patch: the changed columns at full height (CAP_COLUMN_REACH), the rest stays as rendered; only at the
		// exact depth the rest was rendered at, else the cap is rendered whole as before
		if (e && e.key === key && e.dirty && e.D === D) {
			const R = { x0: Math.max(0, e.dirty.x0 - CAP_COLUMN_REACH), y0: 0, x1: Math.min(art.w, e.dirty.x1 + CAP_COLUMN_REACH), y1: art.h };
			const ch = capRender(art, values, D, hard, P.c.cap_edge, opts, e.img, R);
			e.canvas.getContext("2d").putImageData(e.img, 0, 0, ch.x, ch.y, ch.w, ch.h);
			e.dirty = null;
		}
		// an adopted copy serves only at the exact depth it was drawn at (its first draw); after that, as any cached cap
		if (e && e.key === key && !e.dirty && (!e.adopted || e.D === D)) { e.adopted = false; return e.canvas; }
		const canvas = document.createElement("canvas");
		canvas.width = art.w + 2 * CAP_PAD; canvas.height = art.h + 2 * CAP_PAD;
		const g = canvas.getContext("2d"), img = g.createImageData(canvas.width, canvas.height);
		capRender(art, values, D, hard, P.c.cap_edge, opts, img, null);
		g.putImageData(img, 0, 0);
		// range: the face map it was drawn with (capRange's cached one when none is pinned), for setCap's patch test
		M.capCanvases.set(d, { key, canvas, img, D, range: opts.range || capRange(art, values), values, dirty: null, adopted: false });
		return canvas;
	}
	// draws object o (art + cap) on g, offset by (ox, oy) map px
	function drawObject(g, o, ox, oy) {
		const img = M.frames[o.d];
		if (!img) return;
		const x = o.x * TILE + o.frame.pivot_x - ox, y = o.y * TILE + o.frame.pivot_y - oy;
		g.drawImage(img, x, y);
		const cap = capCanvas(o.d, P.level);
		if (cap) g.drawImage(cap, x - CAP_PAD, y - CAP_PAD);
		const lip = baseLip(o, P.level);
		if (lip) g.drawImage(lip, x - CAP_PAD, y - CAP_PAD);
	}
	function objCanvas(cx, cy) {
		const c = P.c || {}, k = keyOf(cx, cy), key = [capsVersion, P.level.toFixed(3), tier().flat, c.cap_edge, c.overhang, P.c ? edgeKey() : "", c.wrap_height, c.depth_px, c.bank_height, P.tintKey].join("|");
		const e = M.objCanvases.get(k);
		if (e && e.key === key) return e.canvas;
		const x0 = cx * CHUNK_PX, y0 = cy * CHUNK_PX;
		const list = GrassSim.objectsIn({ x0: x0 - CAP_PAD, y0: y0 - CAP_PAD, x1: x0 + CHUNK_PX + CAP_PAD, y1: y0 + CHUNK_PX + CAP_PAD });
		let canvas = null;
		if (list.length) {
			canvas = e && e.canvas ? e.canvas : document.createElement("canvas");
			canvas.width = canvas.height = CHUNK_PX;
			const g = canvas.getContext("2d");
			g.clearRect(0, 0, CHUNK_PX, CHUNK_PX);
			for (const o of list) drawObject(g, o, x0, y0);
		}
		M.objCanvases.set(k, { key, canvas });
		while (M.objCanvases.size > MAX_CHUNKS) M.objCanvases.delete(M.objCanvases.keys().next().value);
		return canvas;
	}

	// ---- compose: ground snow + disturbed blocks + objects with caps, for one clip (map px), sized clip.w x clip.h ----
	const stats = { ms: 0, chunks: 0, blocks: 0, built: 0, rendered: 0, pending: 0 };
	function compose(clip, now) {
		const t0 = performance.now();
		if (!snowCanvas) { snowCanvas = document.createElement("canvas"); snowCtx = snowCanvas.getContext("2d"); }
		if (snowCanvas.width !== clip.w || snowCanvas.height !== clip.h) { snowCanvas.width = clip.w; snowCanvas.height = clip.h; }
		snowCtx.clearRect(0, 0, clip.w, clip.h);
		let built = 0, rendered = 0, pending = 0, drawn = 0, blocks = 0;
		// a grass bake wave has landed: the clump and bald fields under the chunks may be new, so they draw again
		const baking = GrassSim.baking();
		if (lastBaking > 0 && baking === 0) for (const C of chunks.values()) C.key = null;
		lastBaking = baking;
		const cx0 = Math.max(0, Math.floor(clip.x / CHUNK_PX)), cx1 = Math.min(Math.ceil(M.w / CHUNK_TILES) - 1, Math.floor((clip.x + clip.w - 1) / CHUNK_PX));
		const cy0 = Math.max(0, Math.floor(clip.y / CHUNK_PX)), cy1 = Math.min(Math.ceil(M.h / CHUNK_TILES) - 1, Math.floor((clip.y + clip.h - 1) / CHUNK_PX));
		// nearest the clip's centre first, a few per frame
		const order = [];
		for (let cy = cy0; cy <= cy1; cy++) for (let cx = cx0; cx <= cx1; cx++) order.push([cx, cy]);
		const mx = clip.x + clip.w / 2, my = clip.y + clip.h / 2;
		order.sort((a, b) => Math.hypot((a[0] + 0.5) * CHUNK_PX - mx, (a[1] + 0.5) * CHUNK_PX - my) - Math.hypot((b[0] + 0.5) * CHUNK_PX - mx, (b[1] + 0.5) * CHUNK_PX - my));
		const live = P.level > 0;
		for (const [cx, cy] of order) {
			let C = chunkAt(cx, cy, false);
			if (!C) { if (built < BUILDS_PER_FRAME) { C = chunkAt(cx, cy, true); built++; } else { pending++; continue; } }
			if (C.empty || !live) continue;
			if (C.key !== P.key) {
				if (rendered < RENDERS_PER_FRAME || !C.canvas) { if (rendered < RENDERS_PER_FRAME) { renderChunk(C); rendered++; } }
				else pending++;
			}
			if (C.canvas && C.key === P.key) { snowCtx.drawImage(C.canvas, cx * CHUNK_PX - clip.x, cy * CHUNK_PX - clip.y); drawn++; }
			else if (C.canvas) { snowCtx.drawImage(C.canvas, cx * CHUNK_PX - clip.x, cy * CHUNK_PX - clip.y); pending++; }
		}
		if (live && !tier().flat) {
			for (const [k, until] of F.blocks) {
				if (until <= now) { F.blocks.delete(k); continue; }
				const bx = k % 65536, by = Math.floor(k / 65536);
				if (bx * BLOCK_PX >= clip.x + clip.w || (bx + 1) * BLOCK_PX <= clip.x || by * BLOCK_PX >= clip.y + clip.h || (by + 1) * BLOCK_PX <= clip.y) continue;
				renderBlock(bx, by, clip, now);
				blocks++;
			}
		}
		// objects again over the snow, with their caps (only where there is snow or a cap to show)
		if (live) {
			for (let cy = cy0; cy <= cy1; cy++) for (let cx = cx0; cx <= cx1; cx++) {
				const c = objCanvas(cx, cy);
				if (c) snowCtx.drawImage(c, cx * CHUNK_PX - clip.x, cy * CHUNK_PX - clip.y);
			}
		}
		Object.assign(stats, { ms: performance.now() - t0, chunks: drawn, blocks, built, rendered, pending });
		return snowCanvas;
	}

	// ---- glints: drawn last, over the lit frame, each tested for cover and shadow ----
	let bloomSprite = null;
	function bloom() {
		if (bloomSprite) return bloomSprite;
		const R = BLOOM_RADIUS, c = document.createElement("canvas");
		c.width = c.height = R * 2 + 1;
		const g = c.getContext("2d"), grad = g.createRadialGradient(R + 0.5, R + 0.5, 0, R + 0.5, R + 0.5, R);
		grad.addColorStop(0, "rgba(255,255,255,0.9)"); grad.addColorStop(0.35, "rgba(255,255,255,0.3)"); grad.addColorStop(1, "rgba(255,255,255,0)");
		g.fillStyle = grad; g.fillRect(0, 0, c.width, c.height);
		bloomSprite = c;
		return c;
	}
	function inShaft(x, y) {
		const s = P.shaft;
		if (!s) return 1;
		// the shaft is a band through (s.x, s.y) running along the light's direction; d = distance across it
		const d = Math.abs((x - s.x) * -P.ly + (y - s.y) * P.lx), u = d / (s.width / 2);
		return u >= 1 + SHAFT_EDGE ? SHAFT_OUTSIDE : u <= 1 ? SHAFT_BOOST : SHAFT_BOOST + (SHAFT_OUTSIDE - SHAFT_BOOST) * SnowCore.ease((u - 1) / SHAFT_EDGE);
	}
	function shadowed(x, y) {
		for (let k = 1; k <= SHADOW_STEPS; k++) if (GrassSim.coverAt(Math.round(x + P.lx * k * SHADOW_STEP_PX), Math.round(y + P.ly * k * SHADOW_STEP_PX))) return true;
		return false;
	}
	// ctx: the game canvas (clip px). skip(x, y): true where a body covers the point
	function drawGlints(ctx, clip, now, skip) {
		const c = P.c;
		if (!P.level || c.glint <= 0) return 0;
		const i = P.intensity, cell = GLINT_CELL_PX / Math.sqrt(Math.max(0.05, c.glint_density)) * (GLINT_SPARSE_SCALE + (1 - GLINT_SPARSE_SCALE) * i);
		const cs = Math.max(2, Math.round(cell)), col = P.sun ? SUN_GLINT : MOON_GLINT, strength = c.glint * (P.sun ? 1 : MOON_GLINT_STRENGTH);
		const camX = clip.x + clip.w / 2, camY = clip.y + clip.h / 2, th = P.theta * Math.PI / 180 * GLINT_LIGHT_TURN;
		const cross = i >= GLINT_CROSS_FROM, useBloom = i >= GLINT_BLOOM_FROM && c.bloom > 0 && !tier().flat, sprite = useBloom ? bloom() : null;
		ctx.save();
		ctx.globalCompositeOperation = "lighter";
		let lit = 0;
		for (let gy = Math.floor(clip.y / cs); gy * cs < clip.y + clip.h; gy++) for (let gx = Math.floor(clip.x / cs); gx * cs < clip.x + clip.w; gx++) {
			const salt = cs * 7;
			const x = Math.floor(gx * cs + SnowCore.hash(gx, gy, salt + 1) * cs), y = Math.floor(gy * cs + SnowCore.hash(gx, gy, salt + 2) * cs);
			if (x < clip.x || y < clip.y || x >= clip.x + clip.w || y >= clip.y + clip.h) continue;
			const facet = SnowCore.hash(gx, gy, salt + 3) * Math.PI * 2, tilt = SnowCore.hash(gx, gy, salt + 4);
			const phase = facet + th + (x - camX) * GLINT_VIEW_X + (y - camY) * GLINT_VIEW_Y;
			const cosv = Math.cos(phase);
			if (cosv <= 0) continue;
			let b = Math.pow(cosv, GLINT_SHARPNESS) * strength * (0.5 + 0.5 * tilt);
			if (b < GLINT_MIN * 0.5) continue;
			b *= inShaft(x, y);
			if (b < GLINT_MIN) continue;
			if (baseDepth(x, y) < c.cover_px * 1.2) continue;
			if (!tier().flat && sample(x, y, now)[0] > PRESSED_NO_GLINT) continue;
			if (GrassSim.coverAt(x, y) || (skip && skip(x, y)) || shadowed(x, y)) continue;
			const a = Math.min(1, b), sx = x - clip.x, sy = y - clip.y;
			ctx.fillStyle = "rgba(" + col[0] + "," + col[1] + "," + col[2] + "," + a.toFixed(3) + ")";
			ctx.fillRect(sx, sy, 1, 1);
			if (cross && b > GLINT_CROSS_MIN) {
				ctx.fillStyle = "rgba(" + col[0] + "," + col[1] + "," + col[2] + "," + (a * 0.45).toFixed(3) + ")";
				ctx.fillRect(sx - 1, sy, 1, 1); ctx.fillRect(sx + 1, sy, 1, 1); ctx.fillRect(sx, sy - 1, 1, 1); ctx.fillRect(sx, sy + 1, 1, 1);
			}
			if (sprite && b > BLOOM_MIN) { ctx.globalAlpha = Math.min(1, c.bloom * b * BLOOM_ALPHA); ctx.drawImage(sprite, sx - BLOOM_RADIUS, sy - BLOOM_RADIUS); ctx.globalAlpha = 1; }
			lit++;
		}
		ctx.restore();
		return lit;
	}

	function units(x, y) { return P.c ? baseDepth(Math.round(x), Math.round(y)) / P.c.depth_px : 0; }
	function flat() { return tier().flat; }
	function footprintsThin() { return P.intensity < FOOTPRINT_THIN_BELOW; }
	return { setMap, setParams, setCaps, compose, drawGlints, drawObject, stampFoot, stampTrail, stampShape, baseDepth, units, onGrass, flat, footprintsThin,
		stats, tier, maskOf, artOf, capImage, capRender, capRange, setCap, lipFor, setBankShades, setBankShade, capOpts: () => (P.c ? capOpts() : null), CAP_PAD, SNOW_RGB, constants: { FLAT_BELOW, DRIFT_FINE_FROM, DRIFT_MID_FROM, DISTURB_FINE_FROM, FOOTPRINT_THIN_BELOW,
			TRAIL_THIN_BELOW, GLINT_CROSS_FROM, GLINT_BLOOM_FROM, GLINT_SPARSE_SCALE } };
})();
