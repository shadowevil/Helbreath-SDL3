"use strict";
// Grass painter (HB-0741): paint grass masks one tile id at a time or across a whole map area at once, walk every tile
// by map (the classifier's confidence on each) and the review queue, and watch the blade simulation follow every stroke.
// The editor is a port of the water painter's (src/tools/water_painter/app.js): the same modes, tools, keys, mouse
// buttons, strokes, undo and free panning, with two classes (grass, bare) instead of four. Masks are stored per TILE
// ID, so a stroke on one placement changes every placement of that tile, live.
// HB-0826: a map opens WHOLE (its tiles, objects and masks; the editor pans anywhere) and the blades are baked only for a
// window round the view, streamed in chunks as it moves (sim.js). There is no area to pick: the view is the selection.

const TILE = 32, TILE_PX = TILE * TILE;
const MIN_SCALE = 0.25, MAX_SCALE = 64, WHEEL_STEP = 1.2, PIXEL_GRID_SCALE = 10, TILE_GRID_SCALE = 3, MAX_BRUSH = 32;
const CIRCLE_TIGHTEN = 0.9;          // trims the corner pixels so a 3 px circle is a plus, not the 3 px square
const MAX_UNDO = 200;
const DIM_ALPHA = 150;               // tiles that cannot be painted right now are darkened by this much
const EDGE_ALPHA = 230;
const PAINTED_RGB = [60, 230, 110], SUGGESTED_RGB = [255, 215, 60], DENSE_RGB = [40, 170, 255];
// a mask pixel: 0 bare, 1 grass, 2 grass + Dense (Dense only exists on grass)
const CLASSES = ["grass", "bare", "dense"];
const RIGHT_CLASS = { grass: "bare", bare: "grass", dense: "undense", undense: "dense" };   // right-click paints the partner class
const CURSOR_COLOUR = { grass: "#3ce66e", bare: "#e0607a", dense: "#2aa8ff", undense: "#b48cff" };
const CLASS_NAME = { grass: "Grass", bare: "Bare", dense: "Dense", undense: "Erase dense" };
const WRITE_HEADERS = { "Content-Type": "application/json", "X-Grass-Painter": "1" };
const POLL_MS = 2000, PERF_WINDOW = 60, SIM_UPDATE_MS = 90, SIM_FOLLOW_MAX = 640;
const PERF_SHOW_MS = 500;   // the perf panel refreshes at most this often while frames are drawn
const CPU_BLADES =new URLSearchParams(location.search).has("cpu");   // ?cpu: draw the blades on the CPU (the reference), not WebGL2
// the look: global keys, then one parameter block per grass pass. key, label, min, max, step
const GLOBAL_LOOK = [
	["speed", "Wind speed", 0, 4, 0.05],
	["gust", "Gusts", 0, 1, 0.01],
	["variance", "Colour variance", 0, 1, 0.01],
	["base_dark", "Base darken", 0, 1, 0.01],
	["tip_light", "Tip lighten", 0, 1, 0.01],
	["edge_fade", "Edge fade", 0, 1, 0.01],
	["bald_tint", "Bald ground tint", 0, 1, 0.01],
	["mound_shade", "Mound shade", 0, 1, 0.01],
	["object_reach", "Object press reach", 0, 0.1, 0.005],
	["feet_cover", "Feet cover (px)", 0, 16, 0.5],   // HB-0827: the client draws grass in front of a body over its feet up to this far; this page draws no bodies, so it only round-trips
];
const PASS_LOOK = [
	["density", "Grass density (%)", 0, 100, 1],
	["tuft_size", "Tuft size (blades)", 1, 12, 1],
	["spacing", "Tuft spacing (px)", 2, 16, 1],
	["fan", "Tuft fan-out", 0, 1, 0.01],
	["height_min", "Height min (px)", 1, 32, 1],
	["height_max", "Height max (px)", 1, 32, 1],
	["sway", "Sway (px)", 0, 6, 0.1],
	["flicker", "Blade flicker", 0, 1, 0.01],
	["patchiness", "Patchiness", 0, 1, 0.01],
	["patch_size", "Patch size (px)", 8, 512, 4],
	["seed", "Patch seed offset", 0, 999, 1],
	["clump_radius", "Clump radius (px)", 2, 48, 1],
	["clump_variance", "Clump size variance", 0, 1, 0.01],
	["clump_merge", "Clump merge", 0, 1, 0.01],
	["dome_shape", "Dome (flat / round / cone)", 0, 1, 0.01],
	["dome_lean", "Dome lean", 0, 1, 0.01],
	["bald_coverage", "Bald coverage", 0, 1, 0.01],
	["bald_size", "Bald size (px)", 8, 512, 4],
	["bald_edge_softness", "Bald edge softness", 0, 1, 0.01],
	["stray_blades", "Stray blades", 0, 1, 0.01],
];
// the clump and bald defaults every pass starts from: no mounds, no bald ground (the look before 2026-10-23)
const MOUND_DEFAULTS = { clumps: false, clump_radius: 10, clump_variance: 0.4, clump_merge: 0.3, dome_shape: 0.5, dome_lean: 0.4,
	bald_coverage: 0, bald_size: 96, bald_edge_softness: 0.5, stray_blades: 0.3, dense_overrides_bald: true };
const DEFAULT_GLOBALS = { speed: 1, gust: 0.5, variance: 0.5, base_dark: 0.5, tip_light: 0.45, edge_fade: 0.7, bald_tint: 0.6, mound_shade: 0.5, object_reach: 0.05, feet_cover: 7 };   // feet_cover 7 = the client default
// look.high: the High-quality blade shape (HB-0745). key, label, min, max, step; defaults are GrassSim.HIGH_DEFAULTS
const HIGH_LOOK = [
	["blade_width", "Blade width (px)", 1, 6, 0.1],
	["taper", "Taper", 0.2, 2, 0.05],
	["midrib", "Midrib", 0, 0.5, 0.01],
];
// look.variation (HB-0812): sliders applied to every pass, saved with the look and exported to the client.
// Every swing defaults to 0, which reproduces the old look exactly. key, label, min, max, step
const VARIATION_LOOK = [
	["meadow_size", "Meadow size (px)", 64, 1024, 16],
	["meadow_height", "Meadow height swing", 0, 1, 0.01],
	["meadow_fullness", "Meadow fullness swing", 0, 1, 0.01],
	["height_skew", "Height skew (many short, few tall)", 0, 1, 0.01],
	["tuft_variance", "Tuft variance (lone blades / big clumps)", 0, 1, 0.01],
	["blade_spread", "Blade height spread in a tuft", 0, 1, 0.01],
];
const VARIATION_DEFAULTS = { meadow_size: 256, meadow_height: 0, meadow_fullness: 0, height_skew: 0, tuft_variance: 0, blade_spread: 0 };
const PASS_LABEL = { normal: "Normal", dense: "High density" };
const DEFAULT_PASSES = [
	// a sparse, even base cover over all grass
	{ name: "normal", on: true, mask: "grass", noise: true, density: 55, tuft_size: 4, spacing: 7, fan: 0.4, height_min: 2,
		height_max: 5, sway: 1.6, flicker: 0.3, patchiness: 0.3, patch_size: 128, seed: 0 },
	// dense lush clumps, only where Dense is painted, varied by its own patchiness field
	{ name: "dense", on: true, mask: "dense", noise: true, density: 95, tuft_size: 9, spacing: 4, fan: 0.6, height_min: 4,
		height_max: 8, sway: 2, flicker: 0.2, patchiness: 1, patch_size: 96, seed: 1 },   // 1 = a true gate: no clumps where the noise is low
];
function defaultLook() { return Object.assign({}, DEFAULT_GLOBALS, { passes: DEFAULT_PASSES.map(p => Object.assign({}, MOUND_DEFAULTS, p)), high: Object.assign({}, GrassSim.HIGH_DEFAULTS) }); }
// mound presets (the user's patchy-lawn photo, 2026-10-23)
const PHOTO_LAWN = { clumps: true, clump_radius: 9, clump_variance: 0.5, clump_merge: 0.35, dome_shape: 0.5, dome_lean: 0.5,
	bald_coverage: 0.35, bald_size: 72, bald_edge_softness: 0.5, stray_blades: 0.4, density: 95, tuft_size: 5, spacing: 3,
	height_min: 1, height_max: 9, patchiness: 0, fan: 0.3 };
const HEALTHY_LAWN = { clumps: true, clump_radius: 12, clump_variance: 0.3, clump_merge: 0.85, dome_shape: 0.4, dome_lean: 0.4,
	bald_coverage: 0.05, bald_size: 40, bald_edge_softness: 0.7, stray_blades: 0.2, density: 95, tuft_size: 5, spacing: 3,
	height_min: 2, height_max: 8, patchiness: 0, fan: 0.3 };
const WORN_PATH = { clumps: true, clump_radius: 7, clump_variance: 0.6, clump_merge: 0.15, dome_shape: 0.6, dome_lean: 0.5,
	bald_coverage: 0.65, bald_size: 56, bald_edge_softness: 0.35, stray_blades: 0.7, density: 85, tuft_size: 4, spacing: 3,
	height_min: 1, height_max: 6, patchiness: 0, fan: 0.4 };
// presets set both passes: [key, label, globals, normal overrides, dense overrides, night]
const PRESETS = [
	["default", "Current default (both passes)", {}, {}, {}],
	["normal_only", "Normal pass only", {}, {}, { on: false }],
	["dense_only", "High density pass only", {}, { on: false }, {}],
	["sparse", "Sparse tufts", {}, { density: 30, spacing: 10, tuft_size: 3 }, { density: 60, tuft_size: 6, spacing: 6 }],
	["lush", "Lush meadow", {}, { density: 90, tuft_size: 6, spacing: 5, height_max: 6 }, { density: 100, tuft_size: 12, spacing: 3, height_max: 10, patchiness: 0.3 }],
	["patchy", "Strong patchiness", {}, { density: 80, patchiness: 1, patch_size: 160 }, { patchiness: 1, patch_size: 64 }],
	["short", "Short and fine", {}, { height_min: 1, height_max: 3, tuft_size: 3, spacing: 4 }, { height_min: 2, height_max: 4, tuft_size: 5 }],
	["tall", "Tall and wild", {}, { height_min: 4, height_max: 9, tuft_size: 6, fan: 1, sway: 2.5 }, { height_min: 6, height_max: 12, fan: 1, sway: 3 }],
	["contrast", "High-contrast tips", { base_dark: 1, tip_light: 1, variance: 0.9 }, {}, {}],
	["photo_lawn", "Patchy lawn (photo)", {}, PHOTO_LAWN, { clumps: true, clump_radius: 12, clump_merge: 0.6, patchiness: 0.3 }],
	["healthy_lawn", "Healthy lawn", {}, HEALTHY_LAWN, { clumps: true, clump_radius: 14, clump_merge: 0.8, patchiness: 0.3 }],
	["worn_path", "Worn path", {}, WORN_PATH, { clumps: true, clump_radius: 10, clump_merge: 0.5, patchiness: 0.3 }],
	["night", "Night (default look)", {}, {}, {}, true],
];
function presetLook(key) {
	const p = PRESETS.find(x => x[0] === key) || PRESETS[0];
	const look = defaultLook();
	Object.assign(look, p[2]); Object.assign(look.passes[0], p[3]); Object.assign(look.passes[1], p[4]);
	return look;
}
const FRAME_ONLY_KEYS = new Set(["speed", "gust", "base_dark", "tip_light", "bald_tint", "mound_shade", "blade_width", "taper", "midrib", "density", "height_min", "height_max", "object_reach", "feet_cover"]);   // every other key rebakes the roots
const GRASS = 1, BARE = 0, DENSE = 2;

const $ = id => document.getElementById(id);
const state = {
	mode: "area", tool: "brush", shape: "square", size: 3, tolerance: 18, overlay: 0.45, hideOverlay: false,
	queuedOnly: false, cls: "grass",
	list: { maps: [], review: { count: 0, counts: {} }, qualify: 0.75 }, open: new Set(), rows: new Map(), shown: new Map(),
	listed: [], listedSet: new Set(), selected: null, detail: null,
	region: null, cellsById: new Map(),   // region: the open map ({ map, x0: 0, y0: 0, w, h, cells, objects, map_size })
	masks: new Map(), saved: new Map(), info: new Map(), dirty: new Set(),
	store: { tiles: {}, dense: {}, review: {}, queue: [], look: {}, revision: null }, reviewed: new Set(), pass: 0, solo: false, liveIds: new Set(), liveTimer: 0,
	undo: [], redo: [], stroke: null, strokeIds: new Set(), painting: null, last: null, lastPaint: null, pan: null,
	spaceDown: false, cursor: null, saving: false, writing: false, drawQueued: false, mapSeq: 0,
	selectSeq: 0, strokeStart: null, strokeAxis: null, snapRef: null,
	look: {}, lookBase: "", frames: {}, simIds: new Set(), simAll: false, simTimer: 0, perf: [], frozenT: 0,
	scripts: null, style: null, selObject: null, hoverObj: null, preview: null,
	variation: Object.assign({}, VARIATION_DEFAULTS),
	// the shared look presets file (HB-0823): present = it holds presets; stamp = what the server last reported of its write time
	shared: { present: false, error: null, revision: 0, active: 0, presets: [], stamp: null, drift: false }, sharedBusy: false,
};

