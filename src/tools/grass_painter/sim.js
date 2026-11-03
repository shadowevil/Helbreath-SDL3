"use strict";
// The blade-of-grass simulation's page half (HB-0741, HB-0826). The bake lives in grass_core.js; this file holds:
//   the map     - every tile cell, every object (bucketed per chunk) and the per-tile-id masks of the WHOLE map: the editor
//                 pans anywhere, and its ground / world art is drawn per chunk from the tile atlas on demand.
//   the window  - WINDOW_CHUNKS x WINDOW_CHUNKS client chunks (8 x 8 tiles each) round the view: the only grass baked and
//                 held. As the view moves, chunks entering it bake on Web Workers (nearest the view's centre first) and
//                 chunks leaving it are freed. A chunk keeps drawing its last bake until the new one lands, so a look
//                 change or a stroke never blanks grass that is already there.
//   frame       - every frame: sway each blade in the clip, write its pixels with a depth test, composite over the world.
//
// The depth rule mirrors the client (read only; cited in README.md):
//   draw order   band, tile_y, tile_x                          in_game_screen_world_draw.cpp:568-579
//   object row   tile_y + 0.5 (depth_tile_center_row)          in_game_screen_lighting.cpp:1021-1022, in_game_screen.h:999
//   subject row  world_y / 32 (a light's own row)              in_game_screen_lighting.cpp:112-116
//   hidden when  the stamp's row is nearer (greater) than the subject's row
const GrassSim = (() => {
	const { TILE, NO_OCCLUDER, DEPTH_TILE_CENTER_ROW, SUN_FILL, MOON_FILL, NIGHT_AMOUNT, GUST_RATE, GUST_SHARPNESS, FLUTTER_RATE,
		FLUTTER_SHARE, FLICKER_SLOW, FLICKER_FAST, FLICKER_POW, FLICKER_PX, DECAL_CATEGORY, MAX_BLADE_PX, MIN_BLADE_CAP_PX, MAX_SWAY_PX, MAX_TUFT_RADIUS,
		CHUNK_TILES, CHUNK_PX, DENSE_BIT } = GrassCore.K;
	// 4 x 4 chunks = 32 x 32 tiles: under the 35 x 35 cap (HB-0826), and with the view's centre kept 11.25 .. 20.75 tiles in
	// (WINDOW_SLACK), it always holds the game view's 640 x 640 px follow clip plus a blade's reach round it
	const WINDOW_CHUNKS = 4, WINDOW_PX = WINDOW_CHUNKS * CHUNK_PX, WINDOW_MASK = WINDOW_PX - 1, WINDOW_SHIFT = Math.log2(WINDOW_PX);
	const WINDOW_SLACK_TILES = 0.75;   // the window moves only when the centre leaves the middle chunk span by this much
	// a moving view leads the window: LEAD_SECONDS of the pan ahead, at most LEAD_MAX_TILES; below VELOCITY_MIN_TILES / s
	// the window stays put while the centre is still inside its span (no flicker from a slow drag)
	const LEAD_SECONDS = 0.8, LEAD_MAX_TILES = 6, VELOCITY_MIN_TILES = 2, VELOCITY_SMOOTH_S = 0.25;
	const MAX_WORKERS = 6, WORKER_SPARE_CORES = 2;   // leave the page's own thread and one more core free
	const MAX_CACHED_CANVASES = 192;   // ground / world chunk canvases kept for the editor (256 KB each)

	const M = { ready: false };   // the map
	const chunks = new Map();      // chunk key -> the chunk (held: in the window)
	let VERSION = 0;   // bumped by every change to what a frame draws from: a still page can skip a redraw (HB-0824)
	let seq = 0;       // bake request counter: a chunk drawing an older bake than it wants is re-queued
	const keyOf = (cx, cy) => cy * 65536 + cx;

	// ---- the map -----------------------------------------------------------------------------------------------------
	// data: the /api/map answer. atlas: its loaded atlas <img>. frames: display id -> loaded <img> (null = no art).
	// maskOf(tile id) -> { mask: Uint8Array(1024) 0 / 1 / 2, source: 1 painted | 2 suggested } or null, read when a job is built.
	const INT16_MAX = 32767;   // a blade's x, y are map px in an Int16Array: up to 1023 tiles a side
	function setMap(data, atlas, frames, maskOf) {
		if (data.w * TILE > INT16_MAX || data.h * TILE > INT16_MAX) throw new Error("map " + data.map + " is wider than 1023 tiles: blade px overflow Int16");
		dropAll();
		const c = document.createElement("canvas");
		c.width = atlas.naturalWidth; c.height = atlas.naturalHeight;
		const g = c.getContext("2d", { willReadFrequently: true });
		g.drawImage(atlas, 0, 0);
		const slot = new Map(data.atlas.ids.map((id, i) => [id, i]));
		Object.assign(M, { ready: true, map: data.map, w: data.w, h: data.h, W: data.w * TILE, H: data.h * TILE, cells: data.cells,
			objects: data.objects, frames, maskOf, atlas, atlasPx: g.getImageData(0, 0, c.width, c.height).data, atlasW: c.width,
			columns: data.atlas.columns, slot, chunksX: Math.ceil(data.w / CHUNK_TILES), chunksY: Math.ceil(data.h / CHUNK_TILES),
			alpha: new Map(), canvases: new Map(), win: null, press: null, overlay: null });
		data.objects.forEach((o, i) => { o.i = i; o.cols = GrassCore.depthColumns(o); });
		// per chunk: the objects whose art or footprint touches it, in draw order
		M.buckets = new Map();
		M.blocked = new Uint8Array(M.w * M.h);
		for (const o of data.objects) {
			const fp = o.footprint == null ? [[0, 0]] : o.footprint;
			let x0 = (o.x * TILE) + o.frame.pivot_x, y0 = (o.y * TILE) + o.frame.pivot_y, x1 = x0 + o.frame.w, y1 = y0 + o.frame.h;
			for (const [dx, dy] of fp) {
				const tx = o.x + dx, ty = o.y + dy;
				if (o.footprint != null && tx >= 0 && ty >= 0 && tx < M.w && ty < M.h) M.blocked[ty * M.w + tx] = 1;   // no entry = walk-over, blocks nothing (HB-0830)
				x0 = Math.min(x0, tx * TILE); y0 = Math.min(y0, ty * TILE); x1 = Math.max(x1, (tx + 1) * TILE); y1 = Math.max(y1, (ty + 1) * TILE);
			}
			o.rect = { x0, y0, x1, y1 };
			const cx0 = Math.max(0, Math.floor(x0 / CHUNK_PX)), cx1 = Math.min(M.chunksX - 1, Math.floor((x1 - 1) / CHUNK_PX));
			const cy0 = Math.max(0, Math.floor(y0 / CHUNK_PX)), cy1 = Math.min(M.chunksY - 1, Math.floor((y1 - 1) / CHUNK_PX));
			for (let cy = cy0; cy <= cy1; cy++) for (let cx = cx0; cx <= cx1; cx++) {
				const k = keyOf(cx, cy);
				if (M.buckets.has(k)) M.buckets.get(k).push(o); else M.buckets.set(k, [o]);
			}
		}
		M.depth = new Float32Array(WINDOW_PX * WINDOW_PX).fill(NO_OCCLUDER);   // the window's occluder rows, toroidal
		G.depthDirty = "all";
		VERSION++;
	}
	// the objects whose art or footprint touches the map px rect, in draw order
	function objectsIn(r) {
		if (!M.ready) return [];
		const seen = new Set(), out = [];
		const cx0 = Math.max(0, Math.floor(r.x0 / CHUNK_PX)), cx1 = Math.min(M.chunksX - 1, Math.floor((r.x1 - 1) / CHUNK_PX));
		const cy0 = Math.max(0, Math.floor(r.y0 / CHUNK_PX)), cy1 = Math.min(M.chunksY - 1, Math.floor((r.y1 - 1) / CHUNK_PX));
		for (let cy = cy0; cy <= cy1; cy++) for (let cx = cx0; cx <= cx1; cx++) {
			for (const o of M.buckets.get(keyOf(cx, cy)) || []) {
				if (seen.has(o.i) || o.rect.x1 <= r.x0 || o.rect.x0 >= r.x1 || o.rect.y1 <= r.y0 || o.rect.y0 >= r.y1) continue;
				seen.add(o.i); out.push(o);
			}
		}
		return out.sort((a, b) => a.i - b.i);
	}
	// the draw order of a list already in map order: flat decals first (they never occlude), else as placed
	function drawOrder(list) {
		if (M.decals !== "ground") return list;
		return list.filter(o => o.category === DECAL_CATEGORY).concat(list.filter(o => o.category !== DECAL_CATEGORY));
	}
	// the atlas byte index of map px (x, y)'s ground, -1 = no art there
	function groundIndex(x, y) {
		if (!M.ready || x < 0 || y < 0 || x >= M.W || y >= M.H) return -1;
		const s = M.slot.get(M.cells[((y / TILE) | 0) * M.w + ((x / TILE) | 0)]);
		if (s === undefined) return -1;
		return (((((s / M.columns) | 0) * TILE) + (y % TILE)) * M.atlasW + (s % M.columns) * TILE + (x % TILE)) * 4;
	}
	const BLACK_OPAQUE = [0, 0, 0, 255];   // a tile with no art: the area ground's fill
	// RGBA of a map tile rect (tiles), as the area ground would hold it
	function groundOf(tx0, ty0, w, h) {
		const W = w * TILE, out = new Uint8ClampedArray(W * h * TILE * 4);
		for (let ty = 0; ty < h; ty++) for (let tx = 0; tx < w; tx++) {
			const s = M.slot.get(M.cells[(ty0 + ty) * M.w + tx0 + tx]);
			for (let y = 0; y < TILE; y++) {
				const o = ((ty * TILE + y) * W + tx * TILE) * 4;
				if (s === undefined) { for (let x = 0; x < TILE; x++) out.set(BLACK_OPAQUE, o + x * 4); continue; }
				const a = ((((s / M.columns) | 0) * TILE + y) * M.atlasW + (s % M.columns) * TILE) * 4;
				out.set(M.atlasPx.subarray(a, a + TILE * 4), o);
			}
		}
		return out;
	}
	// a chunk's ground (objects false) or ground plus objects in the client's order, for the editor and the game view.
	// peek: only a canvas already made, else null
	function chunkCanvas(cx, cy, objects, peek) {
		const k = keyOf(cx, cy) * 4 + (objects ? (M.decals === "ground" ? 2 : 1) : 0);
		let c = M.canvases.get(k);
		if (peek) return c || null;
		if (c) { M.canvases.delete(k); M.canvases.set(k, c); return c; }   // most recently used last
		c = document.createElement("canvas");
		c.width = c.height = CHUNK_PX;
		const g = c.getContext("2d");
		const tx0 = cx * CHUNK_TILES, ty0 = cy * CHUNK_TILES;
		for (let ty = ty0; ty < Math.min(M.h, ty0 + CHUNK_TILES); ty++) for (let tx = tx0; tx < Math.min(M.w, tx0 + CHUNK_TILES); tx++) {
			const s = M.slot.get(M.cells[ty * M.w + tx]), dx = (tx - tx0) * TILE, dy = (ty - ty0) * TILE;
			if (s === undefined) { g.fillStyle = "#000"; g.fillRect(dx, dy, TILE, TILE); continue; }
			g.drawImage(M.atlas, (s % M.columns) * TILE, ((s / M.columns) | 0) * TILE, TILE, TILE, dx, dy, TILE, TILE);
		}
		if (objects) {
			for (const o of drawOrder(M.buckets.get(keyOf(cx, cy)) || [])) {
				const img = M.frames[o.d];
				if (img) g.drawImage(img, o.x * TILE + o.frame.pivot_x - cx * CHUNK_PX, o.y * TILE + o.frame.pivot_y - cy * CHUNK_PX);
			}
		}
		M.canvases.set(k, c);
		while (M.canvases.size > MAX_CACHED_CANVASES) M.canvases.delete(M.canvases.keys().next().value);
		return c;
	}
	// a frame's alpha (for the hit test), read once
	function alphaOf(d) {
		if (M.alpha.has(d)) return M.alpha.get(d);
		const img = M.frames[d];
		let a = null;
		if (img) {
			const c = document.createElement("canvas");
			c.width = img.naturalWidth; c.height = img.naturalHeight;
			const g = c.getContext("2d", { willReadFrequently: true });
			g.drawImage(img, 0, 0);
			a = g.getImageData(0, 0, c.width, c.height).data;
		}
		M.alpha.set(d, a);
		return a;
	}
	// the front-most object whose art covers map px (x, y) - the stamp's own rule (flat decals never cover)
	function coverAt(x, y) {
		if (!M.ready || x < 0 || y < 0 || x >= M.W || y >= M.H) return null;
		const list = drawOrder(M.buckets.get(keyOf((x / CHUNK_PX) | 0, (y / CHUNK_PX) | 0)) || []);
		for (let k = list.length - 1; k >= 0; k--) {
			const o = list[k];
			if (M.decals === "ground" && o.category === DECAL_CATEGORY) continue;
			const lx = x - o.x * TILE - o.frame.pivot_x, ly = y - o.y * TILE - o.frame.pivot_y;
			if (lx < 0 || ly < 0 || lx >= o.frame.w || ly >= o.frame.h) continue;
			const a = alphaOf(o.d);
			if (a && a[(ly * o.frame.w + lx) * 4 + 3] >= 1) return o;
		}
		return null;
	}

	// ---- the bake: what the chunks are baked with, and the workers ------------------------------------------------------
	const B = { look: null, opts: null, key: "", margin: 1, workers: [], fallback: false, queue: null, fill: null, lastFill: null, bakes: 0, bakeMs: 0 };
	// look / opts: what the bake reads; key: its identity (the page leaves out what only a frame reads). A new key re-queues
	// every held chunk; the old bakes keep drawing until the new ones land.
	function setBake(look, opts, key) {
		const flatChanged = M.decals !== opts.decals;
		M.decals = opts.decals;
		if (flatChanged) { M.canvases.clear(); M.overlay = null; VERSION++; }
		B.look = look; B.opts = opts;
		if (key === B.key) return;
		B.key = key; B.margin = GrassCore.chunkMargin(look);
		for (const C of chunks.values()) rewant(C);
		pump();
	}
	// a mask edit: every held chunk whose bake read one of these tile ids re-queues
	function masksChanged(ids) {
		const want = new Set(ids);
		if (!want.size) return;
		for (const C of chunks.values()) {
			for (const id of want) if (C.ids.has(id)) { rewant(C); break; }
		}
		pump();
	}
	// A bake that throws is retried CHUNK_TRIES times, BACKOFF_MS doubling between, then the chunk is marked failed for that
	// request (shown on the page) and skipped; a new request (look, stroke, map) clears it.
	const CHUNK_TRIES = 3, BACKOFF_MS = 250;
	function rewant(C) { C.want = ++seq; C.fails = 0; C.retryAt = 0; }
	const isFailed = (C) => C.failedAt === C.want;
	const isPending = (C) => C.have < C.want && !isFailed(C);
	function bakeFailed(C, error) {
		C.fails = (C.fails || 0) + 1;
		console.warn("grass chunk " + C.cx + "," + C.cy + " bake failed (try " + C.fails + " of " + CHUNK_TRIES + "): " + error);
		if (C.fails >= CHUNK_TRIES) { C.failedAt = C.want; VERSION++; return; }
		const wait = BACKOFF_MS * Math.pow(2, C.fails - 1);
		C.retryAt = performance.now() + wait;
		setTimeout(pump, wait);
	}
	function startWorkers() {
		if (B.workers.length || B.fallback) return;
		const n = Math.max(1, Math.min(MAX_WORKERS, (navigator.hardwareConcurrency || 4) - WORKER_SPARE_CORES));
		try {
			for (let i = 0; i < n; i++) {
				const w = new Worker("sim_worker.js");
				const slot = { w, job: null, dead: false };
				w.onmessage = e => finished(slot, e.data);
				w.onerror = e => { e.preventDefault(); console.warn("grass worker failed: " + e.message); slot.dead = true; requeue(slot); };
				B.workers.push(slot);
			}
		} catch (e) { console.warn("no Web Workers (" + e.message + ") - baking on the page"); B.fallback = true; }
	}
	function requeue(slot) {
		const job = slot.job; slot.job = null;
		if (job) { const C = chunks.get(job.key); if (C && C.flight === job.ver) C.flight = -1; }
		if (B.workers.every(s => s.dead)) { B.workers = []; B.fallback = true; }
		pump();
	}
	// the job for chunk C: its core grown by the look's margin, clamped to the map
	function buildJob(C) {
		const m = B.margin, tx0 = Math.max(0, C.cx * CHUNK_TILES - m), ty0 = Math.max(0, C.cy * CHUNK_TILES - m);
		const tx1 = Math.min(M.w, (C.cx + 1) * CHUNK_TILES + m), ty1 = Math.min(M.h, (C.cy + 1) * CHUNK_TILES + m);
		const w = tx1 - tx0, h = ty1 - ty0, cells = new Array(w * h);
		for (let ty = 0; ty < h; ty++) for (let tx = 0; tx < w; tx++) cells[ty * w + tx] = M.cells[(ty0 + ty) * M.w + tx0 + tx];
		const ids = new Set(cells), masks = [];
		for (const id of ids) { const e = id ? M.maskOf(id) : null; if (e) masks.push([id, e.mask.slice(), e.source]); }
		const objects = objectsIn({ x0: tx0 * TILE, y0: ty0 * TILE, x1: tx1 * TILE, y1: ty1 * TILE }).map(o =>
			({ d: o.d, x: o.x, y: o.y, category: o.category, footprint: o.footprint, frame: o.frame }));
		C.ids = ids;
		return { key: C.key, ver: C.want, gen: M.gen, area: { map: M.map, x0: tx0, y0: ty0, w, h, cells, objects }, ground: groundOf(tx0, ty0, w, h),
			masks, look: B.look, opts: B.opts, passIds: GrassCore.passIds(B.look),
			core: { tx: C.cx * CHUNK_TILES - tx0, ty: C.cy * CHUNK_TILES - ty0, w: Math.min(CHUNK_TILES, M.w - C.cx * CHUNK_TILES), h: Math.min(CHUNK_TILES, M.h - C.cy * CHUNK_TILES) } };
	}
	// the next chunk to bake: the one wanting a newer bake nearest the view's centre
	function nextChunk() {
		let best = null, bestD = Infinity;
		const now = performance.now();
		for (const C of chunks.values()) {
			if (!isPending(C) || C.flight >= 0 || C.retryAt > now) continue;
			const d = Math.hypot((C.cx + 0.5) * CHUNK_PX - M.cx, (C.cy + 0.5) * CHUNK_PX - M.cy);
			if (d < bestD) { bestD = d; best = C; }
		}
		return best;
	}
	function pump() {
		if (!M.ready || !B.look) return;
		startWorkers();
		const pending = baking();
		if (pending && !B.fill) B.fill = { t0: performance.now(), chunks: pending, ms: 0 };
		if (B.fallback) {
			if (B.queue) return;
			const C = nextChunk(); if (!C) return;
			C.flight = C.want;
			const ticket = { key: C.key, ver: C.want, gen: M.gen };
			B.queue = setTimeout(() => {   // one chunk per task on the page: the page stays responsive between them
				B.queue = null;
				// the map or the chunk may have changed since: then this ticket is stale and only pumps the next
				const D = ticket.gen === M.gen ? chunks.get(ticket.key) : null;
				if (!D || D.flight !== ticket.ver) { pump(); return; }
				let msg = null;
				try {
					const job = buildJob(D), frames = {};
					for (const o of job.area.objects) if (!(o.d in frames)) frames[o.d] = alphaOf(o.d);
					msg = { out: GrassCore.bakeChunk(job, frames) };
				} catch (e) { msg = { error: e && e.message || String(e) }; }
				finally { finished(null, Object.assign(msg || { error: "no result" }, { job: ticket })); }
			}, 0);
			return;
		}
		for (const slot of B.workers) {
			if (slot.job || slot.dead) continue;
			const C = nextChunk(); if (!C) break;
			C.flight = C.want;
			const job = buildJob(C);
			slot.job = { key: job.key, ver: job.ver, gen: job.gen };
			slot.w.postMessage(Object.assign(job, { id: job.ver }), [job.ground.buffer]);
		}
	}
	function finished(slot, msg) {
		const job = slot ? slot.job : msg.job;
		if (slot) slot.job = null;
		const C = job && job.gen === M.gen ? chunks.get(job.key) : null;
		if (C && C.flight === job.ver) C.flight = -1;
		if (msg.error) { if (C && job.ver === C.want) bakeFailed(C, msg.error); }
		else if (C && job.ver > C.have) install(C, job.ver, msg.out);
		if (!baking() && B.fill) { B.fill.ms = performance.now() - B.fill.t0; B.lastFill = B.fill; B.fill = null; }
		pump();
	}
	// a baked chunk replaces its old bake (which drew until now)
	function install(C, ver, out) {
		freeCells(C);
		const cells = new Array(CHUNK_TILES * CHUNK_TILES).fill(null), s = out.start;
		for (let c = 0; c < cells.length; c++) {
			const n = s[c + 1] - s[c];
			if (!n) continue;
			const R = { n, C };
			for (const [k, a] of Object.entries(out.blades)) R[k] = a.subarray(s[c], s[c + 1]);
			cells[c] = R;
		}
		Object.assign(C, { have: ver, cells, colour: out.colour, blades: out.blades_n, ms: out.ms, tintCanvas: null, tintKey: null, fails: 0 });
		B.bakes++; B.bakeMs += out.ms;
		// the window's occluder rows: the chunk's slot (cx, cy mod WINDOW_CHUNKS)
		const sx = (C.cx * CHUNK_PX) & WINDOW_MASK, sy = (C.cy * CHUNK_PX) & WINDOW_MASK;
		for (let y = 0; y < CHUNK_PX; y++) M.depth.set(out.depth.subarray(y * CHUNK_PX, (y + 1) * CHUNK_PX), (sy + y) * WINDOW_PX + sx);
		markDepth(C);
		M.overlay = null; M.composed = null;
		VERSION++;
	}
	function freeCells(C) { if (C.cells) for (const R of C.cells) glFree(R); C.cells = null; }
	function markDepth(C) { if (G.depthDirty !== "all") (G.depthDirty = G.depthDirty || new Set()).add(C); }
	function dropAll() {
		for (const C of chunks.values()) freeCells(C);
		chunks.clear();
		if (B.queue) { clearTimeout(B.queue); B.queue = null; }   // a page bake queued for the old map never runs
		B.fill = null; M.ready = false;
		M.gen = (M.gen || 0) + 1;   // results still on their way belong to the old map: finished drops them
		VERSION++;
	}

	// ---- the window: which chunks are held ---------------------------------------------------------------------------
	// (x, y): the view's centre in map px. The window moves a chunk at a time; chunks leaving it are freed and the slots of
	// chunks entering it read as no occluder until their bake lands.
	function setView(x, y) {
		if (!M.ready) return;
		// the pan's velocity (tiles / s, smoothed): the window leans the way the view moves, so the chunks ahead bake first
		const now = performance.now(), V = M.vel || (M.vel = { x: 0, y: 0, t: now, px: x, py: y });
		const dt = Math.max(1, now - V.t) / 1000, k = Math.min(1, dt / VELOCITY_SMOOTH_S);
		V.x += ((x - V.px) / TILE / dt - V.x) * k; V.y += ((y - V.py) / TILE / dt - V.y) * k;
		V.t = now; V.px = x; V.py = y;
		M.cx = x; M.cy = y;
		const lo = WINDOW_CHUNKS * CHUNK_TILES / 2 - CHUNK_TILES / 2 - WINDOW_SLACK_TILES, hi = WINDOW_CHUNKS * CHUNK_TILES / 2 + CHUNK_TILES / 2 + WINDOW_SLACK_TILES;
		const pick = (c, v, n, cur) => {
			if (n <= WINDOW_CHUNKS) return 0;
			const t = c / TILE, max = n - WINDOW_CHUNKS, mid = WINDOW_CHUNKS * CHUNK_TILES / 2;
			const ok = (w) => w === Math.max(0, Math.min(max, w)) && ((t - w * CHUNK_TILES >= lo || w === 0) && (t - w * CHUNK_TILES <= hi || w === max));
			if (cur != null && ok(cur) && Math.abs(v) < VELOCITY_MIN_TILES) return cur;
			// the view's centre stays lo .. hi tiles in (the follow clip and a blade's reach always inside); the lead picks
			// among the origins that keep it there
			const lead = Math.max(-LEAD_MAX_TILES, Math.min(LEAD_MAX_TILES, v * LEAD_SECONDS));
			const want = Math.round((t + lead - mid) / CHUNK_TILES);
			for (const w of [want, want - Math.sign(lead || 1), want + Math.sign(lead || 1), cur]) if (w != null && ok(w)) return w;
			return Math.max(0, Math.min(max, Math.round((t - mid) / CHUNK_TILES)));
		};
		const wx = pick(x, V.x, M.chunksX, M.win && M.win.cx), wy = pick(y, V.y, M.chunksY, M.win && M.win.cy);
		if (M.win && M.win.cx === wx && M.win.cy === wy) { pump(); return; }
		M.win = { cx: wx, cy: wy, x0: wx * CHUNK_PX, y0: wy * CHUNK_PX, x1: Math.min(M.W, (wx + WINDOW_CHUNKS) * CHUNK_PX), y1: Math.min(M.H, (wy + WINDOW_CHUNKS) * CHUNK_PX) };
		const keep = new Set();
		for (let cy = wy; cy < Math.min(M.chunksY, wy + WINDOW_CHUNKS); cy++) for (let cx = wx; cx < Math.min(M.chunksX, wx + WINDOW_CHUNKS); cx++) {
			const k = keyOf(cx, cy);
			keep.add(k);
			if (chunks.has(k)) continue;
			const C = { key: k, cx, cy, want: ++seq, have: -1, flight: -1, fails: 0, retryAt: 0, failedAt: -1, cells: null, colour: null, ids: new Set(), blades: 0 };
			chunks.set(k, C);
			const sx = (cx * CHUNK_PX) & WINDOW_MASK, sy = (cy * CHUNK_PX) & WINDOW_MASK;
			for (let yy = 0; yy < CHUNK_PX; yy++) M.depth.fill(NO_OCCLUDER, (sy + yy) * WINDOW_PX + sx, (sy + yy) * WINDOW_PX + sx + CHUNK_PX);
			markDepth(C);
		}
		for (const [k, C] of chunks) if (!keep.has(k)) { freeCells(C); chunks.delete(k); if (G.depthDirty instanceof Set) G.depthDirty.delete(C); }
		M.overlay = null; M.composed = null;
		VERSION++;
		pump();
	}
	// the held blades of tile (tx, ty), null = none
	function cellAt(tx, ty) {
		const C = chunks.get(keyOf((tx / CHUNK_TILES) | 0, (ty / CHUNK_TILES) | 0));
		return C && C.cells ? C.cells[(ty % CHUNK_TILES) * CHUNK_TILES + (tx % CHUNK_TILES)] : null;
	}
	// a map px column / row's slot in the toroidal window, -1 outside it: a blade swaying past the window's edge reads no
	// occluder there, never the opposite side's rows
	const winCol = (x) => (M.win && x - M.win.x0 >>> 0 < WINDOW_PX ? x & WINDOW_MASK : -1);
	const winRow = (y) => (M.win && y - M.win.y0 >>> 0 < WINDOW_PX ? (y & WINDOW_MASK) << WINDOW_SHIFT : -1);
	function depthAt(x, y) {
		const c = winCol(x), r = winRow(y);
		return c < 0 || r < 0 ? NO_OCCLUDER : M.depth[r | c];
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
	const S = {};   // the frame's reused buffers
	function ensureBladeImage(w, h) {
		if (!S.blades || S.blades.width !== w || S.blades.height !== h) {
			S.blades = document.createElement("canvas");
			S.blades.width = w; S.blades.height = h;
			S.bladeCtx = S.blades.getContext("2d");
			S.bladeImage = S.bladeCtx.createImageData(w, h);
			S.bladeWords = new Uint32Array(S.bladeImage.data.buffer);
		}
	}
	// Density and heights act in place (no rebake): every candidate blade is baked at full density with its own stable
	// threshold, and a frame decides which are shown (the live pass density) and how tall (the live height_min / height_max).
	function passTable(look) {
		const T = { d: [], lo: [], hi: [], cap: [] };
		for (const p of look.passes) {
			const id = GrassCore.passId(p.name);
			T.d[id] = p.density / 100; T.lo[id] = Math.min(p.height_min, p.height_max); T.hi[id] = Math.max(p.height_min, p.height_max);
			T.cap[id] = Math.max(MIN_BLADE_CAP_PX, Math.min(MAX_BLADE_PX, T.hi[id]));   // the client: clamp(height_max, 12, 32)
		}
		return T;
	}
	// 0 = the blade is hidden at the live density, else its height in rows
	function visibleHeight(R, i, T) {
		const id = R.pid[i], d = T.d[id];
		if (d === undefined || !(d > R.vmin[i] && d <= R.vmax[i])) return 0;
		return Math.max(1, Math.min(T.cap[id], Math.round(T.lo[id] * R.ha[i] + T.hi[id] * R.hb[i] + R.hc[i])));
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
	const TONE_MAX = 2.5, BYTE_MAX = 255, PATCH_OFFSETS = [[0, 0], [1, 0], [0, -1], [1, -1]];
	function saturate(v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
	function quantTone(v) { return Math.round(Math.min(TONE_MAX, Math.max(0, v)) / TONE_MAX * BYTE_MAX) / BYTE_MAX * TONE_MAX; }
	// the ground colour of a chunk colour-rect px o (0..1 per channel) after the grass tint: ground * (1 - a) + tint * a
	function groundRgb(col, o, tint, out) {
		const q = o * 4, gd = col.ground;
		let r = gd[q], g = gd[q + 1], b = gd[q + 2];
		if (tint) {
			const a = tint[q + 3] / BYTE_MAX;
			if (a > 0) { r = r * (1 - a) + tint[q] * a; g = g * (1 - a) + tint[q + 1] * a; b = b * (1 - a) + tint[q + 2] * a; }
		}
		out[0] = r / BYTE_MAX; out[1] = g / BYTE_MAX; out[2] = b / BYTE_MAX;
	}
	const PATCH_AVG = [0, 0, 0], PATCH_PX = [0, 0, 0];
	// (rx, ry): map px. col: the blade's chunk colour rect (it holds the root's patch; clamped at the map's edge as an area's)
	function patchAverage(col, rx, ry, tint) {
		let n = 0, r = 0, g = 0, b = 0;
		for (const [dx, dy] of PATCH_OFFSETS) {
			const x = rx + dx - col.x0, y = ry + dy - col.y0;
			if (x < 0 || y < 0 || x >= col.w || y >= col.h) continue;
			const o = y * col.w + x;
			if (!(col.mask[o] & 3)) continue;
			groundRgb(col, o, tint, PATCH_PX);
			r += PATCH_PX[0]; g += PATCH_PX[1]; b += PATCH_PX[2]; n++;
		}
		if (!n) { groundRgb(col, (ry - col.y0) * col.w + rx - col.x0, tint, PATCH_PX); PATCH_AVG[0] = PATCH_PX[0]; PATCH_AVG[1] = PATCH_PX[1]; PATCH_AVG[2] = PATCH_PX[2]; return PATCH_AVG; }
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
	// weightOf(display id) -> 0..1; called again whenever a weight changes (no rebake). Builds, per map tile, the pressing
	// tiles whose widest reach touches it (the live reach is read per blade).
	function setPush(weightOf) {
		if (!M.ready) return { objects: 0 };
		M.press = new Map();
		M.pressEpoch = (M.pressEpoch || 0) + 1; VERSION++;   // the GPU path's per-blade press follows
		let used = 0;
		for (const obj of M.objects) {
			const w = weightOf(obj.d);
			if (!(w > 0)) continue;
			used++;
			for (const [dx, dy] of obj.footprint == null ? [[0, 0]] : obj.footprint) {
				const left = (obj.x + dx) * TILE, top = (obj.y + dy) * TILE;
				const cx0 = Math.max(0, Math.floor((left - PRESS_CELL_MARGIN_PX) / TILE)), cx1 = Math.min(M.w - 1, Math.floor((left + TILE + PRESS_CELL_MARGIN_PX) / TILE));
				const cy0 = Math.max(0, Math.floor((top - PRESS_CELL_MARGIN_PX) / TILE)), cy1 = Math.min(M.h - 1, Math.floor((top + TILE + PRESS_CELL_MARGIN_PX) / TILE));
				const tile = { left, top, w };
				for (let cy = cy0; cy <= cy1; cy++) for (let cx = cx0; cx <= cx1; cx++) {
					const ci = cy * M.w + cx;
					if (M.press.has(ci)) M.press.get(ci).push(tile); else M.press.set(ci, [tile]);
				}
			}
		}
		return { objects: used };
	}
	const pressOf = (tx, ty) => (M.press && M.press.get(ty * M.w + tx)) || null;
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
	// the tiles a clip can draw blades from
	function cellRange(clip) {
		const reach = MAX_SWAY_PX + MAX_TUFT_RADIUS + PRESS_PUSH_MAX_PX;
		return [Math.max(0, Math.floor((clip.x - reach) / TILE)), Math.min(M.w - 1, Math.floor((clip.x + clip.w + reach) / TILE)),
			Math.max(0, Math.floor((clip.y - MAX_TUFT_RADIUS) / TILE)), Math.min(M.h - 1, Math.floor((clip.y + clip.h + MAX_BLADE_PX + MAX_TUFT_RADIUS) / TILE))];
	}

	// Per cell, what every frame would otherwise recompute for every blade (HB-0824): its height at the live density (h0),
	// its patch colour, and its Standard row colours at that height. None of it moves with the wind; it is rebuilt only
	// when the heights or tones change (key) - a mask or tint change comes as a new bake, with new cells. Same maths, same
	// order, so the pixels are identical to computing it per frame.
	function standardWord(avg, a, shade, dark, light, f) {
		const k = quantTone(shade * (dark + (light - dark) * f));
		const cr = Math.round(saturate(avg[a] * k) * BYTE_MAX), cg = Math.round(saturate(avg[a + 1] * k) * BYTE_MAX), cb = Math.round(saturate(avg[a + 2] * k) * BYTE_MAX);
		return (0xff000000 | (cb << 16) | (cg << 8) | cr) >>> 0;
	}
	// the look's share of the cache as one integer: bumped when the live heights, the tones or the tint's presence change
	const LOOK_KEY = { d: [], lo: [], hi: [], tint: "", dark: NaN, light: NaN, epoch: 0 };
	function sameList(a, b) {
		if (a.length !== b.length) return false;
		for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
		return true;
	}
	function frameKey(T, tintOn, dark, light) {
		const K = LOOK_KEY, tint = tintOn ? tintKey() : "";   // the live tint sliders recolour the patches too
		if (!sameList(K.d, T.d) || !sameList(K.lo, T.lo) || !sameList(K.hi, T.hi) || K.tint !== tint || K.dark !== dark || K.light !== light) {
			Object.assign(K, { d: T.d.slice(), lo: T.lo.slice(), hi: T.hi.slice(), tint, dark, light, epoch: K.epoch + 1 });
		}
		return K.epoch;
	}
	// words: also the Standard row colours (only the CPU Standard path reads them)
	function cellCache(R, T, tintOn, dark, light, key, words) {
		const fresh = R.cKey === key;
		if (fresh && (!words || R.cWords)) return;
		const n = R.n;
		if (!fresh) {
			if (!R.h0) { R.h0 = new Uint8Array(n); R.wo = new Int32Array(n + 1); R.avg = new Float64Array(n * 3); }
			let total = 0;
			for (let i = 0; i < n; i++) { const h = visibleHeight(R, i, T); R.h0[i] = h; R.wo[i] = total; total += h; }
			R.wo[n] = total;
			const col = R.C.colour, tint = tintOn ? tintOf(R.C) : null;
			for (let i = 0; i < n; i++) {
				if (!R.h0[i]) continue;
				const avg = patchAverage(col, R.x[i], R.y[i], tint), a = i * 3;
				R.avg[a] = avg[0]; R.avg[a + 1] = avg[1]; R.avg[a + 2] = avg[2];
			}
			R.cKey = key; R.cWords = false;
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
		const T = passTable(look);
		windFrame(t, look);
		ensureBladeImage(clip.w, clip.h);
		const words = S.bladeWords;
		words.fill(0);
		let written = 0, hidden = 0, blades = 0;
		const dark = 1 - look.base_dark * 0.45, light = 1 + look.tip_light * 0.45, key = frameKey(T, tintOn, dark, light);
		const [tx0, tx1, ty0, ty1] = cellRange(clip);
		for (let ty = ty0; ty <= ty1; ty++) for (let tx = tx0; tx <= tx1; tx++) {
			const R = cellAt(tx, ty);
			if (!R) continue;
			cellCache(R, T, tintOn, dark, light, key, true);
			const list = displace ? pressOf(tx, ty) : null, H0 = R.h0, WO = R.wo, RW = R.words;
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
						const d = depthAt(x, py);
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
		const sx = sc.sx, sy = sc.sy, T = passTable(look);
		windFrame(t, look);
		const vw = vis.w, vh = vis.h;
		ensureBladeImage(vw, vh);
		ensureLayers(vw * vh);
		const Ly = S.lay, words = S.bladeWords, kept = Ly.kept;
		Ly.fa.fill(0); Ly.ba.fill(0); kept.fill(0);
		let written = 0, hidden = 0, blades = 0;
		const dark = 1 - look.base_dark * 0.45, light = 1 + look.tip_light * 0.45;
		const bw = shape.blade_width * 0.5 * sx, taper = shape.taper, rib = shape.midrib;
		// the world clip that can reach the visible rectangle (blades reach up to MAX_BLADE_PX above, a sway to the side)
		const sub = { x: clip.x + Math.floor(vis.x / sx), y: clip.y + Math.floor(vis.y / sy), w: Math.ceil(vw / sx) + 2, h: Math.ceil(vh / sy) + 2 };
		const [tx0, tx1, ty0, ty1] = cellRange(sub);
		const x0v = vis.x, y0v = vis.y, x1v = vis.x + vw, y1v = vis.y + vh;
		const key = frameKey(T, tintOn, dark, light);
		// the depth column of each visible output column: its window column, once per frame instead of per pixel
		if (!S.colW || S.colW.length < vw) S.colW = new Int32Array(vw);
		const colW = S.colW, depth = M.depth;
		for (let x = x0v; x < x1v; x++) colW[x - x0v] = winCol(clip.x + Math.floor((x + 0.5) / sx));
		for (let ty = ty1; ty >= ty0; ty--) for (let tx = tx1; tx >= tx0; tx--) {
			const R = cellAt(tx, ty);
			if (!R) continue;
			cellCache(R, T, tintOn, dark, light, key, false);
			const list = displace ? pressOf(tx, ty) : null, H0 = R.h0, AV = R.avg;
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
					const wy = clip.y + Math.floor((r + 0.5) / sy), rowBase = winRow(wy), lr = (r - y0v) * vw - x0v;
					for (let x = xa; x <= xb; x++) {
						const cov = saturate(Math.min(x + 1, cx + hw) - Math.max(x, cx - hw)) * rowCover;
						if (cov <= 0) continue;
						const cw = colW[x - x0v], d = rowBase < 0 || cw < 0 ? NO_OCCLUDER : depth[rowBase | cw];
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

	function fill(night) {
		return [0, 1, 2].map((i) => Math.round(SUN_FILL[i] * (1 - night) + MOON_FILL[i] * night));
	}
	// the look the frame draws with: the tint follows its live bald_tint and mound_shade (the bake carries only the inputs)
	let TINT_LOOK = null;
	const tintKey = () => TINT_LOOK.bald_tint + "|" + TINT_LOOK.mound_shade;
	// a chunk's tint layer (RGBA over its colour rect) at the live sliders, null when it draws nothing; made once per change
	function tintOf(C) {
		const tin = C.colour && C.colour.tintIn;
		if (!tin || !TINT_LOOK || !GrassCore.tintLive(TINT_LOOK)) return null;
		const key = tintKey();
		if (C.tintKey !== key) { C.tintPx = GrassCore.tintFrom(tin, TINT_LOOK, C.tintPx); C.tintKey = key; C.tintCanvas = null; }
		return C.tintPx;
	}
	// a chunk's ground tint layer (its core), as a canvas: the tint over the colour rect, less the margin
	function tintCanvas(C) {
		const px = tintOf(C);
		if (!px) return null;
		if (C.tintCanvas) return C.tintCanvas;
		const col = C.colour, ox = C.cx * CHUNK_PX - col.x0, oy = C.cy * CHUNK_PX - col.y0;
		const c = document.createElement("canvas");
		c.width = col.w; c.height = col.h;
		c.getContext("2d").putImageData(new ImageData(px, col.w, col.h), 0, 0, ox, oy, CHUNK_PX, CHUNK_PX);
		C.tintCanvas = c; C.tintOx = ox; C.tintOy = oy;
		return c;
	}
	// the world (ground + objects) and the ground tint under the clip, composed at 1x once per clip and chunk change (a frame
	// then scales one image, so no chunk seam shows at a fractional output scale)
	function composed(clip, tintOn) {
		const key = [clip.x, clip.y, clip.w, clip.h, tintOn && tintKey(), M.decals, VERSION].join();
		if (M.composed && M.composed.key === key) return M.composed;
		const make = (old) => { const c = old && old.width === clip.w && old.height === clip.h ? old : document.createElement("canvas"); c.width = clip.w; c.height = clip.h; return c; };
		const world = make(M.composed && M.composed.world), tint = make(M.composed && M.composed.tint);
		const gw = world.getContext("2d"), gt = tint.getContext("2d");
		gw.clearRect(0, 0, clip.w, clip.h); gt.clearRect(0, 0, clip.w, clip.h);
		let anyTint = false;
		for (let cy = Math.floor(clip.y / CHUNK_PX); cy * CHUNK_PX < clip.y + clip.h; cy++) for (let cx = Math.floor(clip.x / CHUNK_PX); cx * CHUNK_PX < clip.x + clip.w; cx++) {
			if (cx < 0 || cy < 0 || cx >= M.chunksX || cy >= M.chunksY) continue;
			gw.drawImage(chunkCanvas(cx, cy, true), cx * CHUNK_PX - clip.x, cy * CHUNK_PX - clip.y);
			const C = tintOn ? chunks.get(keyOf(cx, cy)) : null, tc = C ? tintCanvas(C) : null;
			if (tc) { gt.drawImage(tc, C.tintOx, C.tintOy, CHUNK_PX, CHUNK_PX, cx * CHUNK_PX - clip.x, cy * CHUNK_PX - clip.y, CHUNK_PX, CHUNK_PX); anyTint = true; }
		}
		M.composed = { key, world, tint, anyTint };
		return M.composed;
	}

	// ctx: a canvas sized clip.w x clip.h (map px). view: { blades, night, overlays: {roots, depth, footprint, mask} }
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
		// the world image is flattened, so the tint skips object-covered pixels; a client pass would tint the ground
		// layer before the objects are drawn
		TINT_LOOK = look;
		const tintOn = GrassCore.tintLive(look);
		const comp = composed(clip, tintOn);
		ctx.drawImage(comp.world, 0, 0, clip.w, clip.h, 0, 0, cw, ch);
		if (comp.anyTint) ctx.drawImage(comp.tint, 0, 0, clip.w, clip.h, 0, 0, cw, ch);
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
		if ((o.mask || o.roots || o.depth || o.footprint) && M.win) ctx.drawImage(overlay(o), clip.x - M.win.x0, clip.y - M.win.y0, clip.w, clip.h, 0, 0, cw, ch);
		ctx.restore();
		return stats;
	}

	// ---- GPU blades (HB-0824) ---------------------------------------------------------------------------------------------
	// WebGL2, one instanced quad per blade: the wind, the press, the row test and the depth test run in the shaders, so a
	// frame costs the CPU a few draw calls per tile cell. The bake stays on the CPU and is untouched (the client ports it bit
	// for bit); only the drawing moves. Standard writes the same hard pixels, last blade wins (the GPU keeps draw order).
	// High blends every blade's coverage in painter order ("over") where the CPU kept only the last two, and the wind is
	// float32: close, not identical (README sect. 5). ?cpu on the page URL draws on the CPU for comparison.
	// The occluder rows are the window's toroidal texture (map px & WINDOW_MASK), each chunk in its own slot.
	const TAU = Math.PI * 2;
	const GL_STATIC = 12, GL_DYNAMIC = 6;   // floats per blade: baked (x y row lean | ph sw gm fk | wave gust shade -), look (rgb | h0 strength push)
	const G = { tried: false, gl: null, canvas: null, depthDirty: "all" };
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
		uniform vec4 uClip;    // clip x, y (map px); vis x, y (output px)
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
		precision highp int;
		precision highp sampler2D;
		uniform sampler2D uDepth;   // the window's occluder rows (map px & ${WINDOW_MASK}), -1 = none
		uniform ivec2 uWin;         // the window's origin (map px): outside it there is no occluder, never a wrapped row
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
		bool occluded(ivec2 p) {
			ivec2 w = p - uWin;
			if (any(lessThan(w, ivec2(0))) || any(greaterThanEqual(w, ivec2(${WINDOW_PX})))) return false;
			float d = texelFetch(uDepth, p & ${WINDOW_MASK}, 0).r;
			return d != ${NO_OCCLUDER}.0 && d > vRoot.z;
		}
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
			canvas.addEventListener("webglcontextrestored", () => { G.tried = false; G.gen = (G.gen || 0) + 1; G.depthDirty = "all"; VERSION++; });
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
		for (const name of ["uWind", "uWind2", "uClip", "uOut", "uReach", "uDepth", "uWin", "uTone", "uShape"]) u[name] = gl.getUniformLocation(prog, name);
		const corners = gl.createBuffer();
		gl.bindBuffer(gl.ARRAY_BUFFER, corners);
		gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);
		const depthTex = gl.createTexture();
		gl.bindTexture(gl.TEXTURE_2D, depthTex);
		gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
		gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
		gl.texStorage2D(gl.TEXTURE_2D, 1, gl.R32F, WINDOW_PX, WINDOW_PX);
		Object.assign(G, { gl, canvas, prog, u, corners, depthTex, depthDirty: "all", gen: G.gen || 0 });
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
	// the window texture follows M.depth: the dirty chunk slots, or all of it after a new map or a lost context
	function glDepth(gl) {
		if (!G.depthDirty) return;
		gl.bindTexture(gl.TEXTURE_2D, G.depthTex);
		gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
		if (G.depthDirty === "all") {
			gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 0);
			gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, WINDOW_PX, WINDOW_PX, gl.RED, gl.FLOAT, M.depth);
		} else {
			gl.pixelStorei(gl.UNPACK_ROW_LENGTH, WINDOW_PX);
			for (const C of G.depthDirty) {
				const sx = (C.cx * CHUNK_PX) & WINDOW_MASK, sy = (C.cy * CHUNK_PX) & WINDOW_MASK;
				gl.texSubImage2D(gl.TEXTURE_2D, 0, sx, sy, CHUNK_PX, CHUNK_PX, gl.RED, gl.FLOAT, M.depth, sy * WINDOW_PX + sx);
			}
			gl.pixelStorei(gl.UNPACK_ROW_LENGTH, 0);
		}
		G.depthDirty = null;
	}
	// a cell's buffers: the baked attributes once, the look-dependent ones when the heights, colours or press change
	function glCell(R, T, tintOn, dark, light, key, list) {
		const gl = G.gl;
		cellCache(R, T, tintOn, dark, light, key, false);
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
		const press = list ? M.pressEpoch : -1, reach = list ? S.pressReach : -1;
		if (R.glLook !== key || R.glPress !== press || R.glReach !== reach) {
			const n = R.n, d = R.glData || (R.glData = new Float32Array(n * GL_DYNAMIC));
			for (let i = 0; i < n; i++) {
				const o = i * GL_DYNAMIC;
				d[o] = R.avg[i * 3]; d[o + 1] = R.avg[i * 3 + 1]; d[o + 2] = R.avg[i * 3 + 2]; d[o + 3] = R.h0[i];
				if (list && R.h0[i]) { pressForce(list, R.x[i], R.y[i], R.lean[i]); d[o + 4] = FORCE.strength; d[o + 5] = FORCE.push; } else { d[o + 4] = 0; d[o + 5] = 0; }
			}
			gl.bindBuffer(gl.ARRAY_BUFFER, R.glDynamic); gl.bufferSubData(gl.ARRAY_BUFFER, 0, d);
			R.glLook = key; R.glPress = press; R.glReach = reach;
		}
		return R.glVao;
	}
	// draws the blades of the clip on the GPU canvas (out = output rectangle: w, h at vis x, y); null = no WebGL2
	function drawBladesGL(t, look, clip, sc, shape, tintOn, displace, out) {
		const gl = glReady();
		if (!gl) return null;
		const t0 = performance.now(), high = !!shape;
		const T = passTable(look);
		const dark = 1 - look.base_dark * 0.45, light = 1 + look.tip_light * 0.45, key = frameKey(T, tintOn, dark, light);
		if (G.canvas.width !== out.w || G.canvas.height !== out.h) { G.canvas.width = out.w; G.canvas.height = out.h; }
		gl.viewport(0, 0, out.w, out.h);
		gl.clearColor(0, 0, 0, 0); gl.clear(gl.COLOR_BUFFER_BIT);
		gl.useProgram(G.prog);
		gl.activeTexture(gl.TEXTURE0);
		glDepth(gl);
		gl.bindTexture(gl.TEXTURE_2D, G.depthTex); gl.uniform1i(G.u.uDepth, 0);
		windFrame(t, look);
		gl.uniform4f(G.u.uWind, WIND.wave % TAU, WIND.gust % TAU, WIND.flutter % TAU, WIND.slow % TAU);
		gl.uniform2f(G.u.uWind2, WIND.fast % TAU, WIND.gain);
		gl.uniform4f(G.u.uClip, clip.x, clip.y, out.x, out.y);
		gl.uniform4f(G.u.uOut, sc.sx, sc.sy, out.w, out.h);
		gl.uniform2f(G.u.uTone, dark, light);
		gl.uniform2i(G.u.uWin, M.win ? M.win.x0 : 0, M.win ? M.win.y0 : 0);
		const halfWidth = high ? shape.blade_width * 0.5 : 1;
		gl.uniform1f(G.u.uReach, halfWidth + 1);
		gl.uniform4f(G.u.uShape, high ? 1 : 0, halfWidth * sc.sx, high ? shape.taper : 1, high ? shape.midrib : 0);
		if (high) { gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); } else gl.disable(gl.BLEND);
		const sub = high ? { x: clip.x + Math.floor(out.x / sc.sx), y: clip.y + Math.floor(out.y / sc.sy), w: Math.ceil(out.w / sc.sx) + 2, h: Math.ceil(out.h / sc.sy) + 2 } : clip;
		const [tx0, tx1, ty0, ty1] = cellRange(sub);
		let blades = 0;
		for (let ty = ty0; ty <= ty1; ty++) for (let tx = tx0; tx <= tx1; tx++) {
			const R = cellAt(tx, ty);
			if (!R) continue;
			gl.bindVertexArray(glCell(R, T, tintOn, dark, light, key, displace ? pressOf(tx, ty) : null));
			gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, R.n);
			blades += R.n;
		}
		gl.bindVertexArray(null);
		return { ms: performance.now() - t0, written: null, hidden: null, blades, w: out.w, h: out.h, gpu: true };
	}

	// the debug overlays over the window (window px), rebuilt when a chunk lands or the window moves
	function overlay(o) {
		const key = [o.mask, o.roots, o.depth, o.footprint, VERSION].join("");
		if (M.overlay && M.overlayKey === key) return M.overlay;
		const { x0, y0 } = M.win, W = WINDOW_PX;
		const c = M.overlay && M.overlay.width === W ? M.overlay : document.createElement("canvas");
		c.width = W; c.height = W;
		const g = c.getContext("2d"), im = g.createImageData(W, W), d = im.data;
		const put = (p, r, gg, b, a) => { const q = p * 4; d[q] = r; d[q + 1] = gg; d[q + 2] = b; d[q + 3] = a; };
		const HUES = [[255, 80, 80], [255, 170, 60], [240, 240, 70], [90, 230, 90], [70, 200, 255], [110, 120, 255], [200, 90, 255], [255, 90, 200]];
		for (const C of chunks.values()) {
			if (!C.colour) continue;
			const col = C.colour, ox = C.cx * CHUNK_PX, oy = C.cy * CHUNK_PX;
			for (let y = oy; y < Math.min(M.H, oy + CHUNK_PX); y++) for (let x = ox; x < Math.min(M.W, ox + CHUNK_PX); x++) {
				const p = (y - y0) * W + x - x0, dv = depthAt(x, y), m = col.mask[(y - col.y0) * col.w + x - col.x0];
				if (o.depth && dv !== NO_OCCLUDER) {
					const hue = HUES[Math.floor(dv) & 7];   // 8 alternating hues: each depth row reads as its own stripe
					put(p, hue[0], hue[1], hue[2], 110);
				} else if (o.mask && (m & 3)) {
					if (m & DENSE_BIT) put(p, 40, 170, 255, 110);   // Dense: its own colour
					else if ((m & 3) === 1) put(p, 40, 230, 120, 90); else put(p, 255, 230, 40, 70);
				}
			}
			// a root sits up to a tuft's radius outside its chunk: one past the window's edge is left out, never wrapped a row
			if (o.roots && C.cells) for (const R of C.cells) if (R) for (let i = 0; i < R.n; i++) {
				const lx = R.x[i] - x0, ly = R.y[i] - y0;
				if (lx >= 0 && ly >= 0 && lx < W && ly < W) put(ly * W + lx, 255, 30, 30, 255);
			}
		}
		if (o.footprint) {
			for (let ty = y0 / TILE; ty < M.win.y1 / TILE; ty++) for (let tx = x0 / TILE; tx < M.win.x1 / TILE; tx++) {
				if (!M.blocked[ty * M.w + tx]) continue;
				for (let y = 0; y < TILE; y++) for (let x = 0; x < TILE; x++) {
					if (((x + y) & 7) === 0) put((ty * TILE + y - y0) * W + tx * TILE + x - x0, 255, 0, 255, 200);
				}
			}
		}
		g.putImageData(im, 0, 0);
		if (o.depth) {
			// label each object's column rows at its front tiles: the client's numbers
			g.font = "10px monospace"; g.textBaseline = "top";
			for (const obj of objectsIn(M.win)) {
				const cols = obj.cols;
				const rows = cols.large ? cols.frontDy.map((dy, k) => [obj.x + cols.firstDx + k, obj.y + dy]) : [[obj.x, obj.y]];
				for (const [tx, ty] of rows) {
					const sx = tx * TILE - x0, sy = ty * TILE - y0;
					if (sx < 0 || sy < 0 || sx >= W || sy >= W) continue;
					g.fillStyle = "rgba(0,0,0,0.65)"; g.fillRect(sx + 1, sy + 11, 30, 11);
					g.fillStyle = "#fff"; g.fillText((ty + DEPTH_TILE_CENTER_ROW).toFixed(1), sx + 3, sy + 12);
				}
			}
		}
		M.overlay = c; M.overlayKey = key;
		return c;
	}

	// map px (px, py): its tile, its row, the occluder row there (inside the window), the object covering it, its footprint
	function info(px, py) {
		if (!M.ready || px < 0 || py < 0 || px >= M.W || py >= M.H) return null;
		const tx = (px / TILE) | 0, ty = (py / TILE) | 0, w = M.win;
		const held = w && px >= w.x0 && py >= w.y0 && px < w.x1 && py < w.y1 && chunks.has(keyOf((px / CHUNK_PX) | 0, (py / CHUNK_PX) | 0));
		const d = held ? depthAt(px, py) : NO_OCCLUDER;
		return { tileX: tx, tileY: ty, tileId: M.cells[ty * M.w + tx], row: (py + 0.5) / TILE, occluderRow: d === NO_OCCLUDER ? null : d,
			object: coverAt(px, py), blocked: !!M.blocked[ty * M.w + tx] };
	}
	function ready() { return M.ready; }
	function size() { return M.ready ? { W: M.W, H: M.H } : null; }
	function windowRect() { return M.ready && M.win ? M.win : null; }
	// measurement: chunks held and baking, blades held, the last fill of the window, the mean chunk bake
	function stats() {
		let held = 0, baking = 0, blades = 0, bytes = 0;
		for (const C of chunks.values()) {
			held++;
			if (isPending(C)) baking++;
			blades += C.blades || 0;
			if (C.colour) bytes += C.colour.mask.byteLength + C.colour.ground.byteLength + (C.colour.tintIn ? 2 * C.colour.tintIn.grow.byteLength : 0) + (C.tintPx ? C.tintPx.byteLength : 0);
		}
		return { held, baking, blades, bytes: bytes + blades * Object.keys(BLADE_BYTES).reduce((a, k) => a + BLADE_BYTES[k], 0) + M.depth.byteLength,
			workers: B.fallback ? 0 : B.workers.length, margin: B.margin, lastFill: B.lastFill, fill: B.fill, meanBake: B.bakes ? B.bakeMs / B.bakes : 0,
			canvases: M.canvases ? M.canvases.size : 0 };
	}
	// the chunks still baking (every frame: no allocation)
	function baking() { let n = 0; for (const C of chunks.values()) if (isPending(C)) n++; return n; }
	// the chunks whose bake failed CHUNK_TRIES times for their current request (every frame: no allocation)
	function failed() { let n = 0; for (const C of chunks.values()) if (isFailed(C)) n++; return n; }
	const BLADE_BYTES ={ x: 2, y: 2, pid: 1, vmin: 4, vmax: 4, ha: 4, hb: 4, hc: 4, lean: 4, ph: 4, sw: 4, gm: 4, fk: 4, row: 4, shade: 4, wave: 4, gust: 4, base: 4 };
	// measurement only (the HB-0826 bit-exact check): a held chunk's bake - its cells, colour rect and occluder rows
	function chunk(cx, cy) {
		const C = chunks.get(keyOf(cx, cy));
		if (!C || !C.cells) return null;
		const sx = (cx * CHUNK_PX) & WINDOW_MASK, sy = (cy * CHUNK_PX) & WINDOW_MASK, depth = new Float32Array(CHUNK_PX * CHUNK_PX);
		for (let y = 0; y < CHUNK_PX; y++) depth.set(M.depth.subarray((sy + y) * WINDOW_PX + sx, (sy + y) * WINDOW_PX + sx + CHUNK_PX), y * CHUNK_PX);
		return { cells: C.cells, colour: C.colour, depth, have: C.have, want: C.want };
	}
	function version() { return VERSION; }
	return { chunk, version, setMap, setBake, masksChanged, setView, frame, outputSize, HIGH_DEFAULTS, setPush, info, ready, size,
		windowRect, stats, baking, failed, chunkCanvas, groundIndex, objectsIn, coverAt, atlasPx: () => M.atlasPx, CHUNK_PX, CHUNK_TILES };
})();