// ---- helpers ---------------------------------------------------------------------------------------------
function setStatus(text, cls) { const s = $("status"); s.textContent = text; s.className = "status " + (cls || ""); }
function rowsToMask(rows) {
	const m = new Uint8Array(TILE_PX);
	if (!rows) return m;
	rows.forEach((r, y) => { const v = parseInt(r, 16) >>> 0; for (let x = 0; x < TILE; x++) m[y * TILE + x] = (v >>> (31 - x)) & 1; });
	return m;
}
function maskToRows(m, min) {
	// the pixels at or above min (1 = grass, the grass rows; 2 = the Dense layer's rows)
	const rows = [], at = min || GRASS;
	for (let y = 0; y < TILE; y++) {
		let v = 0;
		for (let x = 0; x < TILE; x++) if (m[y * TILE + x] >= at) v |= (1 << (31 - x));
		rows.push((v >>> 0).toString(16).padStart(8, "0"));
	}
	return rows;
}
// the Dense layer's rows, or null when the tile has none (the layer is optional in painted_grass.json)
function denseRows(m) { return m.some(v => v === DENSE) ? maskToRows(m, DENSE) : null; }
// a painted tile: its grass rows plus its optional Dense rows, as one 0 / 1 / 2 mask
function layeredMask(rows, dense) {
	const m = rowsToMask(rows);
	if (dense) { const d = rowsToMask(dense); for (let i = 0; i < TILE_PX; i++) if (m[i] && d[i]) m[i] = DENSE; }
	return m;
}
const same = (a, b) => { for (let i = 0; i < TILE_PX; i++) if (a[i] !== b[i]) return false; return true; };
function loadImage(src) { return new Promise((ok) => { const i = new Image(); i.onload = () => ok(i); i.onerror = () => ok(null); i.src = src; }); }
async function api(path, body) {
	const res = await fetch(path, body === undefined ? {} : { method: "POST", headers: WRITE_HEADERS, body: JSON.stringify(body) });
	const json = await res.json();
	if (!res.ok) throw new Error(json.error || res.status);
	return json;
}
function el(tag, props, ...kids) {
	const e = document.createElement(tag);
	for (const [k, v] of Object.entries(props || {})) {
		if (k === "text") e.textContent = v; else if (k.startsWith("on")) e.addEventListener(k.slice(2), v); else e.setAttribute(k, v);
	}
	for (const kid of kids) if (kid != null) e.append(kid);
	return e;
}
function segmented(id, onPick) {
	const seg = $(id);
	seg.addEventListener("click", e => {
		const b = e.target.closest("button"); if (!b) return;
		seg.querySelectorAll("button").forEach(x => x.setAttribute("aria-pressed", String(x === b)));
		onPick(b.dataset.v);
	});
}
function pressSeg(id, value) { $(id).querySelectorAll("button").forEach(b => b.setAttribute("aria-pressed", String(b.dataset.v === value))); }

// ---- what an unpainted tile grows: the classifier's auto-mask, only for a tile at or past the bar (75%) ---------
function grows(id) { const t = state.info.get(id); return !!(t && t.auto); }
const pct = (m) => Math.round(m * 100) + "%";
function painted(id) { return !!state.store.tiles[id]; }
function baseline(id) {
	// what is saved for the tile: its painting, else what it grows by default
	if (painted(id)) return layeredMask(state.store.tiles[id], (state.store.dense || {})[id]);
	const t = state.info.get(id);
	return grows(id) && t && t.auto ? rowsToMask(t.auto) : new Uint8Array(TILE_PX);
}
function resetTile(id) { const b = baseline(id); state.masks.set(id, b.slice()); state.saved.set(id, b); }
function resetClean() {
	// a store change re-derives every tile that has no unsaved paint
	const changed = [];
	for (const id of state.masks.keys()) if (!state.dirty.has(id)) { const before = state.masks.get(id); resetTile(id); if (!same(before, state.masks.get(id))) changed.push(id); }
	for (const id of changed) markId(id);
	requestSim(changed);
}
function updateDirty(id) {
	const m = state.masks.get(id), s = state.saved.get(id);
	if (m && s && !same(m, s)) state.dirty.add(id); else state.dirty.delete(id);
}
function refreshCounts() {
	const n = state.dirty.size;
	$("btn-save").textContent = n ? "Save all (" + n + ")" : "Save all";
	$("btn-save").disabled = !n; $("btn-discard").disabled = !n;
	renderQueue();
}

// ---- the list: the review queue, then every tile grouped by map (lazy), then the unplaced tiles -------------
const REVIEW = "review", UNPLACED = "(unplaced)", PAGE_ROWS = 200;
const REASON_LABEL = { borderline: "borderline", possibly_missing: "possibly missing", rare_or_unplaced: "rare or unplaced", disagreement: "disagreement" };
async function loadList() {
	state.list = await api("/api/list");
	for (const g of state.open) await loadGroup(g);
	renderQueue(); markAll();
}
async function loadGroup(group) {
	const c = await api(group === REVIEW ? "/api/review" : "/api/maplist?map=" + encodeURIComponent(group));
	state.rows.set(group, c.rows);
}
function badge(li, text, cls, title) { li.appendChild(el("span", { class: "badge " + (cls || ""), text, title: title || "" })); }
function qualifies(q) { return q.conf != null && q.conf >= state.list.qualify; }
function renderQueue() {
	const ul = $("queue"); ul.textContent = "";
	state.listed = []; state.listedSet = new Set();
	const filter = $("list-filter").value.trim();
	const rc = state.list.review.counts || {};
	const groups = [{ id: REVIEW, label: "Review queue", count: state.list.review.count,
		extra: Object.keys(REASON_LABEL).map(k => REASON_LABEL[k] + " " + (rc[k] || 0)).join(", ") }]
		.concat(state.list.maps.map(m => ({ id: m.id, label: m.id, count: m.tiles,
			extra: m.qualified + " grass" + (m.painted ? ", " + m.painted + " painted" : "") })));
	for (const g of groups) {
		const open = state.open.has(g.id);
		const head = el("li", { class: "group" + (g.id === REVIEW ? " review" : "") });
		const name = el("span", { class: "gname", text: (open ? "- " : "+ ") + g.label + "  " + g.count, title: g.extra });
		name.addEventListener("click", async () => {
			if (open) state.open.delete(g.id); else { state.open.add(g.id); await loadGroup(g.id); }
			renderQueue();
		});
		head.appendChild(name);
		head.appendChild(el("span", { class: "gextra", text: g.extra }));
		ul.appendChild(head);
		if (!open) continue;
		let rows = state.rows.get(g.id) || [];
		// the queue drops what was dealt with in this page too: painted or marked reviewed
		if (g.id === REVIEW) rows = rows.filter(q => !painted(q.id) && !(state.reviewed.has(q.id)));
		if (filter) rows = rows.filter(q => String(q.id).startsWith(filter));
		const limit = state.shown.get(g.id) || PAGE_ROWS;
		for (const q of rows.slice(0, limit)) {
			state.listed.push(q.id); state.listedSet.add(q.id);
			const li = el("li", { "data-id": q.id, title: "Tile " + q.id + ": " + q.note });
			if (!qualifies(q) && g.id !== REVIEW) li.classList.add("below");
			if (q.id === state.selected) li.classList.add("active");
			li.appendChild(el("img", { src: "/api/tilethumb/" + q.id + ".png", loading: "lazy", alt: "" }));
			li.appendChild(el("span", { text: String(q.id) }));
			if (g.id !== UNPLACED) badge(li, q.uses + " uses");
			badge(li, q.conf == null ? "-" : pct(q.conf), qualifies(q) ? "match" : "low", q.note);
			if (q.reasons) for (const r of q.reasons) badge(li, REASON_LABEL[r] || r, "reason", q.note);
			if (state.reviewed.has(q.id)) badge(li, "reviewed", "accepted");
			if (painted(q.id)) badge(li, "painted", "painted");
			if (state.dirty.has(q.id)) badge(li, "unsaved", "unsaved");
			li.addEventListener("click", () => selectTile(q.id, true));
			ul.appendChild(li);
		}
		if (rows.length > limit) {
			const more = el("li", { class: "more" });
			more.appendChild(el("button", { text: "Show " + Math.min(PAGE_ROWS, rows.length - limit) + " more (" + (rows.length - limit) + " left)",
				onclick: () => { state.shown.set(g.id, limit + PAGE_ROWS); renderQueue(); } }));
			ul.appendChild(more);
		}
	}
}
async function setReviewed(id, reviewed) {
	try {
		const res = await api("/api/reviewed", { id, reviewed });
		state.reviewed = new Set(res.reviewed);
	} catch (e) { setStatus("reviewed: " + e.message, "error"); return; }
	await loadList(); showTile();
	setStatus("tile " + id + (reviewed ? " marked reviewed" : " back in the review queue"));
}
async function writeStore(path, body) {
	state.writing = true;
	try {
		const res = await api(path, Object.assign({ revision: state.store.revision }, body));
		state.store.revision = res.revision;
		return true;
	} catch (e) { setStatus("write failed: " + e.message, "error"); await refreshStore(); return false; }
	finally { state.writing = false; }
}

// ---- selecting a tile and loading the area around it -----------------------------------------------------
async function selectTile(id, jump) {
	const seq = ++state.selectSeq;
	let detail;
	try { detail = await api("/api/tile/" + id); } catch (e) { setStatus("tile " + id + ": " + e.message, "error"); return; }
	if (seq !== state.selectSeq) return;
	state.selected = id; state.detail = detail;
	if (!state.info.has(id)) state.info.set(id, { auto: detail.auto, suggest: detail.suggest, conf: detail.conf, note: detail.note });
	if (detail.reviewed) state.reviewed.add(id);
	const sel = $("occurrence"); sel.textContent = "";
	detail.occurrences.forEach((o, i) => sel.appendChild(el("option", { value: i, text: o.map + " (" + o.x + ", " + o.y + ")" })));
	showTile();
	if (jump && !placedInView(id) && detail.occurrences.length) await goTo(detail.occurrences[0]);
	else { markAll(); if (state.mode === "tile") focusSelected(); }
	renderQueue();
}
// the editor's visible tiles, clamped to the map: [tx0, ty0, tx1, ty1] (exclusive)
function viewTiles() {
	const r = state.region, s = view.scale;
	return [Math.max(0, Math.floor(-view.ox / s / TILE)), Math.max(0, Math.floor(-view.oy / s / TILE)),
		Math.min(r.w, Math.ceil((editor.width - view.ox) / s / TILE)), Math.min(r.h, Math.ceil((editor.height - view.oy) / s / TILE))];
}
function placedInView(id) {
	if (!state.region) return false;
	const [x0, y0, x1, y1] = viewTiles();
	return (state.cellsById.get(id) || []).some(([tx, ty]) => tx >= x0 && ty >= y0 && tx < x1 && ty < y1);
}
// a map spot ({ map, x, y }; on the unplaced pseudo map x is the tile id): the open map pans there, another map opens
async function goTo(o) {
	const r = state.region;
	const same = r && r.map === o.map && (o.map !== UNPLACED_MAP || r.unplacedId === o.x);
	if (!same) { await loadMap(o); return; }
	if (state.mode === "tile") focusSelected(); else fitAround(o.x, o.y);
}
const UNPLACED_MAP = "(unplaced)";   // grass_data.UNPLACED: a tile no map places, shown alone
async function loadMap(place) {
	const seq = ++state.mapSeq, unplaced = place.map === UNPLACED_MAP;
	const query = "?map=" + encodeURIComponent(place.map) + (unplaced ? "&id=" + place.x : "");
	setStatus("loading " + place.map + "...");
	const t0 = performance.now();
	let r, atlas;
	try {
		[r, atlas] = await Promise.all([api("/api/map" + query), loadImage("/api/atlas" + query)]);
		if (seq !== state.mapSeq) return;
		if (!atlas) throw new Error("the tile atlas failed to load");
		const ids = [...new Set(r.objects.map(o => o.d))].filter(d => !(d in state.frames));
		const imgs = await Promise.all(ids.map(d => loadImage("/api/frame/" + d + ".png")));
		ids.forEach((d, i) => { state.frames[d] = imgs[i]; });
	} catch (e) {
		if (seq === state.mapSeq) setStatus("map: " + (e.message || "failed to load"), "error");
		return;
	}
	if (seq !== state.mapSeq) return;
	for (const [key, t] of Object.entries(r.tiles)) {
		const id = Number(key);
		state.info.set(id, t);
		if (!state.dirty.has(id)) resetTile(id);
	}
	if (state.painting) { endStroke(); state.painting = null; }
	state.lastPaint = null;
	state.region = { map: r.map, x0: 0, y0: 0, w: r.w, h: r.h, cells: r.cells, objects: r.objects, map_size: [r.w, r.h], unplacedId: unplaced ? place.x : null };
	state.cellsById = new Map();
	r.cells.forEach((id, i) => {
		if (!id) return;
		if (!state.cellsById.has(id)) state.cellsById.set(id, []);
		state.cellsById.get(id).push([i % r.w, (i / r.w) | 0]);
	});
	layers.clear();
	$("map").value = r.map;
	const t1 = performance.now();
	GrassSim.setMap(r, atlas, state.frames, simMaskOf);
	GrassSim.setBake(simLook(), simOpts(), bakeKey());
	state.mapLoad = { fetch: t1 - t0, setup: performance.now() - t1, tiles: r.w * r.h, objects: r.objects.length };
	state.perf = [];
	markAll();
	if (state.mode === "tile" && state.cellsById.has(state.selected)) focusSelected();
	else fitAround(unplaced ? 0 : place.x, unplaced ? 0 : place.y);
	refreshPush(); renderDisplace();
	setStatus(r.map + " (" + r.w + " x " + r.h + " tiles): " + r.objects.length + " objects" + (state.dirty.size ? "  |  " + state.dirty.size + " unsaved" : ""));
}
function showTile() {
	const id = state.selected, d = state.detail; if (!id || !d) return;
	const t = state.info.get(id) || d;
	$("tile-title").textContent = "Tile " + id + " (" + (t.conf != null ? pct(t.conf) : "not classified") + ")";
	$("tile-title").title = t.note || "";
	$("btn-reviewed").setAttribute("aria-pressed", String(state.reviewed.has(id)));
	$("tile-note").textContent = (painted(id) ? "painted" : grows(id) ? "grows its auto-mask" : "grows nothing") + ", " +
		(d.placements ? d.placements + " placements" : "unplaced") + " - " + (t.note || "");
}

// ---- the editor view: the ground, the mask layer and the hud, drawn on one 2D canvas ----------------------
// The ground (or ground + objects) and the mask layer are drawn per chunk (GrassSim.CHUNK_PX square), each made when it
// first shows and kept for a while, so a map of any size pans without one canvas the size of the map.
const editor = $("editor"), ectx = editor.getContext("2d");
const view = { scale: 2, ox: 0, oy: 0 };
const CHUNK_PX = GrassSim.CHUNK_PX, CHUNK_TILES = GrassSim.CHUNK_TILES;
const LAYER_CACHE_MAX = 192;           // mask layer chunks kept (256 KB each)
const LAYER_BUILD_MS = 8;              // a frame builds new chunk canvases for at most this long; the rest come next frame
const layers = new Map();              // chunk key -> { canvas, g, image, gen }
let layerGen = 0;                      // markAll: every kept layer repaints when next drawn
const chunkKey = (cx, cy) => cy * 65536 + cx;
function editable(id) {
	if (!id) return false;
	if (state.mode === "tile" && id !== state.selected) return false;
	return !state.queuedOnly || state.listedSet.has(id);
}
function cellOf(px, py) {
	const r = state.region; if (!r || px < 0 || py < 0) return null;
	const tx = (px / TILE) | 0, ty = (py / TILE) | 0;
	if (tx >= r.w || ty >= r.h) return null;
	const id = r.cells[ty * r.w + tx];
	return id ? { tx, ty, id } : null;
}
// a pixel's class: GRASS, BARE, DENSE, or -1 outside the map
function classAt(px, py) {
	const c = cellOf(px, py); if (!c) return -1;
	const m = state.masks.get(c.id); if (!m) return BARE;
	return m[(py - c.ty * TILE) * TILE + (px - c.tx * TILE)];
}
const pendingIds = new Set();
function markId(id) { pendingIds.add(id); requestDraw(); }
function markAll() { layerGen++; pendingIds.clear(); pendingRects.clear(); pendingColour.clear(); requestDraw(); }
// the kept layer of a chunk, or null when it is not kept or is due a whole repaint (it gets one when next drawn)
function freshLayer(cx, cy) { const L = layers.get(chunkKey(cx, cy)); return L && L.gen === layerGen ? L : null; }
function layerOf(cx, cy) {
	const k = chunkKey(cx, cy);
	let L = layers.get(k);
	if (!L || L.gen !== layerGen) {
		if (!L) {
			const canvas = document.createElement("canvas");
			canvas.width = canvas.height = CHUNK_PX;
			const g = canvas.getContext("2d");
			L = { canvas, g, image: g.createImageData(CHUNK_PX, CHUNK_PX), gen: -1, dirty: null };
		}
		const r = state.region;
		for (let ty = cy * CHUNK_TILES; ty < Math.min(r.h, (cy + 1) * CHUNK_TILES); ty++) {
			for (let tx = cx * CHUNK_TILES; tx < Math.min(r.w, (cx + 1) * CHUNK_TILES); tx++) paintCell(tx, ty, r.cells[ty * r.w + tx], L);
		}
		L.g.putImageData(L.image, 0, 0); L.gen = layerGen; L.dirty = null;
	}
	layers.delete(k); layers.set(k, L);   // most recently used last
	while (layers.size > LAYER_CACHE_MAX) layers.delete(layers.keys().next().value);
	return L;
}
// a kept layer's pixels changed in this chunk-local rect: uploaded once at the end of the flush
function touch(L, x0, y0, x1, y1) {
	const d = L.dirty;
	if (d) { d[0] = Math.min(d[0], x0); d[1] = Math.min(d[1], y0); d[2] = Math.max(d[2], x1); d[3] = Math.max(d[3], y1); }
	else L.dirty = [x0, y0, x1, y1];
}
function paintCell(tx, ty, id, L) {
	const d = L.image.data, m = state.masks.get(id);
	const ox = tx * TILE - ((tx / CHUNK_TILES) | 0) * CHUNK_PX, oy = ty * TILE - ((ty / CHUNK_TILES) | 0) * CHUNK_PX;
	const rgb = painted(id) || state.dirty.has(id) ? PAINTED_RGB : SUGGESTED_RGB;
	const dim = !editable(id), fillA = Math.round(255 * state.overlay);
	// a neighbour's class: read from this cell's own mask inside it, classAt only across the cell's border
	const nb = (x, y, px, py) => x >= 0 && y >= 0 && x < TILE && y < TILE ? (m ? m[y * TILE + x] : BARE) : classAt(px, py);
	for (let y = 0; y < TILE; y++) for (let x = 0; x < TILE; x++) {
		const px = tx * TILE + x, py = ty * TILE + y, q = ((oy + y) * CHUNK_PX + ox + x) * 4, on = m ? m[y * TILE + x] : 0;
		let a = 0;
		if (on && !state.hideOverlay) {
			// the edge line: a neighbour of a lower class (grass beside bare; Dense beside plain grass or bare).
			// Interior pixels read the mask directly; the cell's border pixels look across with classAt.
			let edge;
			if (x > 0 && y > 0 && x < TILE - 1 && y < TILE - 1) {
				const i = y * TILE + x;
				edge = m[i - 1] < on || m[i + 1] < on || m[i - TILE] < on || m[i + TILE] < on;
			} else {
				const lower = (n) => n >= 0 && n < on;
				edge = lower(nb(x - 1, y, px - 1, py)) || lower(nb(x + 1, y, px + 1, py)) || lower(nb(x, y - 1, px, py - 1)) || lower(nb(x, y + 1, px, py + 1));
			}
			const c = on === DENSE ? DENSE_RGB : rgb;
			a = edge ? EDGE_ALPHA : fillA;
			d[q] = c[0]; d[q + 1] = c[1]; d[q + 2] = c[2]; d[q + 3] = a;
		}
		if (dim) {
			// a darkened tile: black over the fill, so it reads as "not paintable now"
			const k = DIM_ALPHA / 255;
			d[q] = Math.round(d[q] * (1 - k) * (a / 255)); d[q + 1] = Math.round(d[q + 1] * (1 - k) * (a / 255)); d[q + 2] = Math.round(d[q + 2] * (1 - k) * (a / 255));
			d[q + 3] = Math.max(a, DIM_ALPHA);
		} else if (!a) d[q + 3] = 0;
	}
	touch(L, ox, oy, ox + TILE, oy + TILE);
}
// one layer pixel, exactly as paintCell writes it (used for the small rectangles a stroke changes); kept layers only
function paintPixel(px, py) {
	const r = state.region, cx = (px / CHUNK_PX) | 0, cy = (py / CHUNK_PX) | 0, L = freshLayer(cx, cy);
	if (!L) return;
	const d = L.image.data, lx = px - cx * CHUNK_PX, ly = py - cy * CHUNK_PX;
	const tx = (px / TILE) | 0, ty = (py / TILE) | 0, id = r.cells[ty * r.w + tx], m = id ? state.masks.get(id) : null;
	const q = (ly * CHUNK_PX + lx) * 4, on = m ? m[(py - ty * TILE) * TILE + (px - tx * TILE)] : 0;
	const dim = !editable(id);
	let a = 0;
	if (on && !state.hideOverlay) {
		const lower = (n) => n >= 0 && n < on;
		const edge = lower(classAt(px - 1, py)) || lower(classAt(px + 1, py)) || lower(classAt(px, py - 1)) || lower(classAt(px, py + 1));
		const c = on === DENSE ? DENSE_RGB : (painted(id) || state.dirty.has(id) ? PAINTED_RGB : SUGGESTED_RGB);
		a = edge ? EDGE_ALPHA : Math.round(255 * state.overlay);
		d[q] = c[0]; d[q + 1] = c[1]; d[q + 2] = c[2]; d[q + 3] = a;
	}
	if (dim) {
		const k = DIM_ALPHA / 255;
		d[q] = Math.round(d[q] * (1 - k) * (a / 255)); d[q + 1] = Math.round(d[q + 1] * (1 - k) * (a / 255)); d[q + 2] = Math.round(d[q + 2] * (1 - k) * (a / 255));
		d[q + 3] = Math.max(a, DIM_ALPHA);
	} else if (!a) d[q + 3] = 0;
	touch(L, lx, ly, lx + 1, ly + 1);
}
// the placements of a tile id whose chunk layer is kept (the others are painted whole when they show)
function keptCells(id) { return (state.cellsById.get(id) || []).filter(([tx, ty]) => freshLayer((tx / CHUNK_TILES) | 0, (ty / CHUNK_TILES) | 0)); }
// a stroke's changed rectangle inside a tile id (tile-local px), repainted in every kept placement of that id
const pendingRects = new Map();
const pendingColour = new Set();   // tile ids whose overlay colour flipped (suggested -> unsaved): their own cells only
function markRect(id, x0, y0, x1, y1) {
	const r = pendingRects.get(id);
	if (r) { r[0] = Math.min(r[0], x0); r[1] = Math.min(r[1], y0); r[2] = Math.max(r[2], x1); r[3] = Math.max(r[3], y1); }
	else pendingRects.set(id, [x0, y0, x1, y1]);
	requestDraw();
}
function flushLayer() {
	const r = state.region; if (!r) return;
	const W = r.w * TILE, H = r.h * TILE;
	for (const [id, [x0, y0, x1, y1]] of pendingRects) {
		if (pendingIds.has(id)) continue;   // repainted whole anyway
		for (const [tx, ty] of keptCells(id)) {
			// the rectangle grown by 1 px: a changed pixel can flip the edge line of its four neighbours
			const ax0 = Math.max(0, tx * TILE + x0 - 1), ay0 = Math.max(0, ty * TILE + y0 - 1);
			const ax1 = Math.min(W - 1, tx * TILE + x1 + 1), ay1 = Math.min(H - 1, ty * TILE + y1 + 1);
			for (let py = ay0; py <= ay1; py++) for (let px = ax0; px <= ax1; px++) paintPixel(px, py);
		}
	}
	pendingRects.clear();
	const cell = (tx, ty) => { const L = freshLayer((tx / CHUNK_TILES) | 0, (ty / CHUNK_TILES) | 0); if (L) paintCell(tx, ty, r.cells[ty * r.w + tx], L); };
	for (const id of pendingColour) if (!pendingIds.has(id)) for (const [tx, ty] of keptCells(id)) cell(tx, ty);
	pendingColour.clear();
	// the cells of each changed tile id, plus their neighbours (the edge line crosses into them)
	const done = new Set();
	for (const id of pendingIds) for (const [tx, ty] of keptCells(id)) {
		for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
			const nx = tx + dx, ny = ty + dy, k = ny * r.w + nx;
			if (nx < 0 || ny < 0 || nx >= r.w || ny >= r.h || done.has(k)) continue;
			done.add(k); cell(nx, ny);
		}
	}
	pendingIds.clear();
	for (const L of layers.values()) if (L.dirty) { const [x0, y0, x1, y1] = L.dirty; L.g.putImageData(L.image, 0, 0, x0, y0, x1 - x0, y1 - y0); L.dirty = null; }
}
function requestDraw() { if (!state.drawQueued) { state.drawQueued = true; requestAnimationFrame(drawEditor); } }
function resizeEditor() {
	const box = $("editor-box"), w = box.clientWidth, h = box.clientHeight;
	if (editor.width !== w || editor.height !== h) { editor.width = w; editor.height = h; clampView(); requestDraw(); }
}
new ResizeObserver(resizeEditor).observe($("editor-box"));
function clampView() {
	// the view stops at the map's edge (a map smaller than the view is centred), so no black shows
	const r = state.region; if (!r) return;
	const W = r.w * TILE * view.scale, H = r.h * TILE * view.scale;
	view.ox = W <= editor.width ? (editor.width - W) / 2 : Math.min(0, Math.max(editor.width - W, view.ox));
	view.oy = H <= editor.height ? (editor.height - H) / 2 : Math.min(0, Math.max(editor.height - H, view.oy));
}
function fitRect(x, y, w, h, margin) {
	resizeEditor();   // the first fit can run before the ResizeObserver has sized the canvas
	const room = Math.max(1, editor.height);
	view.scale = Math.max(MIN_SCALE, Math.min(MAX_SCALE, Math.min(editor.width / (w + margin * 2), room / (h + margin * 2))));
	view.ox = (editor.width - w * view.scale) / 2 - x * view.scale;
	view.oy = (room - h * view.scale) / 2 - y * view.scale;
	clampView(); requestDraw();
}
// Fit: the grass window's worth of tiles round a tile (the old area's view), or round the view's centre
const FIT_TILES = 32;
function fitAround(tx, ty) { fitRect((tx + 0.5 - FIT_TILES / 2) * TILE, (ty + 0.5 - FIT_TILES / 2) * TILE, FIT_TILES * TILE, FIT_TILES * TILE, 4); }
function viewCentre() { return [(editor.width / 2 - view.ox) / view.scale, (editor.height / 2 - view.oy) / view.scale]; }
function fit() { if (!state.region) return; const [x, y] = viewCentre(); fitAround(Math.floor(x / TILE), Math.floor(y / TILE)); }
function selectedCell() {
	const cells = state.cellsById.get(state.selected); if (!cells || !cells.length || !state.region) return null;
	const [x, y] = viewCentre(), cx = x / TILE, cy = y / TILE;
	return cells.reduce((best, c) => Math.hypot(c[0] - cx, c[1] - cy) < Math.hypot(best[0] - cx, best[1] - cy) ? c : best);
}
function focusSelected() { const c = selectedCell(); if (c) fitRect(c[0] * TILE, c[1] * TILE, TILE, TILE, 6); else fit(); }
function drawEditor() {
	state.drawQueued = false;
	const g = ectx;
	g.setTransform(1, 0, 0, 1, 0, 0);
	g.fillStyle = "#08090b"; g.fillRect(0, 0, editor.width, editor.height);
	const r = state.region;
	if (!r || !GrassSim.ready()) return;
	flushLayer();
	const s = view.scale;
	g.imageSmoothingEnabled = false;
	const objects = $("objects").checked, [tx0, ty0, tx1, ty1] = viewTiles(), t0 = performance.now();
	// each chunk's edges rounded to screen px, shared with its neighbour's: no hairline seam at a fractional zoom
	const at = (v, o) => Math.round(o + v * CHUNK_PX * s);
	let behind = false;
	for (let cy = Math.floor(ty0 / CHUNK_TILES); cy * CHUNK_TILES < ty1; cy++) for (let cx = Math.floor(tx0 / CHUNK_TILES); cx * CHUNK_TILES < tx1; cx++) {
		// a chunk not drawn before costs a canvas build: past the frame's budget it waits for the next frame
		const built = GrassSim.chunkCanvas(cx, cy, objects, true) && freshLayer(cx, cy);
		if (!built && performance.now() - t0 > LAYER_BUILD_MS) { behind = true; continue; }
		const x0 = at(cx, view.ox), y0 = at(cy, view.oy), w = at(cx + 1, view.ox) - x0, h = at(cy + 1, view.oy) - y0;
		g.drawImage(GrassSim.chunkCanvas(cx, cy, objects), x0, y0, w, h);
		g.drawImage(layerOf(cx, cy).canvas, x0, y0, w, h);
	}
	if (behind) requestDraw();
	// grids: tiles from a modest zoom, pixels from PIXEL_GRID_SCALE
	const vx0 = Math.max(0, Math.floor(-view.ox / s)), vy0 = Math.max(0, Math.floor(-view.oy / s));
	const vx1 = Math.min(r.w * TILE, Math.ceil((editor.width - view.ox) / s)), vy1 = Math.min(r.h * TILE, Math.ceil((editor.height - view.oy) / s));
	g.beginPath();
	if (s >= PIXEL_GRID_SCALE) {
		g.strokeStyle = "rgba(255,255,255,0.07)";
		for (let x = vx0; x <= vx1; x++) { g.moveTo(Math.round(view.ox + x * s) + 0.5, view.oy + vy0 * s); g.lineTo(Math.round(view.ox + x * s) + 0.5, view.oy + vy1 * s); }
		for (let y = vy0; y <= vy1; y++) { g.moveTo(view.ox + vx0 * s, Math.round(view.oy + y * s) + 0.5); g.lineTo(view.ox + vx1 * s, Math.round(view.oy + y * s) + 0.5); }
		g.stroke(); g.beginPath();
	}
	if (s >= TILE_GRID_SCALE) {
		g.strokeStyle = "rgba(255,255,255,0.16)";
		for (let x = Math.ceil(vx0 / TILE) * TILE; x <= vx1; x += TILE) { g.moveTo(Math.round(view.ox + x * s) + 0.5, view.oy + vy0 * s); g.lineTo(Math.round(view.ox + x * s) + 0.5, view.oy + vy1 * s); }
		for (let y = Math.ceil(vy0 / TILE) * TILE; y <= vy1; y += TILE) { g.moveTo(view.ox + vx0 * s, Math.round(view.oy + y * s) + 0.5); g.lineTo(view.ox + vx1 * s, Math.round(view.oy + y * s) + 0.5); }
		g.stroke();
	}
	// the hud: unsaved and selected tile boxes (those in view), and the brush
	const inView = ([tx, ty]) => tx >= tx0 && ty >= ty0 && tx < tx1 && ty < ty1;
	const box = (tx, ty, colour, width, dash) => {
		g.strokeStyle = colour; g.lineWidth = width; g.setLineDash(dash || []);
		g.strokeRect(Math.round(view.ox + tx * TILE * s) + 0.5, Math.round(view.oy + ty * TILE * s) + 0.5, TILE * s - 1, TILE * s - 1);
		g.setLineDash([]);
	};
	for (const id of state.dirty) for (const c of state.cellsById.get(id) || []) if (inView(c)) box(c[0], c[1], "#d7a94b", 1, [3, 3]);
	for (const c of state.cellsById.get(state.selected) || []) if (inView(c)) box(c[0], c[1], "#ffd36b", 2);
	if (state.mode === "objects") drawObjectHud(g, s);
	if (state.cursor && state.mode !== "objects") {
		const [x, y] = state.cursor;
		if (state.tool !== "wand") {
			g.fillStyle = CURSOR_COLOUR[state.cls]; g.globalAlpha = 0.35;
			for (const [px, py] of brushPixels(x, y, state.cls)) g.fillRect(view.ox + px * s, view.oy + py * s, Math.max(1, s), Math.max(1, s));
			g.globalAlpha = 1;
		}
		g.strokeStyle = CURSOR_COLOUR[state.cls]; g.lineWidth = 1;
		g.strokeRect(view.ox + x * s + 0.5, view.oy + y * s + 0.5, Math.max(1, s - 1), Math.max(1, s - 1));
	}
}

// ---- painting --------------------------------------------------------------------------------------------
function screenPoint(e) { const b = editor.getBoundingClientRect(); return [e.clientX - b.left, e.clientY - b.top]; }
function pixelAt(e) { const [sx, sy] = screenPoint(e); return [Math.floor((sx - view.ox) / view.scale), Math.floor((sy - view.oy) / view.scale)]; }
function footprint(x, y) {
	// square: size x size centred on (x, y), left/top-biased for even sizes; circle: pixel centres inside the disc
	const out = [], n = state.size, half = (n - 1) / 2;
	for (let dy = 0; dy < n; dy++) for (let dx = 0; dx < n; dx++) {
		const ox = dx - half, oy = dy - half;
		if (state.shape === "circle" && ox * ox + oy * oy > (n / 2) * (n / 2) * CIRCLE_TIGHTEN) continue;
		out.push([x + Math.floor(ox + 0.0001), y + Math.floor(oy + 0.0001)]);
	}
	return out;
}
function setPixel(px, py, cls) {
	const c = cellOf(px, py); if (!c || !editable(c.id) || !state.masks.has(c.id)) return;
	const i = (py - c.ty * TILE) * TILE + (px - c.tx * TILE), m = state.masks.get(c.id);
	// grass keeps a Dense pixel Dense; Dense lands only on grass (bare stays bare); erase-dense leaves plain grass grass
	const v = cls === "grass" ? Math.max(m[i], GRASS) : cls === "dense" ? (m[i] ? DENSE : BARE) : cls === "undense" ? Math.min(m[i], GRASS) : BARE;
	if (m[i] === v) return;
	if (!state.stroke.has(c.id)) state.stroke.set(c.id, m.slice());
	m[i] = v;
	state.strokeIds.add(c.id);
	const lx = px - c.tx * TILE, ly = py - c.ty * TILE, rect = state.strokeRects.get(c.id);   // what changed, tile-local
	if (rect) { rect[0] = Math.min(rect[0], lx); rect[1] = Math.min(rect[1], ly); rect[2] = Math.max(rect[2], lx); rect[3] = Math.max(rect[3], ly); }
	else state.strokeRects.set(c.id, [lx, ly, lx, ly]);
}
const AXIS_LOCK_PX = 2;              // map px a Shift-drag moves before its axis is chosen
function straighten(q, shift) {
	// Shift held while dragging: the stroke runs straight along the axis it moved along first
	if (!shift) { state.strokeAxis = null; state.strokeStart = q; return q; }
	const [sx, sy] = state.strokeStart, dx = Math.abs(q[0] - sx), dy = Math.abs(q[1] - sy);
	if (!state.strokeAxis) { if (Math.max(dx, dy) < AXIS_LOCK_PX) return state.last; state.strokeAxis = dx >= dy ? "x" : "y"; }
	return state.strokeAxis === "x" ? [q[0], sy] : [sx, q[1]];
}
// snap: the brush takes only the pixels on its side of the art's edge, judged against the grass around it
const SNAP_WINDOW_PX = 12, SNAP_MIN_SAMPLES = 8, RGB_CHANNELS = 3;
// the ground's colour comes from the map's tile atlas: GrassSim.groundIndex is a px's byte index in it (-1 = no art)
const mapW = () => state.region.w * TILE, mapH = () => state.region.h * TILE;
function grassColour(x, y) {
	const g = GrassSim.atlasPx(), W = mapW(), H = mapH(), ch = [[], [], []];
	for (let py = Math.max(0, y - SNAP_WINDOW_PX); py <= Math.min(H - 1, y + SNAP_WINDOW_PX); py++) {
		for (let px = Math.max(0, x - SNAP_WINDOW_PX); px <= Math.min(W - 1, x + SNAP_WINDOW_PX); px++) {
			if (classAt(px, py) < GRASS) continue;
			const j = GrassSim.groundIndex(px, py);
			if (j < 0) continue;
			ch[0].push(g[j]); ch[1].push(g[j + 1]); ch[2].push(g[j + 2]);
		}
	}
	if (ch[0].length < SNAP_MIN_SAMPLES) return null;
	return ch.map(c => { c.sort((a, b) => a - b); return c[c.length >> 1]; });
}
function snapTakes(px, py, ref, cls) {
	const j = ref ? GrassSim.groundIndex(px, py) : -1;
	if (j < 0) return true;
	const g = GrassSim.atlasPx();
	const looks = Math.abs(g[j] - ref[0]) + Math.abs(g[j + 1] - ref[1]) + Math.abs(g[j + 2] - ref[2]) <= state.tolerance * RGB_CHANNELS;
	return looks === (cls === "grass" || cls === "dense");
}
function snapRef(x, y) {
	const c = state.stroke && state.snapRef;
	if (c && Math.abs(c.x - x) <= SNAP_WINDOW_PX / 2 && Math.abs(c.y - y) <= SNAP_WINDOW_PX / 2) return c.ref;
	const ref = grassColour(x, y);
	if (state.stroke) state.snapRef = { x, y, ref };
	return ref;
}
function brushPixels(x, y, cls) {
	const all = footprint(x, y);
	if (state.tool !== "snap") return all;
	const ref = snapRef(x, y);
	return all.filter(([px, py]) => snapTakes(px, py, ref, cls));
}
function brush(x, y, value) { for (const [px, py] of brushPixels(x, y, value)) setPixel(px, py, value); }
function brushLine(from, to, value) {
	const steps = Math.max(Math.abs(to[0] - from[0]), Math.abs(to[1] - from[1]), 1);
	for (let i = 0; i <= steps; i++) brush(Math.round(from[0] + (to[0] - from[0]) * i / steps), Math.round(from[1] + (to[1] - from[1]) * i / steps), value);
}
// the wand's reach: the old area's 35 x 35 tiles round the click at most (a zoomed-out view is millions of pixels)
const WAND_MAX_TILES = 35;
function wand(x, y, cls, global) {
	// flood the contiguous pixels whose colour is within tolerance of the clicked one, over editable tiles;
	// global (Shift) takes every matching pixel in view instead. Both stay inside the view and WAND_MAX_TILES round the
	// click (HB-0826: the view is the selection; a whole map is far too many pixels for one click)
	const g = GrassSim.atlasPx(), vt = viewTiles(), half = (WAND_MAX_TILES - 1) / 2, ctx = Math.floor(x / TILE), cty = Math.floor(y / TILE);
	const tx0 = Math.max(vt[0], ctx - half), ty0 = Math.max(vt[1], cty - half), tx1 = Math.min(vt[2], ctx + half + 1), ty1 = Math.min(vt[3], cty + half + 1);
	if (tx0 > vt[0] || ty0 > vt[1] || tx1 < vt[2] || ty1 < vt[3]) setStatus("wand: limited to " + WAND_MAX_TILES + " x " + WAND_MAX_TILES + " tiles round the click");
	const X0 = tx0 * TILE, Y0 = ty0 * TILE, W = (tx1 - tx0) * TILE, H = (ty1 - ty0) * TILE;
	const s0 = GrassSim.groundIndex(x, y);
	if (s0 < 0 || x < X0 || y < Y0 || x >= X0 + W || y >= Y0 + H) return;
	const sr = g[s0], sg = g[s0 + 1], sb = g[s0 + 2], tol = state.tolerance * 3;
	const near = j => { const q = GrassSim.groundIndex(X0 + j % W, Y0 + ((j / W) | 0)); return q >= 0 && Math.abs(g[q] - sr) + Math.abs(g[q + 1] - sg) + Math.abs(g[q + 2] - sb) <= tol; };
	if (global) { for (let j = 0; j < W * H; j++) if (near(j)) setPixel(X0 + j % W, Y0 + ((j / W) | 0), cls); return; }
	const seed = (y - Y0) * W + x - X0, seen = new Uint8Array(W * H), stack = [seed];
	seen[seed] = 1;
	while (stack.length) {
		const i = stack.pop(), cx = i % W, cy = (i / W) | 0;
		setPixel(X0 + cx, Y0 + cy, cls);
		for (const [nx, ny] of [[cx + 1, cy], [cx - 1, cy], [cx, cy + 1], [cx, cy - 1]]) {
			if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
			const j = ny * W + nx;
			if (seen[j]) continue;
			seen[j] = 1;
			const c = cellOf(X0 + nx, Y0 + ny);
			if (c && editable(c.id) && near(j)) stack.push(j);
		}
	}
}
function beginStroke() { state.stroke = new Map(); state.strokeIds = new Set(); state.strokeRects = new Map(); state.snapRef = null; }
// While a stroke is down only the mask and the editor overlay update; the simulation catches up on pointerup
// (user, 2026-10-23: "it paints to the world sim real time instead of until I lift my mouse"). "Live while painting"
// opts into a low-rate preview instead.
const LIVE_PREVIEW_MS = 400;
function flushStrokeIds() {
	// the editor repaints only the changed rectangle in each placement, not every whole cell of the tile id
	for (const id of state.strokeIds) { const rc = state.strokeRects.get(id); if (rc) markRect(id, ...rc); else markId(id); }
	state.strokeRects.clear();
	if (state.painting && $("live-sim").checked) {
		for (const id of state.strokeIds) state.liveIds.add(id);
		if (!state.liveTimer) state.liveTimer = setTimeout(() => { state.liveTimer = 0; requestSim(state.liveIds); state.liveIds.clear(); }, LIVE_PREVIEW_MS);
	} else if (!state.painting) requestSim(state.strokeIds);
	state.strokeIds.clear();
}
function endStroke() {
	if (!state.stroke) return;
	flushStrokeIds();
	requestSim(state.stroke.keys(), true);   // the stroke is done: every tile id it touched, at once
	if (state.stroke.size) {
		state.undo.push(state.stroke); if (state.undo.length > MAX_UNDO) state.undo.shift();
		state.redo = [];
		for (const id of state.stroke.keys()) {
			// a tile that turns unsaved changes its overlay colour: repaint it whole, once
			const before = painted(id) || state.dirty.has(id);
			updateDirty(id);
			if (before !== (painted(id) || state.dirty.has(id))) { pendingColour.add(id); requestDraw(); }   // edges unchanged: no ring
		}
		refreshCounts();
	}
	state.stroke = null;
}
function applyHistory(from, to) {
	const entry = from.pop(); if (!entry) return;
	const back = new Map();
	for (const [id, prev] of entry) {
		if (!state.masks.has(id)) continue;
		back.set(id, state.masks.get(id).slice()); state.masks.set(id, prev.slice()); updateDirty(id); markId(id);
	}
	if (back.size) to.push(back);
	refreshCounts(); requestSim(back.keys());
}
function forgetHistory(id) {
	for (const list of [state.undo, state.redo]) {
		for (const entry of list) entry.delete(id);
		for (let k = list.length - 1; k >= 0; k--) if (!list[k].size) list.splice(k, 1);
	}
}
editor.addEventListener("contextmenu", e => e.preventDefault());
editor.addEventListener("auxclick", e => e.preventDefault());
editor.addEventListener("pointerdown", e => {
	if (!state.region || state.painting || state.pan) return;   // a second button or finger mid-stroke must not start another
	editor.setPointerCapture(e.pointerId);
	if (e.button === 1 || (e.button === 0 && state.spaceDown)) {
		e.preventDefault();
		state.pan = { sx: e.clientX, sy: e.clientY, ox: view.ox, oy: view.oy };
		if (e.button === 1) flashKey("mmb");
		editor.classList.add("panning"); return;
	}
	const [x, y] = pixelAt(e), c = cellOf(x, y);
	if (e.altKey) { flashKey("alt"); if (c && c.id) selectTile(c.id, false); return; }
	if (e.ctrlKey) {
		flashKey("ctrl", "Centre");
		if (state.mode !== "tile") centreOn(x, y);
		return;
	}
	if (state.mode === "objects") { if (e.button === 0) pickObject(x, y); else selectObject(null); return; }   // Objects mode never paints
	if (e.button !== 0 && e.button !== 2) return;
	const cls = e.button === 2 ? RIGHT_CLASS[state.cls] : state.cls;
	const line = e.shiftKey && state.tool !== "wand" && state.lastPaint;
	flashKey(state.tool === "wand" && e.shiftKey ? "shift" : line ? "shift-line" : e.button === 2 ? "rmb" : "lmb");
	beginStroke();
	if (state.tool === "wand") { if (c) wand(x, y, cls, e.shiftKey); endStroke(); return; }
	state.painting = cls;
	if (line) brushLine(state.lastPaint, [x, y], cls); else brush(x, y, cls);
	state.last = [x, y]; state.strokeStart = [x, y]; state.strokeAxis = null;
	flushStrokeIds();
});
editor.addEventListener("pointermove", e => {
	if (state.pan) {
		view.ox = state.pan.ox + (e.clientX - state.pan.sx); view.oy = state.pan.oy + (e.clientY - state.pan.sy);
		clampView();
		state.pan = { sx: e.clientX, sy: e.clientY, ox: view.ox, oy: view.oy };
		requestDraw(); return;
	}
	const p = pixelAt(e);
	state.cursor = cellOf(p[0], p[1]) ? p : null;
	if (state.mode === "objects") state.hoverObj = objectAt(p[0], p[1]);
	if (state.painting) {
		const events = e.getCoalescedEvents ? e.getCoalescedEvents() : [e];
		for (const ev of events.length ? events : [e]) { const q = straighten(pixelAt(ev), ev.shiftKey); brushLine(state.last, q, state.painting); state.last = q; }
		flushStrokeIds();
	}
	const c = state.cursor && cellOf(p[0], p[1]);
	const t = c && state.info.get(c.id);
	$("cursor-out").textContent = c ? "tile " + c.id + " (" + (t && t.conf != null ? pct(t.conf) : "?") + (painted(c.id) ? ", painted" : "") + ") px "
		+ (p[0] - c.tx * TILE) + ", " + (p[1] - c.ty * TILE) + "  map " + (state.region.x0 + c.tx) + ", " + (state.region.y0 + c.ty) : "";
	if (state.mode === "objects") $("cursor-out").textContent = state.hoverObj ? "object " + state.hoverObj.d + " (" + (OBJECT_CATEGORY_NAME[state.hoverObj.category] || "?") + ") at " + state.hoverObj.x + ", " + state.hoverObj.y + " - click to select" : "";
	requestDraw();
});
// Ctrl+click: the view centres on that map px, at the same zoom
function centreOn(px, py) {
	view.ox = editor.width / 2 - (px + 0.5) * view.scale; view.oy = editor.height / 2 - (py + 0.5) * view.scale;
	clampView(); requestDraw();
}
const stopPointer = () => {
	if (state.painting) { endStroke(); state.lastPaint = state.last; }
	state.painting = null; state.pan = null; editor.classList.remove("panning");
};
editor.addEventListener("pointerup", stopPointer);
editor.addEventListener("pointercancel", stopPointer);
editor.addEventListener("pointerleave", () => { state.cursor = null; state.hoverObj = null; requestDraw(); });
editor.addEventListener("wheel", e => {
	e.preventDefault();
	const sx = editor.width / 2, sy = editor.height / 2;   // zoom about the viewport centre: the centre tile stays put
	const next = Math.max(MIN_SCALE, Math.min(MAX_SCALE, view.scale * (e.deltaY < 0 ? WHEEL_STEP : 1 / WHEEL_STEP)));
	view.ox = sx - (sx - view.ox) * next / view.scale; view.oy = sy - (sy - view.oy) * next / view.scale;
	view.scale = next; clampView(); requestDraw(); flashKey("wheel");
}, { passive: false });

// ---- whole-tile actions on the selected tile -------------------------------------------------------------
function wholeTile(fn) {
	const id = state.selected; if (!state.masks.has(id) || !editable(id)) return;
	const before = state.masks.get(id).slice();
	fn(id, state.masks.get(id));
	if (same(before, state.masks.get(id))) return;
	state.undo.push(new Map([[id, before]])); if (state.undo.length > MAX_UNDO) state.undo.shift();
	state.redo = [];
	updateDirty(id); markId(id); refreshCounts(); requestSim([id]);
}
$("btn-suggest").addEventListener("click", () => wholeTile((id, m) => { const t = state.info.get(id); m.set(rowsToMask(t && t.suggest)); }));
$("btn-all").addEventListener("click", () => wholeTile((id, m) => m.fill(1)));
$("btn-clear").addEventListener("click", () => wholeTile((id, m) => m.fill(0)));
$("btn-invert").addEventListener("click", () => wholeTile((id, m) => { for (let i = 0; i < TILE_PX; i++) m[i] = m[i] ? BARE : GRASS; }));
$("btn-revert").addEventListener("click", () => wholeTile((id, m) => m.set(state.saved.get(id))));
$("btn-remove").addEventListener("click", async () => {
	const id = state.selected;
	if (!id || !painted(id) || !confirm("Delete the saved painting of tile " + id + "? It goes back to its auto-mask (or nothing below the bar).")) return;
	if (!await writeStore("/api/painted/clear", { id })) return;
	delete state.store.tiles[id]; delete state.store.dense[id];
	state.dirty.delete(id); forgetHistory(id); resetTile(id); markId(id); requestSim([id]);
	await loadList(); refreshCounts(); showTile();
});

// ---- saving ----------------------------------------------------------------------------------------------
// The server caps a request body at 256 KB. A tile with both layers is under 1 KB of JSON (32 rows of 8 hex digits, twice,
// plus the id), so 150 tiles is about 150 KB at the worst: a big batch goes up as several requests, in order.
const SAVE_CHUNK_TILES = 150;
function applySaved(chunk) {
	for (const [id, m] of chunk) {
		state.store.tiles[id] = maskToRows(m);
		const dense = denseRows(m);
		if (dense) state.store.dense[id] = dense; else delete state.store.dense[id];
		state.saved.set(id, m); updateDirty(id); markId(id);
	}
}
async function saveAll() {
	if (!state.dirty.size || state.saving) return;
	const sent = [...state.dirty].map(id => [id, state.masks.get(id).slice()]);
	state.saving = true;
	let done = 0;
	try {
		// each chunk carries the revision the previous one returned (writeStore keeps state.store.revision current)
		for (let i = 0; i < sent.length; i += SAVE_CHUNK_TILES) {
			const chunk = sent.slice(i, i + SAVE_CHUNK_TILES);
			if (!await writeStore("/api/painted/bulk", { tiles: chunk.map(([id, m]) => ({ id, rows: maskToRows(m), dense: denseRows(m) })) })) break;
			applySaved(chunk); done += chunk.length;
		}
	} finally { state.saving = false; }
	await loadList(); refreshCounts(); showTile();
	if (done === sent.length) setStatus("saved " + sent.length + " tile" + (sent.length === 1 ? "" : "s"));
	else setStatus("saved " + done + " of " + sent.length + " tiles; the rest are still unsaved", "error");
}
$("btn-save").addEventListener("click", saveAll);
$("btn-discard").addEventListener("click", () => {
	if (state.saving) { setStatus("a save is running; discard after it finishes", "error"); return; }
	if (!state.dirty.size || !confirm("Throw away unsaved changes to " + state.dirty.size + " tiles?")) return;
	const thrown = [...state.dirty];
	for (const id of thrown) { state.masks.set(id, state.saved.get(id).slice()); markId(id); }
	state.dirty.clear(); state.undo = []; state.redo = [];
	refreshCounts(); requestSim(thrown);
});
const QUEUE_FOLD_KEY = "grass-painter.queue-folded";
function foldQueue(folded) {
	document.querySelector("main").classList.toggle("queue-folded", folded);
	const b = $("btn-queue"); b.innerHTML = folded ? "&raquo;" : "&laquo;"; b.setAttribute("aria-expanded", String(!folded));
	try { localStorage.setItem(QUEUE_FOLD_KEY, folded ? "1" : ""); } catch (e) { /* storage blocked */ }
}
$("btn-queue").addEventListener("click", () => foldQueue(!document.querySelector("main").classList.contains("queue-folded")));
try { if (localStorage.getItem(QUEUE_FOLD_KEY)) foldQueue(true); } catch (e) { /* storage blocked */ }

// ---- splitters: the light painter's model (src/tools/light_painter/app.js, initSplitter) ---------------------
// Each one sets a CSS variable on <main>; a double-click removes it, so the stylesheet default (and its narrow-window
// value) comes back. Sizes are per viewer in localStorage; the page works the same when storage is blocked.
const SPLIT_DRAG_MIN_PX = 3, SPLIT_STEP_PX = 20, CENTRE_MIN_PX = 360, QUEUE_MIN_PX = 150, SIDE_MIN_PX = 260, GAME_MIN_PX = 120, PROPS_MIN_PX = 120;
const mainEl = document.querySelector("main");
const widthOf = id => $(id).getBoundingClientRect().width, heightOf = id => $(id).getBoundingClientRect().height;
const SPLITS = [
	{ bar: "split-left", prop: "--queue", axis: "x", sign: 1, key: "grass_painter.split.queue", size: () => widthOf("queue-panel"),
		limits: () => [QUEUE_MIN_PX, mainEl.clientWidth - widthOf("side-panel") - widthOf("split-left") * 2 - CENTRE_MIN_PX] },
	{ bar: "split-right", prop: "--side", axis: "x", sign: -1, key: "grass_painter.split.side", size: () => widthOf("side-panel"),
		limits: () => [SIDE_MIN_PX, mainEl.clientWidth - widthOf("queue-panel") - widthOf("split-right") * 2 - CENTRE_MIN_PX] },
	{ bar: "split-side", prop: "--game-height", axis: "y", sign: 1, key: "grass_painter.split.game", size: () => heightOf("game-panel"),
		limits: () => [GAME_MIN_PX, heightOf("side-panel") - heightOf("split-side") - PROPS_MIN_PX] },
];
function setSplit(s, px, remember) {
	const [low, high] = s.limits(), v = Math.round(Math.min(Math.max(low, high), Math.max(low, px)));
	mainEl.style.setProperty(s.prop, v + "px");
	if (remember) { try { localStorage.setItem(s.key, String(v)); } catch (e) { /* storage may be blocked */ } }
}
function resetSplit(s) {
	mainEl.style.removeProperty(s.prop);
	try { localStorage.removeItem(s.key); } catch (e) { /* storage may be blocked */ }
}
for (const s of SPLITS) {
	const bar = $(s.bar);
	let drag = null;
	const at = ev => s.axis === "x" ? ev.clientX : ev.clientY;
	bar.addEventListener("pointerdown", ev => {
		if (s.bar === "split-left" && mainEl.classList.contains("queue-folded")) return;
		drag = { at: at(ev), size: s.size(), moved: false }; bar.setPointerCapture(ev.pointerId); bar.classList.add("dragging"); ev.preventDefault();
	});
	bar.addEventListener("pointermove", ev => {
		if (!drag) return;
		if (Math.abs(at(ev) - drag.at) < SPLIT_DRAG_MIN_PX && !drag.moved) return;
		drag.moved = true;
		setSplit(s, drag.size + s.sign * (at(ev) - drag.at), false);
	});
	const end = () => {
		if (!drag) return;
		const moved = drag.moved;
		drag = null; bar.classList.remove("dragging");
		if (moved) setSplit(s, s.size(), true);
	};
	bar.addEventListener("pointerup", end); bar.addEventListener("pointercancel", end);
	bar.addEventListener("dblclick", () => resetSplit(s));
	bar.addEventListener("keydown", ev => {
		const back = s.axis === "x" ? "ArrowLeft" : "ArrowUp", fwd = s.axis === "x" ? "ArrowRight" : "ArrowDown";
		const d = ev.key === back ? -SPLIT_STEP_PX : ev.key === fwd ? SPLIT_STEP_PX : 0;
		if (!d) return;
		ev.preventDefault(); ev.stopPropagation();
		setSplit(s, s.size() + s.sign * d, true);
	});
}
(function restoreSplits() {
	for (const s of SPLITS) {
		let v = 0;
		try { v = Number(localStorage.getItem(s.key)); } catch (e) { /* storage may be blocked */ }
		if (v > 0) setSplit(s, v, false);
	}
})();
// a window resize re-clamps only the sizes the viewer set (the defaults already fit)
window.addEventListener("resize", () => { for (const s of SPLITS) if (mainEl.style.getPropertyValue(s.prop)) setSplit(s, s.size(), false); });

// ---- controls --------------------------------------------------------------------------------------------
function setMode(m) { state.mode = m; pressSeg("mode-seg", m); state.hoverObj = null; if (m === "objects") $("objects").checked = true; markAll(); if (m === "tile") focusSelected(); else fit(); }
function setSize(n) { state.size = Math.max(1, Math.min(MAX_BRUSH, n)); $("size").value = state.size; $("size-out").textContent = state.size + " px"; requestDraw(); }
function setPaintClass(cls) { state.cls = cls; pressSeg("class-seg", cls); requestDraw(); }
segmented("mode-seg", setMode);
segmented("class-seg", setPaintClass);
segmented("tool-seg", v => { state.tool = v; requestDraw(); });
segmented("shape-seg", v => { state.shape = v; requestDraw(); });
$("btn-reviewed").addEventListener("click", () => { if (state.selected) setReviewed(state.selected, !state.reviewed.has(state.selected)); });
$("size").addEventListener("input", e => setSize(Number(e.target.value)));
$("tolerance").addEventListener("input", e => { state.tolerance = Number(e.target.value); $("tolerance-out").textContent = e.target.value; });
$("overlay").addEventListener("input", e => { state.overlay = Number(e.target.value) / 100; $("overlay-out").textContent = e.target.value + "%"; markAll(); });
$("queued-only").addEventListener("change", e => { state.queuedOnly = e.target.checked; markAll(); });
$("occurrence").addEventListener("change", () => { const o = state.detail && state.detail.occurrences[Number($("occurrence").value)]; if (o) goTo(o); });
$("btn-fit").addEventListener("click", () => state.mode === "tile" ? focusSelected() : fit());
$("btn-go").addEventListener("click", () => goTo({ map: $("map").value, x: Number($("go-x").value), y: Number($("go-y").value) }));
$("list-filter").addEventListener("input", () => renderQueue());
$("add-form").addEventListener("submit", async e => {
	e.preventDefault();
	const id = Number($("add-id").value); if (!(id > 0)) return;
	$("add-id").value = ""; selectTile(id, true);
});
function step(delta) {
	if (!state.listed.length) return;
	const i = state.listed.indexOf(state.selected);
	const next = state.listed[(i + delta + state.listed.length) % state.listed.length];
	if (next) selectTile(next, true);
}

// ---- hotkeys, and the overlay that lists them and lights each one up as it is used -----------------------
const HOTKEYS = [
	{ ids: ["1"], keys: "1", label: "Paint grass" }, { ids: ["2"], keys: "2", label: "Paint bare" },
	{ ids: ["3"], keys: "3", label: "Paint Dense (on grass)" }, { ids: ["`"], keys: "`", label: "Next layer" },
	{ ids: ["lmb", "rmb"], keys: "L / R click", label: "Layer / its partner (Dense: erase Dense)" },
	{ ids: ["b", "w", "s"], keys: "B / W / S", label: "Brush / wand / snap brush" }, { ids: ["q", "e"], keys: "Q / E", label: "Square / circle" },
	{ ids: ["[", "]"], keys: "[ / ]", label: "Brush size" }, { ids: ["shift"], keys: "Shift+wand", label: "Every match in view (35 x 35 tiles at most)" },
	{ ids: ["shift-line"], keys: "Shift+click", label: "Line from the last stroke" },
	{ ids: ["shift-drag"], keys: "Shift+drag", label: "Straight stroke" },
	{ ids: [" ", "mmb"], keys: "Space / mid drag", label: "Pan (the grass follows)" }, { ids: ["wheel"], keys: "Wheel", label: "Zoom" },
	{ ids: ["alt"], keys: "Alt+click", label: "Select tile" }, { ids: ["ctrl"], keys: "Ctrl+click", label: "Centre the view here" },
	{ ids: ["h"], keys: "H (hold)", label: "Hide layers" }, { ids: ["g"], keys: "G", label: "Blades on / off (game view)" },
	{ ids: ["o"], keys: "O", label: "Objects over the ground" },
	{ ids: ["y"], keys: "Y", label: "Mark the tile reviewed (toggle)" },
	{ ids: ["f"], keys: "F", label: "Fit" }, { ids: ["t", "a"], keys: "T / A", label: "Tile / area mode" },
	{ ids: ["n", "p"], keys: "N / P", label: "Next / previous tile" }, { ids: ["ctrl+z", "ctrl+y"], keys: "Ctrl+Z / Y", label: "Undo / redo" },
	{ ids: ["ctrl+s"], keys: "Ctrl+S", label: "Save all" }, { ids: ["l"], keys: "L", label: "Fold the tile list" }, { ids: ["?"], keys: "?", label: "Show / hide every key" },
];
const KEY_FLASH_MS = 180, KEY_PEEK_MS = 1400, KEYS_OPEN_KEY = "grass-painter.keys-open";
const keyRows = new Map();
(function buildKeys() {
	const ul = $("keys-list");
	for (const h of HOTKEYS) {
		const li = el("li", {}, el("span", { text: h.label }), el("kbd", { text: h.keys }));
		ul.appendChild(li);
		for (const id of h.ids) keyRows.set(id, li);
	}
})();
let lastKeyTimer = 0;
function flashKey(id, said) {
	const li = keyRows.get(id);
	if (li) {
		li.classList.add("hit"); clearTimeout(li.hitTimer); li.hitTimer = setTimeout(() => li.classList.remove("hit"), KEY_FLASH_MS);
		for (const other of keyRows.values()) if (other !== li) other.classList.remove("peek");
		li.classList.add("peek"); clearTimeout(li.peekTimer); li.peekTimer = setTimeout(() => li.classList.remove("peek"), KEY_PEEK_MS);
	}
	if (said) {
		const last = $("key-last"); last.textContent = said; last.classList.add("show");
		clearTimeout(lastKeyTimer); lastKeyTimer = setTimeout(() => last.classList.remove("show"), KEY_FLASH_MS * 6);
	}
}
function foldKeys(folded) {
	$("keys").classList.toggle("collapsed", folded); $("keys-head").setAttribute("aria-expanded", String(!folded));
	try { localStorage.setItem(KEYS_OPEN_KEY, folded ? "" : "1"); } catch (e) { /* storage blocked */ }
	return folded;
}
$("keys-head").addEventListener("click", () => foldKeys(!$("keys").classList.contains("collapsed")));
try { if (localStorage.getItem(KEYS_OPEN_KEY)) foldKeys(false); } catch (e) { /* storage blocked */ }
function holdKey(id, on) { const li = keyRows.get(id); if (li) li.classList.toggle("on", on); }
function syncModifiers(e) { holdKey("shift", e.shiftKey); holdKey("alt", e.altKey); holdKey("ctrl", e.ctrlKey); }
document.addEventListener("keydown", e => {
	syncModifiers(e);
	if (e.ctrlKey && !e.altKey && e.key.toLowerCase() === "s") { e.preventDefault(); flashKey("ctrl+s", "Save all"); saveAll(); return; }
	const typing = e.target.tagName === "SELECT" || e.target.tagName === "TEXTAREA" || (e.target.tagName === "INPUT" && /^(text|number|search)$/.test(e.target.type));
	if (typing) return;
	const k = e.key.toLowerCase();
	if (e.ctrlKey && k === "z") { e.preventDefault(); flashKey("ctrl+z", "Undo"); applyHistory(state.undo, state.redo); return; }
	if (e.ctrlKey && k === "y") { e.preventDefault(); flashKey("ctrl+y", "Redo"); applyHistory(state.redo, state.undo); return; }
	if (e.ctrlKey || e.altKey) return;
	if (k === " ") { e.preventDefault(); if (!state.spaceDown) flashKey(" ", "Pan"); state.spaceDown = true; holdKey(" ", true); return; }
	if (k === "h") { holdKey("h", true); if (!state.hideOverlay) { state.hideOverlay = true; markAll(); } return; }
	const size = d => () => { setSize(state.size + d); return "Size " + state.size + " px"; };
	const keys = {
		b: () => { state.tool = "brush"; pressSeg("tool-seg", "brush"); return "Brush"; },
		w: () => { state.tool = "wand"; pressSeg("tool-seg", "wand"); return "Wand"; },
		s: () => { state.tool = "snap"; pressSeg("tool-seg", "snap"); return "Snap brush"; },
		q: () => { state.shape = "square"; pressSeg("shape-seg", "square"); return "Square"; },
		e: () => { state.shape = "circle"; pressSeg("shape-seg", "circle"); return "Circle"; },
		"[": size(-1), "]": size(1), f: () => { $("btn-fit").click(); return "Fit"; },
		t: () => { setMode("tile"); return "Tile mode"; }, a: () => { setMode("area"); return "Area mode"; },
		n: () => { step(1); return "Next tile"; }, p: () => { step(-1); return "Previous tile"; },
		"1": () => { setPaintClass("grass"); return "Grass"; }, "2": () => { setPaintClass("bare"); return "Bare"; },
		"3": () => { setPaintClass("dense"); return "Dense"; },
		"`": () => { setPaintClass(CLASSES[(CLASSES.indexOf(state.cls) + 1) % CLASSES.length]); return CLASS_NAME[state.cls]; },
		g: () => { $("blades").checked = !$("blades").checked; return $("blades").checked ? "Blades on" : "Blades off"; },
		o: () => { $("objects").checked = !$("objects").checked; return $("objects").checked ? "Objects shown" : "Objects hidden"; },
		y: () => { $("btn-reviewed").click(); return "Reviewed"; },
		l: () => { $("btn-queue").click(); return "Tile list"; },
		"?": () => foldKeys(!$("keys").classList.contains("collapsed")) ? "List hidden" : "List shown",
	};
	if (keys[k]) { flashKey(k, keys[k]()); requestDraw(); }
});
document.addEventListener("keyup", e => {
	syncModifiers(e);
	if (e.key === " ") { e.preventDefault(); state.spaceDown = false; holdKey(" ", false); }
	if (e.key.toLowerCase() === "h") { holdKey("h", false); state.hideOverlay = false; markAll(); }
});
window.addEventListener("blur", () => {
	state.spaceDown = false;
	for (const id of [" ", "h", "shift", "alt", "ctrl"]) holdKey(id, false);
	if (state.hideOverlay) { state.hideOverlay = false; markAll(); }
});
window.addEventListener("beforeunload", e => { if (state.dirty.size) { e.preventDefault(); e.returnValue = ""; } });

// ---- the game view: the blade simulation, live from the masks --------------------------------------------
function simMaskOf(id) {
	const m = state.masks.get(id); if (!m) return null;
	return { mask: m, source: painted(id) || state.dirty.has(id) ? 1 : 2 };
}
// the bake's options (the Colour choice is read by nothing in the bake, so it never rebakes)
function simOpts() { return { decals: $("decals").value, decalsBlockRoots: $("decal-roots").checked, rootsUnderArt: !$("art-roots").checked }; }
// what the chunks are baked from, less the keys only a frame reads: an unchanged key never rebakes
function bakeKey() { return JSON.stringify([simLook(), simOpts()], (k, v) => FRAME_ONLY_KEYS.has(k) ? undefined : v); }
// a stroke's tile ids: the chunks that read them rebake (debounced while it is down; a finished stroke goes at once)
function requestSim(ids, now) {
	for (const id of ids) state.simIds.add(id);
	if (now) { clearTimeout(state.simTimer); state.simTimer = setTimeout(runSim, 0); return; }
	if (!state.simTimer) state.simTimer = setTimeout(runSim, SIM_UPDATE_MS);
}
function requestRebake() { state.simAll = true; if (!state.simTimer) state.simTimer = setTimeout(runSim, SIM_UPDATE_MS); }
function runSim() {
	state.simTimer = 0;
	if (!GrassSim.ready()) return;
	if (state.simAll) { GrassSim.setBake(simLook(), simOpts(), bakeKey()); requestDraw(); }   // the decals rule redraws the editor's objects
	if (state.simIds.size) { GrassSim.masksChanged([...state.simIds]); state.simIds.clear(); }
	state.simAll = false;
}
function simClip() {
	const sz = GrassSim.size(), win = GrassSim.windowRect();
	if (!$("follow").checked && win) return { x: win.x0, y: win.y0, w: win.x1 - win.x0, h: win.y1 - win.y0 };   // the whole grass window
	// what the editor shows, capped around its centre
	let x0 = Math.max(0, Math.floor(-view.ox / view.scale)), y0 = Math.max(0, Math.floor(-view.oy / view.scale));
	let x1 = Math.min(sz.W, Math.ceil((editor.width - view.ox) / view.scale)), y1 = Math.min(sz.H, Math.ceil((editor.height - view.oy) / view.scale));
	const cap = (a, b, max) => { if (b - a <= max) return [a, b]; const c = Math.round((a + b) / 2); return [c - max / 2, c + max / 2]; };
	[x0, x1] = cap(x0, x1, SIM_FOLLOW_MAX); [y0, y1] = cap(y0, y1, SIM_FOLLOW_MAX);
	return { x: Math.max(0, x0), y: Math.max(0, y0), w: Math.max(1, Math.min(sz.W, x1) - Math.max(0, x0)), h: Math.max(1, Math.min(sz.H, y1) - Math.max(0, y0)) };
}
const game = $("game"), gctx = game.getContext("2d");
let gameClip = null;
const PLACE_KEY = "grass_painter.place";
function tick(now) {
	requestAnimationFrame(tick);
	if (!GrassSim.ready()) return;
	// the grass window follows the editor's centre; the spot is remembered for the next visit
	const [vx, vy] = viewCentre(), r = state.region;
	GrassSim.setView(Math.max(0, Math.min(mapW() - 1, vx)), Math.max(0, Math.min(mapH() - 1, vy)));
	const px = r.unplacedId != null ? r.unplacedId : Math.floor(vx / TILE), py = r.unplacedId != null ? 0 : Math.floor(vy / TILE);
	if (!tick.place || tick.place.map !== r.map || tick.place.x !== px || tick.place.y !== py) {
		const place = tick.place = { map: r.map, x: px, y: py };
		$("go-x").value = place.x; $("go-y").value = place.y;
		try { localStorage.setItem(PLACE_KEY, JSON.stringify(place)); } catch (e) { /* blocked */ }
	}
	const w = GrassSim.windowRect();
	if (w && renderDisplace.at !== w.x0 + "," + w.y0) renderDisplace();
	// "baking N", and the chunks that failed every try ("N chunk(s) failed"); the text changes only when a count does
	const n = GrassSim.baking(), nf = GrassSim.failed(), baking = $("baking");
	if (baking.hidden !== !(n || nf)) baking.hidden = !(n || nf);
	if (tick.baking !== n || tick.failed !== nf) {
		baking.textContent = [n ? "baking " + n : "", nf ? nf + (nf === 1 ? " chunk" : " chunks") + " failed" : ""].filter(Boolean).join(", ");
		baking.title = nf ? "these chunks' bake failed every try (see the console); a look change, a stroke or a new map retries them" : "";
	}
	tick.baking = n; tick.failed = nf;
	const clip = simClip();
	gameClip = clip;
	const pre = { quality: $("quality").value, scale: outScale(), high: state.look.high };
	const size = GrassSim.outputSize(clip, pre);   // High: the canvas is at output resolution
	if (game.width !== size.w || game.height !== size.h) { game.width = size.w; game.height = size.h; }
	// Standard fits the box; High is shown 1:1 (one canvas pixel per screen pixel, scroll the box) so the pixels are honest
	const box = $("game-box"), native = pre.quality === "high";
	box.classList.toggle("native", native);
	const k = native ? 1 : Math.min(box.clientWidth / size.w, box.clientHeight / size.h);
	const cssW = Math.max(1, Math.floor(size.w * k)) + "px", cssH = Math.max(1, Math.floor(size.h * k)) + "px";
	if (game.style.width !== cssW) game.style.width = cssW;
	if (game.style.height !== cssH) game.style.height = cssH;
	const t = $("animate").checked ? now / 1000 : state.frozenT;
	if ($("animate").checked) state.frozenT = t;
	const v = { blades: $("blades").checked, quality: pre.quality, scale: pre.scale, vis: native && !state.forceFull ? { x: box.scrollLeft, y: box.scrollTop, w: box.clientWidth, h: box.clientHeight } : null, displace: $("disp").checked, night: $("night").checked,
		gpu: !CPU_BLADES, overlays: { mask: $("ov-mask").checked, roots: $("ov-roots").checked, depth: $("ov-depth").checked, footprint: $("ov-footprint").checked } };
	const look = simLook();
	// wind off and nothing a frame draws from changed (no edit, no pan, no slider): the canvas already shows it
	const key = $("animate").checked ? null : JSON.stringify([t, clip, size, v, look, GrassSim.version()]);
	if (key !== null && key === tick.key) {
		if (tick.perfDue) { tick.perfDue = false; tick.shown = now; showPerf(clip, size, pre); }   // the last redraw's figures
		return;
	}
	tick.key = key;
	const stats = GrassSim.frame(gctx, t, look, v, clip);
	if (stats) { state.perf.push(stats); if (state.perf.length > PERF_WINDOW) state.perf.shift(); }
	tick.perfDue = now - (tick.shown || 0) <= PERF_SHOW_MS;
	if (!tick.perfDue) { tick.shown = now; showPerf(clip, size, pre); }
}
function showPerf(clip, size, pre) {
	const st = GrassSim.stats(), ml = state.mapLoad || {}, win = GrassSim.windowRect(); if (!win) return;
	const p = state.perf, avg = p.length ? p.reduce((a, s) => a + s.ms, 0) / p.length : 0, worst = p.length ? Math.max(...p.map(s => s.ms)) : 0;
	const last = p[p.length - 1] || { blades: 0, written: 0, hidden: 0 }, fill = st.lastFill;
	$("perf").textContent = [
		"map          " + (ml.tiles || 0) + " tiles, " + (ml.objects || 0) + " objects: fetch " + (ml.fetch || 0).toFixed(0) + " ms, setup " + (ml.setup || 0).toFixed(0) + " ms",
		"grass window " + ((win.x1 - win.x0) / TILE) + " x " + ((win.y1 - win.y0) / TILE) + " tiles at " + (win.x0 / TILE) + ", " + (win.y0 / TILE) + "; shown " + clip.w + " x " + clip.h + " px",
		"chunks       " + st.held + " held, " + st.baking + " baking on " + (st.workers ? st.workers + " workers" : "the page") + " (margin " + st.margin + " tiles)",
		"blades       " + st.blades + " held, ~" + (st.bytes / 1048576).toFixed(1) + " MB of chunk data; " + st.canvases + " chunk canvases",
		"chunk bake   " + st.meanBake.toFixed(0) + " ms mean (worker time)" + (fill ? "; last fill " + fill.ms.toFixed(0) + " ms for " + fill.chunks + " chunks" : ""),
		"preview      " + (pre.quality === "high" ? "High at " + size.w + " x " + size.h + " (sx " + pre.scale.sx + ", sy " + pre.scale.sy + "), shown 1:1" : "Standard at " + size.w + " x " + size.h + " (world)"),
		"blades/frame " + avg.toFixed(2) + " ms avg, " + worst.toFixed(2) + " ms worst (" + (last.gpu ? "WebGL2, CPU submit time" : "JS, CPU") + ", last " + p.length + ", " + (pre.quality === "high" ? "High" : "Standard") + ")",
		"in clip      " + last.blades + " blades" + (last.gpu ? " sent to the GPU (pixels not counted there)" : ", " + last.written + " px written, " + last.hidden + " hidden by depth"),
		"measured in this tab; README sect. 5 has the client estimate",
	].join("\n");
}
game.addEventListener("mousemove", e => {
	if (!gameClip) return;
	const r = game.getBoundingClientRect();
	const i = GrassSim.info(gameClip.x + Math.floor((e.clientX - r.left) * gameClip.w / r.width), gameClip.y + Math.floor((e.clientY - r.top) * gameClip.h / r.height));
	if (!i) return;
	$("game-out").textContent = "tile " + i.tileX + "," + i.tileY + " id " + i.tileId + "  row " + i.row.toFixed(2) + "  occluder " + (i.occluderRow == null ? "-" : i.occluderRow.toFixed(1))
		+ (i.object ? "  object " + i.object.d : "") + (i.blocked ? "  [footprint]" : "");
});
game.addEventListener("click", e => {
	if (!gameClip) return;
	const r = game.getBoundingClientRect();
	const i = GrassSim.info(gameClip.x + Math.floor((e.clientX - r.left) * gameClip.w / r.width), gameClip.y + Math.floor((e.clientY - r.top) * gameClip.h / r.height));
	if (i && i.tileId) selectTile(i.tileId, false);
});
for (const id of ["decal-roots", "art-roots"]) $(id).addEventListener("change", requestRebake);
$("objects").addEventListener("change", requestDraw);
const CAPTURE_SCALE = 3;   // Standard captures at 3x nearest; High is already at output resolution and is saved 1:1
// view options "quality preview" and "output scale": remembered per viewer, never part of the saved look
const QUALITY_KEY = "grass_painter.quality", SCALE_KEY = "grass_painter.out_scale", CUSTOM_SCALE_KEY = "grass_painter.out_custom";
const MIN_OUT_SCALE = 1, MAX_OUT_SCALE = 4;
function outScale() {
	const v = $("out-scale").value;
	if (v === "custom") {
		const c = n => Math.min(MAX_OUT_SCALE, Math.max(MIN_OUT_SCALE, Number($(n).value) || MIN_OUT_SCALE));
		return { sx: c("out-sx"), sy: c("out-sy") };
	}
	const [sx, sy] = v.split(",").map(Number);
	return { sx, sy };
}
function syncOutCustom() { $("out-custom").hidden = $("out-scale").value !== "custom"; $("out-scale").disabled = $("quality").value !== "high"; }
try {
	const qv = localStorage.getItem(QUALITY_KEY); if (qv === "standard" || qv === "high") $("quality").value = qv;
	const sv = localStorage.getItem(SCALE_KEY); if (sv && [...$("out-scale").options].some(o => o.value === sv)) $("out-scale").value = sv;
	const cv = JSON.parse(localStorage.getItem(CUSTOM_SCALE_KEY) || "null"); if (cv) { $("out-sx").value = cv[0]; $("out-sy").value = cv[1]; }
} catch (e) { /* storage blocked */ }
syncOutCustom();
for (const id of ["quality", "out-scale", "out-sx", "out-sy"]) {
	$(id).addEventListener("change", () => {
		syncOutCustom(); state.perf = [];   // a cost figure is per quality
		try {
			localStorage.setItem(QUALITY_KEY, $("quality").value); localStorage.setItem(SCALE_KEY, $("out-scale").value);
			localStorage.setItem(CUSTOM_SCALE_KEY, JSON.stringify([$("out-sx").value, $("out-sy").value]));
		} catch (e) { /* storage blocked */ }
	});
}
// the game view as it is now, scaled up with nearest neighbour, saved by the server under build/screenshots/
async function captureGame(name) {
	state.forceFull = true; state.perf = [];   // a capture renders the whole canvas, not just the visible part
	await new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)));
	try { return await captureNow(name); } finally { state.forceFull = false; state.perf = []; }
}
async function captureNow(name) {
	const c = document.createElement("canvas");
	const cs = $("quality").value === "high" ? 1 : CAPTURE_SCALE;
	c.width = game.width * cs; c.height = game.height * cs;
	const g = c.getContext("2d");
	g.imageSmoothingEnabled = false;
	g.drawImage(game, 0, 0, c.width, c.height);
	const res = await api("/api/capture", { name, png: c.toDataURL("image/png") });
	setStatus("captured " + res.path + " (" + Math.round(res.bytes / 1024) + " KB)");
	return res;
}
$("btn-capture").addEventListener("click", () => {
	const d = new Date(), pad = n => String(n).padStart(2, "0");
	captureGame("view_" + d.getFullYear() + pad(d.getMonth() + 1) + pad(d.getDate()) + "_" + pad(d.getHours()) + pad(d.getMinutes()) + pad(d.getSeconds()))
		.catch(e => setStatus("capture failed: " + e.message, "error"));
});
$("decals").addEventListener("change", () => { requestRebake(); requestDraw(); });
// ---- the look: global sliders, and one slider set bound to the selected pass ----------------------------------
// what the sim draws: the globals and the passes that are on (solo: only the selected pass)
function simLook() {
	const L = state.look, passes = state.solo ? [L.passes[state.pass]] : L.passes.filter(p => p.on);
	return Object.assign({}, L, { passes, variation: state.variation });   // variation rides along, outside state.look
}
function slider(box, key, label, min, max, stepv, read, write) {
	const input = el("input", { type: "range", min, max, step: stepv, id: "look-" + key });
	const out = el("span", {});
	input.addEventListener("input", () => { write(Number(input.value)); out.textContent = input.value; if (!FRAME_ONLY_KEYS.has(key)) requestRebake(); });
	box.append(el("div", { class: "row" }, el("label", {}, label, input, out)));
	return () => { const v = read(); input.value = v; out.textContent = String(v); };
}
const lookSync = [];
function buildLook() {
	state.look = defaultLook();
	for (const [key, label, min, max, stepv] of GLOBAL_LOOK) {
		lookSync.push(slider($("look-global"), key, label, min, max, stepv, () => state.look[key], v => { state.look[key] = v; }));
	}
	for (const [key, label, min, max, stepv] of PASS_LOOK) {
		lookSync.push(slider($("look-pass"), key, label, min, max, stepv, () => state.look.passes[state.pass][key], v => { state.look.passes[state.pass][key] = v; }));
	}
	for (const [key, label, min, max, stepv] of HIGH_LOOK) {
		lookSync.push(slider($("look-high"), key, label, min, max, stepv, () => state.look.high[key], v => { state.look.high[key] = v; }));
	}
	for (const [key, label, min, max, stepv] of VARIATION_LOOK) {
		lookSync.push(slider($("look-variation"), key, label, min, max, stepv, () => state.variation[key], v => { state.variation[key] = v; }));
	}
	$("btn-variation-reset").addEventListener("click", () => { state.variation = Object.assign({}, VARIATION_DEFAULTS); syncLook(); requestRebake(); });
	const seg = $("pass-seg");
	state.look.passes.forEach((p, i) => seg.appendChild(el("button", { "data-v": String(i), "aria-pressed": String(i === state.pass), text: PASS_LABEL[p.name] || p.name })));
	segmented("pass-seg", v => { state.pass = Number(v); syncLook(); if (state.solo) requestRebake(); });
	$("pass-on").addEventListener("change", e => { state.look.passes[state.pass].on = e.target.checked; requestRebake(); });
	$("pass-solo").addEventListener("change", e => { state.solo = e.target.checked; requestRebake(); });
	$("pass-noise").addEventListener("change", e => { state.look.passes[state.pass].noise = e.target.checked; requestRebake(); });
	$("pass-mask").addEventListener("change", e => { state.look.passes[state.pass].mask = e.target.value; requestRebake(); });
	$("pass-clumps").addEventListener("change", e => { state.look.passes[state.pass].clumps = e.target.checked; requestRebake(); });
	$("pass-dense-bald").addEventListener("change", e => { state.look.passes[state.pass].dense_overrides_bald = e.target.checked; requestRebake(); });
	$("pass-bald-mode").addEventListener("change", e => { state.look.passes[state.pass].bald_mode = e.target.value; requestRebake(); });
	syncLook();
}
function syncLook() {
	for (const f of lookSync) f();
	const p = state.look.passes[state.pass];
	pressSeg("pass-seg", String(state.pass));
	$("pass-on").checked = p.on; $("pass-noise").checked = p.noise !== false; $("pass-mask").value = p.mask || "grass"; $("pass-solo").checked = state.solo;
	$("pass-clumps").checked = !!p.clumps; $("pass-dense-bald").checked = p.dense_overrides_bald !== false;
	$("pass-bald-mode").value = p.bald_mode || "noise";   // a look saved before HB-0816 has no key: the noise sheet
}
function applyLook(look) {
	// a saved look over the defaults: globals by key, passes by name (an older single-pass look fills "normal")
	const L = defaultLook();
	for (const [key] of GLOBAL_LOOK) if (look[key] != null) L[key] = look[key];
	for (const saved of look.passes || []) {
		const into = L.passes.find(p => p.name === saved.name);
		if (into) Object.assign(into, saved);
	}
	if (look.high) for (const [key] of HIGH_LOOK) if (look.high[key] != null) L.high[key] = look.high[key];   // a missing block = defaults
	state.variation = Object.assign({}, VARIATION_DEFAULTS);   // a missing block = defaults
	if (look.variation) for (const [key] of VARIATION_LOOK) if (look.variation[key] != null) state.variation[key] = look.variation[key];
	state.look = L; syncLook();
}
// The Preset dropdown lists the shared file's presets when it has any (values are indexes); with no file it lists the
// built-in starting points (values are keys) as before.
function fillPresets() {
	const sel = $("preset"), S = state.shared;
	if (S.present) {
		sel.replaceChildren(...S.presets.map((p, i) => el("option", { value: String(i), text: p.name })));
		sel.value = String(S.active);
	} else {
		sel.replaceChildren(el("option", { value: "", text: "(choose)" }), ...PRESETS.map(([key, label]) => el("option", { value: key, text: label })));
	}
	$("preset-new-row").hidden = S.error != null;
	$("look-file-note").textContent = S.error ? S.error + " Saving to it is off until it is fixed by hand."
		: S.present ? (S.drift ? "Shared look file in use; its base differs from painted_grass.json (the archive was re-exported)." : "Shared look file in use.")
		: "No shared look file: Save look writes painted_grass.json; Save as new makes the file.";
}
async function sharedWrite(path, body) {
	state.sharedBusy = true;
	try {
		const res = await api(path, Object.assign({ revision: state.shared.revision }, body));
		await loadShared();      // the new stamp and revision, so the next poll sees our own write as known
		return res;
	} catch (e) {
		setStatus("shared look file: " + e.message, "error");
		await loadShared();   // the disk state, with the edits kept unsaved
		return null;
	} finally { state.sharedBusy = false; }
}
async function loadShared() {
	state.shared = await api("/api/looks");
	fillPresets();
}
$("preset").addEventListener("change", async e => {
	const key = e.target.value;
	if (state.shared.present) {
		const index = Number(key), p = state.shared.presets[index];
		if (!p || !await sharedWrite("/api/looks/active", { index })) { fillPresets(); return; }
		applyLook(p.look); markLookClean(); requestRebake(); setStatus("preset: " + p.name + " (active)");
		return;
	}
	if (!key) return;
	const keepHigh = Object.assign({}, state.look.high), presetValues = presetLook(key);
		presetValues.high = keepHigh; presetValues.variation = Object.assign({}, state.variation); presetValues.object_reach = state.look.object_reach;
		applyLook(presetValues);
	const night = $("night"); night.checked = !!(PRESETS.find(x => x[0] === key)[5]); night.dispatchEvent(new Event("change"));
	requestRebake(); setStatus("preset: " + key + " (Save look to keep it)");
});
// The shared file changed under the page (the client saved, or someone edited it): a clean page follows it, a page with
// unsaved slider edits keeps them and offers a Reload (never an intrusive reload or a lost edit).
async function refreshShared() {
	const before = state.shared, was = before.present ? JSON.stringify(before.presets[before.active]) : null;
	await loadShared();
	const S = state.shared;
	const now = S.present ? JSON.stringify(S.presets[S.active]) : null;
	if (S.error) { setStatus("shared look file: " + S.error, "error"); return; }
	if (now === was || !S.present) { if (was && !S.present) setStatus("shared look file is gone: Save look writes painted_grass.json"); return; }
	const take = () => { applyLook(S.presets[S.active].look); markLookClean(); requestRebake(); setStatus("preset: " + S.presets[S.active].name + " (reloaded from the file)"); };
	if (lookSnapshot() === state.lookBase) { take(); return; }
	const n = $("notice");
	n.hidden = false;
	n.replaceChildren("The shared look file changed while you have unsaved look edits. Your edits are kept; Save overwrites the file's preset. ",
		el("button", { text: "Reload", onclick: () => { take(); n.hidden = true; } }), " ", el("button", { text: "Dismiss", onclick: () => { n.hidden = true; } }));
}
// The look as the page last agreed it with the disk: the sliders are "edited" when state.look differs from it.
const lookSnapshot = () => JSON.stringify([state.look, state.variation]);   // the saved look = state.look + state.variation
function markLookClean() { state.lookBase = lookSnapshot(); }
$("btn-save-look").addEventListener("click", async () => {
	const saved = Object.assign({}, state.look, { variation: state.variation });
	if (state.shared.error) { setStatus("shared look file: " + state.shared.error, "error"); return; }
	if (state.shared.present) {
		if (!await sharedWrite("/api/looks/save", { index: state.shared.active, look: saved })) return;
		markLookClean(); setStatus("look saved into preset " + state.shared.presets[state.shared.active].name); return;
	}
	if (!await writeStore("/api/look", { look: saved })) return;
	state.store.look = (await api("/api/store")).look;   // the server's cleaned copy, so a later poll compares like with like
	markLookClean(); setStatus("look saved");
});
$("btn-save-new").addEventListener("click", async () => {
	const name = $("preset-name").value.trim();
	if (!name) { setStatus("type a name for the new preset", "error"); return; }
	if (!await sharedWrite("/api/looks/add", { name, look: Object.assign({}, state.look, { variation: state.variation }) })) return;
	$("preset-name").value = "";
	markLookClean(); setStatus("look saved as new preset " + name);
});
// ---- object displacement (HB-0745): per display id, how strongly an object pushes grass aside -------------------------
// Stored beside the look in painted_grass.json as the user's edits only; an id with no edit has weight 0 (displacement is
// off by default). The export writes the weights for the client.
const OBJECT_CATEGORY_NAME = { 1: "tree", 2: "building", 3: "prop", 4: "decal" };   // footprint_data.py CATEGORY_NAMES
const DISPLACE_STEP = 0.05, DISPLACE_THUMB_PX = 40;
function defaultDisplace(d) { return 0; }   // off by default: no object presses grass until the user sets a weight
function displaceOf(d) { const u = state.store.displacement || {}; return String(d) in u ? u[String(d)] : defaultDisplace(d); }
function weightFor(d) { return state.preview && state.preview.d === d ? state.preview.w : displaceOf(d); }
// the sim's push field follows the weights live (no rebake): the saved values, with the slider being dragged on top
function refreshPush() { if (GrassSim.ready()) GrassSim.setPush(weightFor); }
async function setDisplace(d, weight) {
	// weight null = back to the default; the whole override map is sent so the server keeps one source of truth
	const next = Object.assign({}, state.store.displacement || {});
	if (weight == null) delete next[String(d)]; else next[String(d)] = Math.round(Math.min(1, Math.max(0, weight)) / DISPLACE_STEP) * DISPLACE_STEP;
	for (const k of Object.keys(next)) next[k] = Math.round(next[k] * 100) / 100;
	state.preview = weight == null ? null : { d, w: next[String(d)] };
	refreshPush();
	const ok = await writeStore("/api/displacement", { weights: next });
	state.preview = null;
	if (ok) state.store.displacement = next;
	refreshPush(); renderDisplace();
	if (ok) setStatus("object " + d + " displace weight " + (weight == null ? "reset to default" : next[String(d)]));
}
// one object's row: thumbnail, name, the 0-1 "Displace weight" slider and a Reset when it is edited. Used by the list and
// by the selection panel (idPrefix keeps the two sets of ids apart).
function displaceRow(d, category, idPrefix, extra) {
	const user = String(d) in (state.store.displacement || {}), w = weightFor(d);
	const out = el("span", { class: "displace-out", text: w.toFixed(2) });
	const input = el("input", { type: "range", min: 0, max: 1, step: DISPLACE_STEP, value: w, id: idPrefix + d, "aria-label": "Displace weight, object " + d });
	input.addEventListener("input", () => { out.textContent = Number(input.value).toFixed(2); state.preview = { d, w: Number(input.value) }; refreshPush(); });
	input.addEventListener("change", () => setDisplace(d, Number(input.value)));
	const thumb = el("img", { src: "/api/frame/" + d + ".png", width: DISPLACE_THUMB_PX, height: DISPLACE_THUMB_PX, alt: "" });
	const reset = el("button", { class: "displace-reset", text: "Reset", title: "Back to the default (0, no displacement)", onclick: () => setDisplace(d, null) });
	reset.hidden = !user;
	const name = "object " + d + " (" + (OBJECT_CATEGORY_NAME[category] || "?") + ")" + (user ? " •" : "") + (extra ? " - " + extra : "");
	return el("div", { class: "displace-row" + (state.selObject === d ? " sel" : ""), "data-d": String(d) }, thumb,
		el("span", { class: "displace-name", text: name }),
		el("label", { title: "Displace weight: 0 = grass ignores it, 1 = pushes grass aside fully" }, "Displace weight ", input, out), reset);
}
// the objects the list offers: those in the grass window (the old area's), re-listed when the window moves
function windowObjects() { const w = GrassSim.windowRect(); return w ? GrassSim.objectsIn(w) : []; }
function renderDisplace() {
	const box = $("displace-list"); if (!box) return;
	const w = GrassSim.windowRect();
	renderDisplace.at = w ? w.x0 + "," + w.y0 : "";
	const seen = new Map();
	for (const o of windowObjects()) if (!seen.has(o.d)) seen.set(o.d, o.category);
	const ids = [...seen.keys()].sort((a, b) => (seen.get(a) === 2 ? 0 : 1) - (seen.get(b) === 2 ? 0 : 1) || a - b);
	box.replaceChildren();
	if (!ids.length) box.append(el("p", { class: "muted small", text: "No objects round the view." }));
	for (const d of ids) {
		const row = displaceRow(d, seen.get(d), "displace-");
		row.addEventListener("click", e => { if (!e.target.closest("input,button")) selectObject(d); });
		box.append(row);
	}
	renderObjPanel(seen);
}
// ---- Objects mode: pick an object on the map, set its weight (HB-0745) ---------------------------------------
const reachPx = () => (state.look.object_reach == null ? 0.05 : state.look.object_reach) * TILE;   // the press band (look.object_reach)
function footprintTiles(o) { return (o.footprint == null ? [[0, 0]] : o.footprint).map(([dx, dy]) => [o.x + dx, o.y + dy]); }
function objectAt(px, py) {
	// the object whose art covers the pixel, else the one whose footprint holds its tile
	if (!state.region) return null;
	const o = GrassSim.coverAt(px, py); if (o) return o;
	const tx = Math.floor(px / TILE), ty = Math.floor(py / TILE);
	for (const c of GrassSim.objectsIn({ x0: px, y0: py, x1: px + 1, y1: py + 1 })) if (footprintTiles(c).some(([x, y]) => x === tx && y === ty)) return c;
	return null;
}
function selectObject(d, fromMap) {
	state.selObject = d;
	renderDisplace(); requestDraw();
	if (d != null && fromMap) { const row = document.querySelector('#displace-list .displace-row[data-d="' + d + '"]'); if (row) row.scrollIntoView({ block: "nearest" }); }
}
function pickObject(px, py) { const o = objectAt(px, py); selectObject(o ? o.d : null, true); }
function renderObjPanel(seen) {
	const box = $("obj-panel"); if (!box) return;
	box.replaceChildren();
	const d = state.selObject;
	if (d == null) { box.append(el("p", { class: "muted small", text: "Objects mode: hover an object to see its footprint, click to select it and set its Displace weight." })); return; }
	const placements = windowObjects().filter(o => o.d === d);
	const category = placements.length ? placements[0].category : (seen && seen.get(d));
	box.append(displaceRow(d, category, "objsel-", placements.length + " placement" + (placements.length === 1 ? "" : "s") + " round the view"));
}
function drawObjectHud(g, s) {
	const [tx0, ty0, tx1, ty1] = viewTiles();
	const shown = GrassSim.objectsIn({ x0: tx0 * TILE, y0: ty0 * TILE, x1: tx1 * TILE, y1: ty1 * TILE });
	const tileRect = (tx, ty, grow) => [view.ox + tx * TILE * s - grow * s, view.oy + ty * TILE * s - grow * s, TILE * s + 2 * grow * s, TILE * s + 2 * grow * s];
	const paint = (o, fill, stroke, width) => {
		for (const [tx, ty] of footprintTiles(o)) {
			const q = tileRect(tx, ty, 0);
			g.fillStyle = fill; g.fillRect(q[0], q[1], q[2], q[3]);
			g.strokeStyle = stroke; g.lineWidth = width; g.strokeRect(q[0] + 0.5, q[1] + 0.5, q[2] - 1, q[3] - 1);
		}
	};
	if (state.selObject != null) {
		g.setLineDash([4, 4]); g.strokeStyle = "rgba(70,200,255,0.6)"; g.lineWidth = 1;
		for (const o of shown) if (o.d === state.selObject) for (const [tx, ty] of footprintTiles(o)) { const q = tileRect(tx, ty, reachPx()); g.strokeRect(q[0] + 0.5, q[1] + 0.5, q[2] - 1, q[3] - 1); }
		g.setLineDash([]);
		for (const o of shown) if (o.d === state.selObject) paint(o, "rgba(70,200,255,0.28)", "#46c8ff", 2);
	}
	if (state.hoverObj) paint(state.hoverObj, "rgba(255,200,60,0.25)", "#ffc83c", 1.5);
}
function showNotice(text) {
	const n = $("notice");
	n.hidden = false;
	n.replaceChildren(text + " ", el("button", { text: "Dismiss", onclick: () => { n.hidden = true; } }));
}

// ---- live refresh: data patched in place, styles swapped in place, scripts offer a reload ----------------
// The disk changed under the page. Clean tiles and an unedited look follow the disk; unsaved paint and an edited look are
// kept (never overwritten, never an intrusive reload) and a notice names them: Save overwrites the disk copy, Discard or
// Revert takes it.
async function refreshStore() {
	const s = await api("/api/store");
	const old = state.store;
	const moved = id => JSON.stringify([old.tiles[id], (old.dense || {})[id]]) !== JSON.stringify([s.tiles[id], (s.dense || {})[id]]);
	const clash = [...state.dirty].filter(moved);
	const lookMoved = JSON.stringify(old.look) !== JSON.stringify(s.look);
	const lookEdited = lookSnapshot() !== state.lookBase;
	Object.assign(state.store, s);
	for (const id of clash) { state.saved.set(id, baseline(id)); updateDirty(id); }   // unsaved paint is now measured against the new disk copy
	resetClean(); renderQueue(); showTile(); refreshCounts(); refreshPush(); renderDisplace();
	if (lookMoved && !lookEdited) { applyLook(s.look || {}); markLookClean(); requestRebake(); }
	const what = clash.map(id => "tile " + id);
	if (lookMoved && lookEdited) what.push("the look");
	if (what.length) showNotice("Changed on disk while you have unsaved edits: " + what.join(", ") + ". Your edits are kept; Save overwrites the disk copy. Discard all takes the disk tiles; for the look, reload the page.");
}
async function poll() {
	try {
		const h = await api("/api/health");
		if (state.scripts == null) { state.scripts = h.scripts; state.style = h.style; }
		if (h.revision !== state.store.revision && !state.writing && !state.saving) { await refreshStore(); await loadList(); setStatus("painted_grass.json changed on disk - picked up"); }
		if (JSON.stringify(h.looks) !== JSON.stringify(state.shared.stamp) && !state.sharedBusy) { await refreshShared(); }
		if (h.style !== state.style) { state.style = h.style; $("style").href = "style.css?v=" + h.style; }
		if (h.scripts !== state.scripts && $("banner").hidden) {
			$("banner").hidden = false;
			$("banner").replaceChildren((state.dirty.size ? "The tool was updated - Save all first (" + state.dirty.size + " unsaved). " : "The tool was updated. "),
				el("button", { text: "Reload this page", onclick: () => location.reload() }));
		}
	} catch (e) { /* the server may be restarting */ }
}

// ---- start -----------------------------------------------------------------------------------------------
(async function start() {
	buildLook();
	let s;
	try { s = await api("/api/summary"); } catch (e) { setStatus("summary failed: " + e.message, "error"); return; }
	Object.assign(state.store, s.store);
	state.reviewed = new Set(s.reviewed || []);
	state.list = s.list;
	await loadShared();
	const S = state.shared;
	applyLook(S.present ? S.presets[S.active].look : s.store.look || {});   // the file's active preset, else painted_grass.json's look
	markLookClean();
	if (S.error) setStatus("shared look file: " + S.error, "error");
	$("map").replaceChildren(...s.maps.map(m => el("option", { value: m, text: m })));
	let place = null;
	try { place = JSON.parse(localStorage.getItem(PLACE_KEY)); } catch (e) { /* blocked */ }
	if (!place || !(s.maps.includes(place.map) || place.map === UNPLACED_MAP)) place = { map: s.maps.includes("afarm") ? "afarm" : s.maps[0], x: 38, y: 84 };
	renderQueue(); refreshCounts();
	setStatus("world: " + s.world);
	await loadMap(place);
	requestAnimationFrame(tick);
	setInterval(poll, POLL_MS);
	poll();
})();
