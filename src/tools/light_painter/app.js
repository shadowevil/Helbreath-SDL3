"use strict";
// Light painter page (HB-0720). Left: the fixture queue. Middle: the area editor (ground + object layers) with the
// light gizmo. Right: the game-view light preview (preview.js), the controls, and the log.

const TILE = 32;
const WRITE_HEADER = "X-Light-Painter";
const HANDLE_RADIUS_PX = 9;
const DEFAULT_ZOOM_MAX = 6, ZOOM_MIN = 0.1, ZOOM_STEP = 1.15;
const MIN_POOL_TILES = 0.25;
const ISO_RATIO = 0.5;                       // the ground is seen at 2:1 (light_ground_iso_ratio)
const DEFAULT_POOL_TILES_X = 8, DEFAULT_POOL_TILES_Y = 4;
const DEFAULT_HALO_PX = 46;                  // source_halo_radius: what halo_radius 0 draws
const DEFAULT_TINT = [255, 176, 105];
const WALL_DEPTH_SEARCH_ROWS = 12;
const GAME_FRAME_MS = 50;
const FRAME_KEYS = new Set(["x", "y", "ambient_x", "ambient_y", "ambient_x_width", "ambient_y_height", "brightness", "pool_brightness"]);
const INT_KEYS = new Set(["x", "y", "ambient_x", "ambient_y", "depth_row"]);
const AREA_CACHE_MAX = 6;
const LAST_FIXTURE_KEY = "light_painter.last_fixture";

const $ = (id) => document.getElementById(id);
const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));
const round = (v, step) => Math.round(v / step) * step;

function el(tag, props, ...children) {
	const node = document.createElement(tag);
	for (const [k, v] of Object.entries(props || {})) {
		if (k === "class") node.className = v;
		else if (k === "text") node.textContent = v;
		else if (k.startsWith("on")) node.addEventListener(k.slice(2), v);
		else if (v !== false && v != null) node.setAttribute(k, v === true ? "" : v);
	}
	for (const c of children) if (c != null) node.append(c);
	return node;
}

async function api(path, body) {
	const opts = body === undefined ? {} : { method: "POST", headers: { [WRITE_HEADER]: "1", "Content-Type": "application/json" }, body: JSON.stringify(body) };
	const res = await fetch(path, opts);
	const data = await res.json().catch(() => ({ error: "bad reply" }));
	if (!res.ok) throw new Error(data.error || res.statusText);
	return data;
}

const state = {
	summary: null,
	store: { extra_objects: [], fixtures: {} },
	dirty: false,
	editCount: 0,            // bumped by every edit: a save clears dirty only if it did not move meanwhile
	revision: null,          // the drafts revision the server last told this page; /api/store refuses a stale one
	key: null,
	detail: null,
	occ: 0,
	area: null,
	groundImage: null,
	lightIndex: 0,
	frameSel: null,          // null = the light as written; n = editing frame n's override
	zoom: 1, panX: 0, panY: 0,
	drag: null,
	strays: [],
	images: new Map(),       // display id -> Image
	worldData: null, worldKey: "",
	gameQueued: false,
	clock: 0,
	assetsStamp: null,
	undo: [], redo: [], queueStale: false, syncStale: false,
	areaCache: new Map(),
	browse: [], browseOpen: new Set(), browseRows: new Map(), searchRows: [], searchBusy: false, pick: false,
};

// ---- status and log -----------------------------------------------------------------------------------

function setStatus(text, kind) {
	const node = $("status");
	node.textContent = text;
	node.className = "status" + (kind ? " " + kind : "");
}
function refreshStatus() { setStatus(state.dirty ? "unsaved changes (Ctrl+S)" : "saved", state.dirty ? "dirty" : ""); }
function log(text) { $("log").textContent = text; }
function markDirty() { if (!detailReady()) return; state.dirty = true; state.editCount++; refreshStatus(); state.queueStale = true; requestFlush(); }

// One frame's work, however many edits landed in it: the queue badges, the controls' values, the editor, the preview.
let flushQueued = false;
function requestFlush(controls) {
	if (controls) state.syncStale = true;
	if (flushQueued) return;
	flushQueued = true;
	requestAnimationFrame(() => {
		flushQueued = false;
		if (state.queueStale) { state.queueStale = false; renderQueue(); }
		if (state.syncStale) { state.syncStale = false; syncControls(); drawEditor(); scheduleGame(false); }
	});
}

// ---- undo / redo (global across fixtures; the water painter keeps per-stroke stacks of 200, same bound) -----
const MAX_UNDO = 200;
let gestureOpen = false;
function snapshot() { return { s: JSON.stringify(state.store.fixtures), key: state.key }; }
function pushUndo() {
	state.undo.push(snapshot());
	if (state.undo.length > MAX_UNDO) state.undo.shift();
	state.redo = [];
}
// Called before any change to the drafts: one undo step per call, or one per gesture (a drag, a slider hold).
function recordEdit() { if (!gestureOpen && detailReady()) pushUndo(); }
function beginGesture() { if (!gestureOpen && detailReady()) { pushUndo(); gestureOpen = true; } }
function endGesture() { gestureOpen = false; }

async function applyHistory(from, to) {
	if (!from.length) return;
	to.push(snapshot());
	const snap = from.pop();
	state.store.fixtures = JSON.parse(snap.s);
	state.dirty = true; state.editCount++; refreshStatus();
	if (snap.key !== state.key) await selectFixture(snap.key);
	state.lightIndex = Math.min(state.lightIndex, Math.max(0, currentLights().length - 1));
	buildControls();
	state.queueStale = true;
	requestFlush(true);
}
const undo = () => applyHistory(state.undo, state.redo);
const redo = () => applyHistory(state.redo, state.undo);

// ---- revert to the game's own state (the archive's light_emitters.json) -----------------------------------
function archiveRow(key) { return state.summary.groups.flatMap((g) => g.items).find((i) => i.key === key); }

function differsFromOriginal(key) {
	const d = draftOf(key);
	if (!d) return false;
	const row = archiveRow(key);
	const original = (row && row.archive_lights) || (key === state.key && state.detail && state.detail.archive_lights) || [];
	return JSON.stringify(d.lights) !== JSON.stringify(original) || (d.offs || []).length > 0;
}

function confirmDialog(message, primary) {
	return new Promise((resolve) => {
		const done = (v) => { overlay.remove(); window.removeEventListener("keydown", onKey, true); resolve(v); };
		const onKey = (ev) => { if (ev.key === "Escape") { ev.preventDefault(); done(false); } };
		const ok = el("button", { class: "primary", text: primary, onclick: () => done(true) });
		const overlay = el("div", { class: "modal" }, el("div", { class: "dialog", role: "dialog", "aria-modal": "true" },
			el("p", { text: message }), el("div", { class: "dialog-buttons" }, ok, el("button", { text: "Cancel", onclick: () => done(false) }))));
		document.body.append(overlay);
		window.addEventListener("keydown", onKey, true);
		ok.focus();
	});
}

async function revertFixture() {
	if (!draftOf(state.key)) return;
	if (!(await confirmDialog("Revert " + state.detail.label + " to the game's light_emitters.json? Your edits to it are discarded (Ctrl+Z brings them back).", "Revert"))) return;
	pushUndo();
	delete state.store.fixtures[state.key];
	state.lightIndex = 0; state.frameSel = null;
	markDirty(); buildControls(); requestFlush(true);
}

async function revertAll() {
	const n = Object.keys(state.store.fixtures).length;
	if (!n) return;
	if (!(await confirmDialog("Revert all " + n + " edited fixture(s) to the game's light_emitters.json? Ctrl+Z brings them back.", "Revert all"))) return;
	pushUndo();
	state.store.fixtures = {};
	state.lightIndex = 0; state.frameSel = null;
	markDirty(); buildControls(); requestFlush(true);
}

// ---- drafts -------------------------------------------------------------------------------------------

function draftOf(key) { return state.store.fixtures[key] || null; }

// The open fixture's detail, only once it has loaded: while a pick is in flight the old detail must not serve the new key.
function detailReady() { return !!state.detail && state.detail.key === state.key; }
function archiveLights() { return (detailReady() && state.detail.archive_lights) || null; }

// The lights shown for the open fixture: its draft, else the archive's entry (read-only until edited), else none.
function currentLights() {
	const d = draftOf(state.key);
	if (d) return d.lights;
	const a = archiveLights();
	return a ? JSON.parse(JSON.stringify(a)) : [];
}

function ensureDraft() {
	if (!detailReady()) return { include: false, lights: [], offs: [] };     // mid-load: the edit lands nowhere
	let d = draftOf(state.key);
	if (!d) {
		d = { include: true, lights: currentLights(), offs: [] };
		if (state.detail.kind !== "object") d.anchor = state.detail.suggested_anchor;
		state.store.fixtures[state.key] = d;
	}
	return d;
}

function defaultLight(x, y) {
	const meta = frameMeta(0);
	const groundY = state.detail.kind === "object" && meta ? Math.max(y + TILE, meta.h) : y + 40;
	return { x, y, ambient_x: x, ambient_y: Math.round(groundY), ambient_x_width: DEFAULT_POOL_TILES_X, ambient_y_height: DEFAULT_POOL_TILES_Y, brightness: 1.0 };
}

// The light with the open frame's overrides applied (the client resolves `frames` the same way).
function effective(light, frame) {
	if (frame == null || !light.frames) return light;
	const over = light.frames.find((f) => f.frame === frame);
	if (!over) return light;
	const out = Object.assign({}, light);
	for (const [k, v] of Object.entries(over)) if (k !== "frame") out[k] = v;
	return out;
}

function frameOverride(light, frame) { return (light.frames || []).find((f) => f.frame === frame) || null; }

function setKey(name, value) {
	recordEdit();
	const d = ensureDraft();
	const light = d.lights[state.lightIndex];
	if (!light) return;
	if (state.frameSel != null && FRAME_KEYS.has(name)) {
		let over = frameOverride(light, state.frameSel);
		if (value == null || value === light[name]) {
			if (over) delete over[name];
		} else {
			if (!over) { over = { frame: state.frameSel }; light.frames = (light.frames || []).concat([over]); }
			over[name] = value;
		}
		if (light.frames) {
			light.frames = light.frames.filter((f) => Object.keys(f).length > 1).sort((a, b) => a.frame - b.frame);
			if (!light.frames.length) delete light.frames;
		}
	} else if (value == null) {
		delete light[name];
	} else {
		light[name] = value;
	}
	afterEdit();
}

function afterEdit() {
	markDirty();
	requestFlush(true);
}

// ---- fixture context ----------------------------------------------------------------------------------

function frameMeta(index) {
	const d = state.detail;
	if (!d || d.kind !== "object") return null;
	return d.frames[String(d.display_id + index)] || null;
}

function occurrence() { return state.detail && state.detail.occurrences[state.occ]; }

function anchorTile() {
	const d = draftOf(state.key);
	return (d && d.anchor) || (state.detail && state.detail.suggested_anchor) || null;
}

// The art/cell origin (region px) the light's x/y are measured from, for the open placement.
function origin() {
	const a = state.area, o = occurrence();
	if (!a || !o) return null;
	if (state.detail.kind === "object") {
		const meta = frameMeta(state.frameSel == null ? 0 : state.frameSel) || { pivot_x: 0, pivot_y: 0 };
		return { x: (o.x - a.x0) * TILE + meta.pivot_x, y: (o.y - a.y0) * TILE + meta.pivot_y, cellY: o.y };
	}
	const tile = anchorTile();
	const cell = o.cells.find((c) => c[2] === tile) || o.cells[0];
	return { x: (cell[0] - a.x0) * TILE, y: (cell[1] - a.y0) * TILE, cellX: cell[0], cellY: cell[1], bottom: o.y1 };
}

// What the client uses when depth_row is not authored: the first walkable row below the flame (wall_depth_row).
function defaultDepthRow(light) {
	const a = state.area, o = origin();
	if (!a || !o) return 0;
	const column = o.cellX + Math.floor(light.x / TILE) - a.x0;
	const flameRow = o.cellY + Math.floor(light.y / TILE);
	let row = flameRow;
	while (row - flameRow < WALL_DEPTH_SEARCH_ROWS && column >= 0 && column < a.w && row - a.y0 >= 0 && row - a.y0 < a.h
		&& a.blocked[(row - a.y0) * a.w + column] === 1) row++;
	return row - o.cellY;
}

// ---- loading ------------------------------------------------------------------------------------------

async function loadSummary() {
	state.summary = await api("/api/summary");
	state.browse = (await api("/api/browse")).groups;
	if (!state.dirty || !Object.keys(state.store.fixtures).length) { state.store = state.summary.store; state.revision = state.summary.store.revision; }
	renderQueue();
	renderBrowse();
	$("differs").replaceChildren(...LightPreview.DIFFERENCES.map((t) => el("li", { text: t })));
	if (state.summary.base_error) log("WARNING: the archive's light_emitters.json does not parse by the client's rules:\n" + state.summary.base_error);
}

function badges(item) {
	const d = draftOf(item.key);
	const out = [];
	if (d && d.lights.length) out.push(el("span", { class: "badge lit", text: d.lights.length + " light" + (d.lights.length > 1 ? "s" : "") }));
	if (differsFromOriginal(item.key)) out.push(el("span", { class: "badge edited", title: "differs from the game's light_emitters.json", text: "edited" }));
	if (d && d.include) out.push(el("span", { class: "badge export", text: "export" }));
	else if (item.archive) out.push(el("span", { class: "badge archive", text: "in game" }));
	return out;
}

function searchText() { return ($("search").value || "").trim().toLowerCase(); }

function renderQueue() {
	if (!state.summary) return;
	const ul = $("queue"), q = searchText();
	ul.replaceChildren();
	for (const g of state.summary.groups) {
		const items = g.items.filter((i) => !q || (i.label + " " + g.group).toLowerCase().includes(q));
		if (!items.length) continue;
		ul.append(el("li", { class: "group", text: g.group }));
		for (const item of items) {
			const count = item.placements + " placed" + (item.partial ? " (+" + item.partial + " partial)" : "");
			const li = el("li", { class: item.key === state.key ? "active" : "", "data-key": item.key, title: item.indoor_ignored ? item.indoor_ignored + " indoor placements ignored" : "", onclick: () => selectFixture(item.key) },
				el("span", { class: "name", text: item.label }), ...badges(item), el("span", { class: "badge", text: count }));
			ul.append(li);
		}
	}
	markBrowse();
}

// ---- the browse catalogue: every placed object and every tile, lazy and collapsed ---------------------------

function browseRow(row) {
	const thumb = el("img", { class: "thumb", loading: "lazy", alt: "", src: row.thumb });
	thumb.addEventListener("error", () => { thumb.style.visibility = "hidden"; });
	const extra = row.kind === "tile" ? "sheet " + row.sheet : row.category;
	return el("li", { "data-key": row.key, class: "row-item", onclick: () => selectFixture(row.key) }, thumb,
		el("span", { class: "name2", text: row.label }), el("span", { class: "badge", text: extra }),
		el("span", { class: "badge", text: row.count + (row.kind === "tile" ? " uses" : " placed") }));
}

function renderBrowse() {
	const ul = $("browse"), q = searchText();
	ul.replaceChildren();
	if (q) {
		ul.append(el("li", { class: "group", text: state.searchBusy ? "searching..." : "search: " + state.searchRows.length + " match" + (state.searchRows.length === 1 ? "" : "es") }));
		for (const row of state.searchRows) ul.append(browseRow(row));
		markBrowse();
		return;
	}
	ul.append(el("li", { class: "group", text: "Browse everything" }));
	for (const g of state.browse) {
		const open = state.browseOpen.has(g.id);
		ul.append(el("li", { class: "group fold", "data-group": g.id, onclick: () => toggleBrowse(g.id) }, el("span", { class: "twisty", text: open ? "v" : ">" }), el("span", { class: "name2", text: g.label }), el("span", { class: "badge", text: String(g.count) })));
		if (open) {
			const rows = state.browseRows.get(g.id);
			if (!rows) { ul.append(el("li", { class: "note", text: "loading..." })); continue; }
			let sheet = null;
			for (const row of rows) {
				if (row.kind === "tile" && row.sheet !== sheet) { sheet = row.sheet; ul.append(el("li", { class: "sheet", text: "sheet " + sheet })); }
				ul.append(browseRow(row));
			}
		}
	}
	markBrowse();
}

// the open fixture and the ones with a draft light show in whichever list holds them (a class flip, no rebuild)
function markBrowse() {
	for (const node of document.querySelectorAll("#browse li[data-key], #queue li[data-key]")) {
		const key = node.getAttribute("data-key");
		node.classList.toggle("active", key === state.key);
		const d = draftOf(key);
		node.classList.toggle("has-draft", !!(d && d.lights && d.lights.length));
	}
}

async function toggleBrowse(id) {
	if (state.browseOpen.has(id)) state.browseOpen.delete(id); else state.browseOpen.add(id);
	renderBrowse();
	if (state.browseOpen.has(id) && !state.browseRows.has(id)) {
		state.browseRows.set(id, (await api("/api/browse/" + id)).rows);
		renderBrowse();
	}
}

let searchTimer = 0;
function onSearch() {
	renderQueue();
	clearTimeout(searchTimer);
	if (!searchText()) { renderBrowse(); return; }
	state.searchBusy = true; renderBrowse();
	searchTimer = setTimeout(async () => {
		const q = searchText();
		const res = await api("/api/search?q=" + encodeURIComponent(q));
		if (q !== searchText()) return;
		state.searchRows = res.rows; state.searchBusy = false; renderBrowse();
	}, 200);
}

async function selectFixture(key, want) {
	const previous = { key: state.key, occ: state.occ, lightIndex: state.lightIndex, frameSel: state.frameSel };
	state.key = key;
	state.occ = 0;
	state.lightIndex = 0;
	state.frameSel = null;
	renderQueue();
	setStatus("loading " + key + "...");
	let detail;
	try { detail = await api("/api/fixture/" + key); }
	catch (error) {
		if (key !== state.key) return;       // a later pick owns the page now
		// back to the fixture that was open: its detail is still loaded, so the editor stays usable and no edit is lost
		Object.assign(state, { key: previous.key, occ: previous.occ, lightIndex: previous.lightIndex, frameSel: previous.frameSel });
		renderQueue(); refreshStatus();
		log("Could not load " + key + ": " + error.message);
		setStatus("could not load " + key + (previous.key ? " (still on " + previous.key + ")" : " (editing is off)"), "error");
		return;
	}
	if (key !== state.key) return;          // a later pick won the race: drop this reply
	try { localStorage.setItem(LAST_FIXTURE_KEY, key); } catch (e) { /* storage may be blocked */ }
	state.detail = detail;
	if (want) {
		// open the very placement that was picked, even when it is past the listed ones
		const isObject = state.detail.kind === "object";
		const index = state.detail.occurrences.findIndex((o) => o.map === want.map && (isObject ? o.x === want.x && o.y === want.y : o.cells.some((c) => c[0] === want.x && c[1] === want.y)));
		if (index >= 0) state.occ = index;
		else state.detail.occurrences.unshift(isObject ? { map: want.map, x: want.x, y: want.y, virtual: false } : { map: want.map, x0: want.x, y0: want.y, x1: want.x, y1: want.y, cells: [[want.x, want.y, want.id]], full: true });
	}
	const select = $("occurrence");
	select.replaceChildren(...state.detail.occurrences.map((o, i) => {
		const label = state.detail.kind === "object"
			? o.map + " (" + o.x + ", " + o.y + ")" + (o.virtual ? " - test spot" : "") + (o.indoor ? " - indoor" : "")
			: o.map + " (" + o.x0 + ", " + o.y0 + ")" + (o.full ? "" : " - partial") + (o.indoor ? " - indoor" : "");
		return el("option", { value: String(i), text: label });
	}));
	if (!state.detail.occurrences.length) select.replaceChildren(el("option", { text: "no placements" }));
	select.value = String(state.occ);
	refreshStatus();
	await loadArea();
}

async function loadArea() {
	const o = occurrence();
	if (!o) { state.area = null; drawEditor(); buildControls(); return; }
	const x = state.detail.kind === "object" ? o.x : Math.round((o.x0 + o.x1) / 2);
	const y = state.detail.kind === "object" ? o.y : Math.round((o.y0 + o.y1) / 2);
	// a tall object's pool sits several tiles below its anchor: centre the region a little south of it
	const centreY = y + 1;
	// the region is cached per placement and size: switching back to one is instant (a fetch is ~1 MB of PNG)
	const cacheKey = [o.map, x, centreY, $("radius").value].join("|");
	let cached = state.areaCache.get(cacheKey);
	if (!cached) {
		const area = await api("/api/area", { map: o.map, x, y: centreY, radius: Number($("radius").value) });
		cached = { area, ground: await loadImage(area.ground) };
		state.areaCache.set(cacheKey, cached);
		if (state.areaCache.size > AREA_CACHE_MAX) state.areaCache.delete(state.areaCache.keys().next().value);
	}
	state.area = cached.area;
	state.groundImage = cached.ground;
	state.worldKey = "";
	for (const d of Object.keys(state.area.frames)) getImage(Number(d));
	if (state.key.startsWith("cluster:")) await loadStrays();
	fitView();
	buildControls();
	drawEditor();
	scheduleGame(true);
}

async function loadStrays() {
	const tile = anchorTile();
	state.strays = [];
	if (!tile) return;
	if (state.key.startsWith("cluster:")) state.strays = (await api("/api/strays", { letter: state.detail.key.split(":")[1], anchor: tile })).strays;
}

function loadImage(src) {
	return new Promise((resolve) => { const img = new Image(); img.onload = () => resolve(img); img.onerror = () => resolve(null); img.src = src; });
}

function getImage(d) {
	if (state.images.has(d)) return state.images.get(d);
	const img = new Image();
	state.images.set(d, img);
	img.onload = () => { state.worldKey = ""; drawEditor(); scheduleGame(true); };
	img.onerror = () => { state.images.set(d, null); };
	img.src = "/api/frame/" + d + ".png";
	return img;
}

// ---- the editor canvas --------------------------------------------------------------------------------

const editor = $("editor"), ectx = editor.getContext("2d");

function resizeEditor() {
	editor.width = editor.clientWidth;
	editor.height = editor.clientHeight;
	drawEditor();
}

function fitView() {
	const a = state.area;
	if (!a) return;
	const w = a.w * TILE, h = a.h * TILE;
	const margin = 56;
	state.zoom = clamp(Math.min((editor.width - 20) / w, (editor.height - margin - 20) / h), ZOOM_MIN, DEFAULT_ZOOM_MAX);
	state.panX = (editor.width - w * state.zoom) / 2;
	state.panY = margin + (editor.height - margin - h * state.zoom) / 2;
}

const toScreen = (px, py) => [px * state.zoom + state.panX, py * state.zoom + state.panY];
const toRegion = (sx, sy) => [(sx - state.panX) / state.zoom, (sy - state.panY) / state.zoom];

// The objects to draw: the real placements, plus the open fixture's test object when it has no real one here.
function objectsToDraw() {
	const a = state.area;
	const list = a.objects.slice();
	const o = occurrence();
	if (o && o.virtual && state.detail.kind === "object") {
		list.push({ d: state.detail.display_id, x: o.x, y: o.y, virtual: true });
		list.sort((p, q) => p.y - q.y || p.x - q.x);
	}
	return list;
}

function animationFrame(d) {
	const anim = state.area.animations[String(d)];
	if (!anim) return 0;
	if (state.frameSel != null && state.detail.kind === "object" && d === state.detail.display_id) return state.frameSel;
	if ($("play").checked) return Math.floor(state.clock * anim.fps) % anim.frame_count;
	return 0;
}

// Ground + objects onto any 2D context, in region pixels.
const alphaCache = new Map();
function alphaAt(img, x, y) {
	let mask = alphaCache.get(img);
	if (!mask) {
		const c = document.createElement("canvas");
		c.width = img.naturalWidth; c.height = img.naturalHeight;
		const cx = c.getContext("2d", { willReadFrequently: true });
		cx.drawImage(img, 0, 0);
		mask = { data: cx.getImageData(0, 0, c.width, c.height).data, w: c.width };
		alphaCache.set(img, mask);
	}
	return mask.data[(y * mask.w + x) * 4 + 3];
}

// region px -> what is there: the topmost object sprite with a visible pixel under it, else the ground tile
function pickAt(px, py) {
	const a = state.area;
	if (!a) return null;
	const list = objectsToDraw();
	for (let i = list.length - 1; i >= 0; i--) {
		const o = list[i];
		if (o.virtual) continue;
		const id = o.d + animationFrame(o.d), meta = a.frames[String(id)], img = getImage(id);
		if (!meta || !img || !img.complete || !img.naturalWidth) continue;
		const lx = Math.floor(px - ((o.x - a.x0) * TILE + meta.pivot_x)), ly = Math.floor(py - ((o.y - a.y0) * TILE + meta.pivot_y));
		if (lx >= 0 && ly >= 0 && lx < meta.w && ly < meta.h && alphaAt(img, lx, ly) > 16) return { kind: "object", d: o.d, x: o.x, y: o.y, map: a.map };
	}
	const cx = Math.floor(px / TILE), cy = Math.floor(py / TILE);
	if (cx < 0 || cy < 0 || cx >= a.w || cy >= a.h) return null;
	const id = a.cells[cy * a.w + cx];
	return id > 0 ? { kind: "tile", id, x: a.x0 + cx, y: a.y0 + cy, map: a.map } : null;
}

async function pickAndOpen(px, py) {
	const hit = pickAt(px, py);
	if (!hit) { setStatus("nothing to pick there"); return; }
	setPick(false);
	await selectFixture(hit.kind === "object" ? "object:" + hit.d : "tile:" + hit.id, hit);
}

function setPick(on) {
	state.pick = on;
	$("btn-pick").setAttribute("aria-pressed", on ? "true" : "false");
	editor.style.cursor = on ? "help" : "crosshair";
}

function paintWorld(ctx) {
	const a = state.area;
	ctx.imageSmoothingEnabled = false;
	if (state.groundImage) ctx.drawImage(state.groundImage, 0, 0);
	for (const obj of objectsToDraw()) {
		const frame = animationFrame(obj.d);
		const id = obj.d + frame;
		const meta = a.frames[String(id)], img = getImage(id);
		if (!meta || !img || !img.complete || !img.naturalWidth) continue;
		ctx.drawImage(img, (obj.x - a.x0) * TILE + meta.pivot_x, (obj.y - a.y0) * TILE + meta.pivot_y);
	}
}

function drawEditor() {
	const c = ectx;
	c.setTransform(1, 0, 0, 1, 0, 0);
	c.fillStyle = "#080b0d";
	c.fillRect(0, 0, editor.width, editor.height);
	const a = state.area;
	if (!a) {
		c.fillStyle = "#8a98a3"; c.font = "14px system-ui"; c.fillText("No placement to show for this fixture.", 20, 90);
		return;
	}
	c.setTransform(state.zoom, 0, 0, state.zoom, state.panX, state.panY);
	paintWorld(c);
	c.setTransform(1, 0, 0, 1, 0, 0);
	drawFixtureMarks(c);
	drawGizmo(c);
	$("hint").textContent = hintText();
}

function hintText() {
	const lights = currentLights();
	if (!lights.length) return "Click the art where the flame is to place the first light. Right-drag or middle-drag pans, the wheel zooms, F fits.";
	return "Click = flame point. Drag the blue diamond = pool centre; drag the rim handles = pool size (Shift = keep 2:1). Wheel zooms, right-drag pans, F fits.";
}

function drawFixtureMarks(c) {
	const o = occurrence(), a = state.area;
	if (!o) return;
	c.lineWidth = 1;
	if (state.detail.kind !== "object") {
		const tile = anchorTile();
		for (const [cx, cy, id] of o.cells) {
			const [sx, sy] = toScreen((cx - a.x0) * TILE, (cy - a.y0) * TILE);
			c.strokeStyle = id === tile ? "#ff9a3c" : "rgba(215,169,75,0.7)";
			c.setLineDash(id === tile ? [] : [4, 3]);
			c.strokeRect(sx + 0.5, sy + 0.5, TILE * state.zoom - 1, TILE * state.zoom - 1);
		}
		c.setLineDash([]);
	} else {
		const meta = frameMeta(state.frameSel == null ? 0 : state.frameSel);
		const og = origin();
		if (meta && og) {
			const [sx, sy] = toScreen(og.x, og.y);
			c.strokeStyle = "rgba(215,169,75,0.6)";
			c.setLineDash([4, 3]);
			c.strokeRect(sx + 0.5, sy + 0.5, meta.w * state.zoom, meta.h * state.zoom);
			c.setLineDash([]);
		}
	}
}

// The gizmo geometry for the open light at the open frame, all in region px.
function gizmoOf(light, og) {
	const e = effective(light, state.frameSel);
	const cx = og.x + e.ambient_x, cy = og.y + e.ambient_y;
	const rx = e.ambient_x_width * TILE, ry = e.ambient_y_height * TILE;
	return { e, fx: og.x + e.x, fy: og.y + e.y, cx, cy, rx, ry };
}

function groundPoint(g, angleDeg, radius) {
	const t = angleDeg * Math.PI / 180;
	return [g.cx + Math.cos(t) * radius, g.cy + Math.sin(t) * radius * (g.ry / g.rx)];
}

function handleList(light, og) {
	const g = gizmoOf(light, og), e = g.e;
	const list = [];
	list.push({ id: "rimx", x: g.cx + g.rx, y: g.cy });
	list.push({ id: "rimy", x: g.cx, y: g.cy + g.ry });
	if (e.cone_degrees != null && e.cone_degrees < 360) {
		const facing = e.cone_facing_degrees == null ? 90 : e.cone_facing_degrees;
		const [fx, fy] = groundPoint(g, facing, g.rx * 0.7);
		list.push({ id: "cone_facing", x: fx, y: fy });
		for (const sign of [-1, 1]) {
			const [px, py] = groundPoint(g, facing + sign * e.cone_degrees / 2, g.rx * 0.9);
			list.push({ id: "cone_edge", x: px, y: py });
		}
	}
	const halo = e.halo_radius > 0 ? e.halo_radius : DEFAULT_HALO_PX;
	list.push({ id: "halo", x: g.fx + halo, y: g.fy });
	if (state.detail.kind !== "object") {
		const row = light.depth_row != null ? light.depth_row : defaultDepthRow(e);
		list.push({ id: "depth", x: og.x - TILE * 0.5, y: og.y + row * TILE });
	}
	list.push({ id: "pool", x: g.cx, y: g.cy });
	list.push({ id: "flame", x: g.fx, y: g.fy });
	return list;
}

function drawGizmo(c) {
	const og = origin();
	const lights = currentLights();
	if (!og) return;
	lights.forEach((light, index) => {
		const active = index === state.lightIndex;
		const g = gizmoOf(light, og);
		const z = state.zoom;
		const [fx, fy] = toScreen(g.fx, g.fy), [cx, cy] = toScreen(g.cx, g.cy);
		c.globalAlpha = active ? 1 : 0.45;
		// the pool's ellipse (the field) and the beam's ellipse inside it
		c.lineWidth = 1.5;
		c.strokeStyle = "#4fb4ff";
		c.beginPath(); c.ellipse(cx, cy, g.rx * z, g.ry * z, 0, 0, Math.PI * 2); c.stroke();
		if (g.e.pool_rim !== false) {
			c.setLineDash([3, 3]); c.strokeStyle = "rgba(79,180,255,0.6)";
			c.beginPath(); c.ellipse(cx, cy, g.rx * z * 0.43, g.ry * z * 0.43, 0, 0, Math.PI * 2); c.stroke();
			c.setLineDash([]);
		}
		if (g.e.cone_degrees != null && g.e.cone_degrees < 360) {
			const facing = g.e.cone_facing_degrees == null ? 90 : g.e.cone_facing_degrees;
			c.strokeStyle = "#7be08f"; c.fillStyle = "rgba(123,224,143,0.12)";
			c.beginPath(); c.moveTo(cx, cy);
			for (let k = 0; k <= 24; k++) {
				const [px, py] = groundPoint(g, facing - g.e.cone_degrees / 2 + g.e.cone_degrees * k / 24, g.rx * 0.9);
				const [sx, sy] = toScreen(px, py); c.lineTo(sx, sy);
			}
			c.closePath(); c.fill(); c.stroke();
		}
		// the dashed line between the flame and the pool centre: the height the client derives
		c.setLineDash([5, 4]); c.strokeStyle = "#ffd28a";
		c.beginPath(); c.moveTo(fx, fy); c.lineTo(cx, cy); c.stroke(); c.setLineDash([]);
		const halo = (g.e.halo_radius > 0 ? g.e.halo_radius : DEFAULT_HALO_PX) * z;
		c.strokeStyle = "rgba(255,154,60,0.35)";
		c.beginPath(); c.arc(fx, fy, halo, 0, Math.PI * 2); c.stroke();
		if (state.detail.kind !== "object") drawDepthLine(c, light, og, g.e, active);
		c.globalAlpha = 1;
		c.fillStyle = "#4fb4ff"; c.beginPath(); c.moveTo(cx, cy - 7); c.lineTo(cx + 7, cy); c.lineTo(cx, cy + 7); c.lineTo(cx - 7, cy); c.closePath(); c.fill();
		c.fillStyle = "#ff9a3c"; c.strokeStyle = "#fff"; c.lineWidth = 2;
		c.beginPath(); c.arc(fx, fy, 6, 0, Math.PI * 2); c.fill(); c.stroke();
		c.fillStyle = "#fff"; c.font = "11px system-ui"; c.fillText(String(index + 1), fx + 9, fy - 7);
		if (active) {
			for (const h of handleList(light, og)) {
				if (h.id === "flame" || h.id === "pool") continue;
				const [sx, sy] = toScreen(h.x, h.y);
				c.fillStyle = h.id === "depth" ? "#e8d27a" : h.id.startsWith("cone") ? "#7be08f" : h.id === "halo" ? "#ff9a3c" : "#4fb4ff";
				c.fillRect(sx - 4, sy - 4, 8, 8);
			}
		}
	});
}

function drawDepthLine(c, light, og, e, active) {
	const a = state.area;
	const authored = light.depth_row != null;
	const row = authored ? light.depth_row : defaultDepthRow(e);
	const [sx, sy] = toScreen(0, og.y + row * TILE);
	c.strokeStyle = "#e8d27a";
	c.setLineDash(authored ? [] : [8, 5]);
	c.lineWidth = authored ? 2 : 1;
	c.beginPath(); c.moveTo(sx, sy); c.lineTo(sx + a.w * TILE * state.zoom, sy); c.stroke();
	c.setLineDash([]);
	if (active) {
		c.fillStyle = "#e8d27a"; c.font = "11px system-ui";
		c.fillText("depth row " + row + (authored ? "" : " (client default)") + " - a sprite south of this line stands in front", sx + 8, sy - 4);
	}
}

// ---- editor input -------------------------------------------------------------------------------------

function pointerRegion(ev) {
	const rect = editor.getBoundingClientRect();
	return [ev.clientX - rect.left, ev.clientY - rect.top];
}

function hitHandle(sx, sy) {
	const og = origin(), light = currentLights()[state.lightIndex];
	if (!og || !light) return null;
	for (const h of handleList(light, og)) {
		const [hx, hy] = toScreen(h.x, h.y);
		if (Math.hypot(hx - sx, hy - sy) <= HANDLE_RADIUS_PX) return h.id;
	}
	return null;
}

editor.addEventListener("contextmenu", (ev) => ev.preventDefault());
editor.addEventListener("mousedown", (ev) => {
	const [sx, sy] = pointerRegion(ev);
	if (ev.button === 1 || ev.button === 2) { state.drag = { mode: "pan", sx, sy, panX: state.panX, panY: state.panY }; ev.preventDefault(); return; }
	if (ev.button !== 0 || !state.area) return;
	if (state.pick || ev.altKey) { const [px, py] = toRegion(sx, sy); pickAndOpen(px, py); return; }
	const handle = hitHandle(sx, sy);
	if (handle) { beginGesture(); state.drag = { mode: handle }; return; }
	// a click on the art designates the flame point (and makes the first light when there is none)
	const og = origin();
	if (!og) return;
	if (!currentLights().length) {
		const [px, py] = toRegion(sx, sy);
		recordEdit();
		const d = ensureDraft();
		d.lights = [defaultLight(Math.round(px - og.x), Math.round(py - og.y))];
		state.lightIndex = 0;
		buildControls();
		afterEdit();
		return;
	}
	beginGesture();
	state.drag = { mode: "flame" };
	dragTo(ev);
});
window.addEventListener("mouseup", () => { state.drag = null; endGesture(); });
window.addEventListener("pointerup", endGesture);
window.addEventListener("mousemove", (ev) => { if (state.drag) dragTo(ev); });
editor.addEventListener("wheel", (ev) => {
	ev.preventDefault();
	const [sx, sy] = pointerRegion(ev);
	const [px, py] = toRegion(sx, sy);
	state.zoom = clamp(state.zoom * (ev.deltaY < 0 ? ZOOM_STEP : 1 / ZOOM_STEP), ZOOM_MIN, DEFAULT_ZOOM_MAX * 2);
	state.panX = sx - px * state.zoom; state.panY = sy - py * state.zoom;
	drawEditor();
}, { passive: false });

function dragTo(ev) {
	const drag = state.drag;
	const [sx, sy] = pointerRegion(ev);
	if (drag.mode === "pan") { state.panX = drag.panX + sx - drag.sx; state.panY = drag.panY + sy - drag.sy; drawEditor(); return; }
	const og = origin(), light = currentLights()[state.lightIndex];
	if (!og || !light) return;
	const [px, py] = toRegion(sx, sy);
	const e = effective(light, state.frameSel);
	const cx = og.x + e.ambient_x, cy = og.y + e.ambient_y;
	const width = (v) => Math.max(MIN_POOL_TILES, round(v, 0.05));
	switch (drag.mode) {
		case "flame": setKey("x", Math.round(px - og.x)); setKey("y", Math.round(py - og.y)); break;
		case "pool": setKey("ambient_x", Math.round(px - og.x)); setKey("ambient_y", Math.round(py - og.y)); break;
		case "rimx": {
			const w = width(Math.abs(px - cx) / TILE);
			setKey("ambient_x_width", w);
			if (ev.shiftKey) setKey("ambient_y_height", width(w * ISO_RATIO));
			break;
		}
		case "rimy": {
			const h = width(Math.abs(py - cy) / TILE);
			setKey("ambient_y_height", h);
			if (ev.shiftKey) setKey("ambient_x_width", width(h / ISO_RATIO));
			break;
		}
		case "halo": setKey("halo_radius", Math.max(1, Math.round(Math.hypot(px - (og.x + e.x), py - (og.y + e.y))))); break;
		case "cone_facing": {
			const ang = Math.atan2((py - cy) * (e.ambient_x_width / e.ambient_y_height), px - cx) * 180 / Math.PI;
			setKey("cone_facing_degrees", Math.round(ang));
			break;
		}
		case "cone_edge": {
			const facing = e.cone_facing_degrees == null ? 90 : e.cone_facing_degrees;
			const ang = Math.atan2((py - cy) * (e.ambient_x_width / e.ambient_y_height), px - cx) * 180 / Math.PI;
			let off = Math.abs(((ang - facing + 540) % 360) - 180);
			setKey("cone_degrees", clamp(Math.round(off * 2), 1, 359));
			break;
		}
		case "depth": setKey("depth_row", clamp(Math.round((py - og.y) / TILE), -4, 24)); break;
	}
}

const TEXT_INPUT_TYPES = new Set(["text", "number", "search", "email", "url", "password", "tel"]);
window.addEventListener("keydown", (ev) => {
	const k = ev.key.toLowerCase(), mod = ev.ctrlKey || ev.metaKey, target = ev.target;
	if (mod && k === "s") { ev.preventDefault(); saveAll(); return; }
	// never steal Ctrl+Z from a text field: it keeps its own undo
	if (target.tagName === "TEXTAREA" || (target.tagName === "INPUT" && TEXT_INPUT_TYPES.has(target.type))) return;
	if (mod && k === "z" && !ev.shiftKey) { ev.preventDefault(); undo(); }
	else if (mod && (k === "y" || (k === "z" && ev.shiftKey))) { ev.preventDefault(); redo(); }
	else if (!mod && k === "f" && target.tagName !== "SELECT") { fitView(); drawEditor(); }
});

// ---- controls -----------------------------------------------------------------------------------------

let syncers = [];

function effectiveNow() {
	const light = currentLights()[state.lightIndex];
	return light ? effective(light, state.frameSel) : null;
}

function hasKeyNow(name) {
	const light = currentLights()[state.lightIndex];
	if (!light) return false;
	if (state.frameSel != null && FRAME_KEYS.has(name)) { const o = frameOverride(light, state.frameSel); return !!(o && name in o); }
	return name in light;
}

function numberRow(def) {
	const slider = el("input", { type: "range", min: def.min, max: def.max, step: def.step });
	const box = el("input", { type: "number", step: def.step });
	const reset = el("button", { class: "reset", title: def.optional ? "Remove this key: the client's default applies" : "Remove this frame's override", text: "x" });
	const row = el("div", { class: "row" }, el("label", { text: def.label, title: def.hint || "" }), slider, box, reset);
	const read = () => {
		const e = effectiveNow();
		if (!e) return def.def;
		if (e[def.key] != null) return e[def.key];
		return def.follow && e[def.follow] != null ? e[def.follow] : def.def;
	};
	const write = (v) => {
		if (Number.isNaN(v)) return;
		v = INT_KEYS.has(def.key) ? Math.round(v) : round(clamp(v, def.min, def.max === Infinity ? v : def.max), def.step / 2);
		setKey(def.key, v);
	};
	slider.addEventListener("pointerdown", beginGesture);
	slider.addEventListener("change", endGesture);
	slider.addEventListener("input", () => write(parseFloat(slider.value)));
	box.addEventListener("change", () => write(parseFloat(box.value)));
	reset.addEventListener("click", () => setKey(def.key, null));
	syncers.push(() => {
		const v = read();
		if (document.activeElement !== slider) slider.value = v;
		if (document.activeElement !== box) box.value = Number.isInteger(v) ? v : +v.toFixed(3);
		const keyed = hasKeyNow(def.key);
		const removable = def.optional ? keyed : (state.frameSel != null && FRAME_KEYS.has(def.key) && keyed);
		row.classList.toggle("has-key", !!removable);
		row.classList.toggle("overridden", state.frameSel != null && FRAME_KEYS.has(def.key) && keyed);
	});
	const parts = [row];
	if (def.hint) parts.push(el("div", { class: "hintline", text: def.hint }));
	return parts;
}

function toggleRow(def) {
	const box = el("input", { type: "checkbox" });
	const row = el("div", { class: "row" }, el("label", { text: def.label, title: def.hint || "" }), box);
	box.addEventListener("change", () => setKey(def.key, box.checked === def.def ? null : box.checked));
	syncers.push(() => { const e = effectiveNow(); box.checked = e && e[def.key] != null ? !!e[def.key] : def.def; });
	return def.hint ? [row, el("div", { class: "hintline", text: def.hint })] : [row];
}

function colourRow(def) {
	const hex = (rgb) => "#" + rgb.map((c) => c.toString(16).padStart(2, "0")).join("");
	const input = el("input", { type: "color" });
	const reset = el("button", { class: "reset", text: "x", title: "Remove this key: the default applies" });
	const row = el("div", { class: "row" }, el("label", { text: def.label, title: def.hint || "" }), input, el("span"), reset);
	input.addEventListener("input", () => { beginGesture(); setKey(def.key, [1, 3, 5].map((i) => parseInt(input.value.slice(i, i + 2), 16))); });
	input.addEventListener("change", endGesture);
	reset.addEventListener("click", () => setKey(def.key, null));
	syncers.push(() => {
		const e = effectiveNow();
		input.value = hex(e && e[def.key] ? e[def.key] : def.def);
		row.classList.toggle("has-key", hasKeyNow(def.key));
	});
	return def.hint ? [row, el("div", { class: "hintline", text: def.hint })] : [row];
}

function buildControls() {
	syncers = [];
	const root = $("controls");
	root.replaceChildren();
	const d = state.detail;
	if (!d) return;
	const draft = draftOf(state.key);
	const parts = [];
	parts.push(el("h3", { text: d.label }));
	parts.push(el("div", { class: "note", text: d.placements + " placements" + (d.indoor_ignored ? " (+" + d.indoor_ignored + " indoor, ignored)" : "") + (occurrence() && occurrence().virtual ? " - none placed: shown on a test spot" : "") }));
	const include = el("input", { type: "checkbox" });
	include.checked = !!(draft && draft.include);
	include.addEventListener("change", () => { recordEdit(); ensureDraft().include = include.checked; markDirty(); });
	parts.push(el("div", { class: "bar inline" }, el("label", { class: "check", title: "Only fixtures ticked here are merged into the exported file; the others keep whatever the archive has" }, include, " Export this fixture"),
		el("button", { id: "btn-revert-fixture", text: "Revert", title: "Back to the game's light_emitters.json (or no light); Ctrl+Z undoes it", disabled: draft ? null : "", onclick: revertFixture })));
	if (d.kind !== "object") parts.push(...clusterControls(d, draft));
	if (d.archive_lights && !draft) parts.push(el("div", { class: "note", text: "Showing what the archive has for this fixture. Any edit makes it a draft that the export replaces it with." }));
	// light tabs
	const lights = currentLights();
	const tabs = el("div", { class: "tabs" });
	lights.forEach((_l, i) => tabs.append(el("button", { text: "Light " + (i + 1), "aria-pressed": i === state.lightIndex ? "true" : "false", onclick: () => { state.lightIndex = i; buildControls(); drawEditor(); scheduleGame(true); } })));
	tabs.append(el("button", { text: "+ light", title: "Add a light (at most " + MAX_LIGHTS + ")", disabled: currentLights().length >= MAX_LIGHTS ? "" : null, onclick: () => addLight() }));
	if (lights.length) tabs.append(el("button", { text: "remove", onclick: () => removeLight() }));
	parts.push(tabs);
	parts.push(clipboardRow());
	if (d.kind === "object" && d.frame_count > 1) parts.push(...frameStrip(d));
	if (!lights.length) { parts.push(el("div", { class: "note", text: "No light yet: click the art in the editor." })); root.replaceChildren(...parts); return; }
	const frameNote = state.frameSel != null ? " (frame " + state.frameSel + " override)" : "";
	parts.push(el("h3", { text: "Source" + frameNote }));
	parts.push(...numberRow({ key: "brightness", label: "Intensity", min: 0, max: 4, step: 0.05, def: 1, hint: "Brightness of the flame: its core and halo, and the pool unless the pool slider is used. Capped at 4." }));
	parts.push(...numberRow({ key: "x", label: "Flame x", min: -256, max: 512, step: 1, def: 0 }));
	parts.push(...numberRow({ key: "y", label: "Flame y", min: -256, max: 512, step: 1, def: 0 }));
	parts.push(...colourRow({ key: "tint", label: "Tint", def: DEFAULT_TINT, hint: "Flame and pool colour. Unset: the warm flame." }));
	parts.push(el("h3", { text: "Ground pool" + frameNote }));
	parts.push(...numberRow({ key: "pool_brightness", label: "Pool", min: 0, max: 4, step: 0.05, def: 1, follow: "brightness", optional: true, hint: "How bright the pool is on its own. Unset: follows Intensity." }));
	parts.push(...toggleRow({ key: "pool_rim", label: "Pool rim", def: true, hint: "On: a lit disc with a rim. Off: a soft gradient; it also folds the beam tier into one soft tier, so the pool reads dimmer." }));
	parts.push(...numberRow({ key: "ambient_x", label: "Centre x", min: -256, max: 512, step: 1, def: 0 }));
	parts.push(...numberRow({ key: "ambient_y", label: "Centre y", min: -256, max: 768, step: 1, def: 0 }));
	parts.push(...numberRow({ key: "ambient_x_width", label: "Width (tiles)", min: MIN_POOL_TILES, max: 24, step: 0.05, def: DEFAULT_POOL_TILES_X }));
	parts.push(...numberRow({ key: "ambient_y_height", label: "Height (tiles)", min: MIN_POOL_TILES, max: 16, step: 0.05, def: DEFAULT_POOL_TILES_Y }));
	parts.push(el("h3", { text: "Flame" }));
	parts.push(...numberRow({ key: "flicker", label: "Flicker", min: 0, max: 0.75, step: 0.01, def: 0.10, optional: true, hint: "Brightness wobble; the client caps it at 0.75." }));
	parts.push(...numberRow({ key: "flicker_sway_degrees", label: "Sway", min: 0, max: 45, step: 1, def: 0, optional: true }));
	parts.push(...numberRow({ key: "flicker_seconds", label: "Period (s)", min: 0.02, max: 3, step: 0.01, def: 0.55, optional: true }));
	parts.push(...numberRow({ key: "halo_radius", label: "Halo (px)", min: 0, max: 160, step: 1, def: 0, optional: true, hint: "0 or unset: the built-in 46 px halo." }));
	parts.push(...colourRow({ key: "halo_tint", label: "Halo tint", def: DEFAULT_TINT, hint: "Unset: follows the tint." }));
	parts.push(el("h3", { text: "Cone (only when used)" }));
	const cone = el("input", { type: "checkbox" });
	cone.addEventListener("change", () => { beginGesture(); if (cone.checked) { setKey("cone_degrees", 90); setKey("cone_facing_degrees", 90); } else { setKey("cone_degrees", null); setKey("cone_facing_degrees", null); setKey("cone_softness", null); } endGesture(); buildControls(); });
	syncers.push(() => { const e = effectiveNow(); cone.checked = !!(e && e.cone_degrees != null && e.cone_degrees < 360); });
	parts.push(el("div", { class: "row" }, el("label", { text: "Cone" }), cone));
	parts.push(...numberRow({ key: "cone_degrees", label: "Arc", min: 1, max: 360, step: 1, def: 360, optional: true }));
	parts.push(...numberRow({ key: "cone_facing_degrees", label: "Facing", min: -180, max: 360, step: 1, def: 90, optional: true, hint: "0 = right, 90 = down the screen." }));
	parts.push(...numberRow({ key: "cone_softness", label: "Softness", min: 0, max: 1, step: 0.01, def: 0.45, optional: true, hint: "0 a wash, 1 a defined beam." }));
	parts.push(el("h3", { text: "Rules" }));
	parts.push(...toggleRow({ key: "casts_shadows", label: "Casts shadows", def: true, hint: "The pool claims shadows for things standing in it." }));
	parts.push(...toggleRow({ key: "hidden_by_sprites", label: "Hidden by sprites", def: true, hint: "A sprite in front of the pool hides it." }));
	if (d.kind !== "object") {
		parts.push(...numberRow({ key: "depth_row", label: "Depth row", min: -4, max: 24, step: 1, def: 1, optional: true, hint: "Tile rows below the anchor tile where a sprite stands in front of the lamp. Unset: the first walkable row below the flame (the client default)." }));
	}
	root.replaceChildren(...parts);
	syncControls();
}

function syncControls() {
	for (const s of syncers) s();
	const revert = $("btn-revert-fixture");
	if (revert) revert.disabled = !draftOf(state.key);
	updateClipButtons();
}

function addLight() {
	if (currentLights().length >= MAX_LIGHTS) { log("A fixture holds at most " + MAX_LIGHTS + " lights."); return; }
	recordEdit();
	const d = ensureDraft();
	const base = d.lights[d.lights.length - 1];
	d.lights.push(base ? Object.assign({}, JSON.parse(JSON.stringify(base)), { x: base.x + 8, ambient_x: base.ambient_x + 8 }) : defaultLight(16, 16));
	state.lightIndex = d.lights.length - 1;
	buildControls(); afterEdit();
}

// ---- copy / paste of light settings --------------------------------------------------------------------
// Placement is tied to the art, so Copy light leaves it behind; Copy all lights keeps the whole list.
const MAX_LIGHTS = 8;                        // MAX_LIGHTS_PER_FIXTURE in light_data.py
const CLIP_KEY = "light_painter.clipboard";
const PLACEMENT_KEYS = ["x", "y", "ambient_x", "ambient_y", "cone_facing_degrees", "depth_row"];
const clone = (v) => JSON.parse(JSON.stringify(v));
let clip = { light: null, all: null, source: "" };

try { const saved = JSON.parse(localStorage.getItem(CLIP_KEY) || "null"); if (saved && typeof saved === "object") clip = Object.assign(clip, saved); } catch (e) { /* storage may be blocked */ }

function saveClip() {
	try { localStorage.setItem(CLIP_KEY, JSON.stringify(clip)); } catch (e) { /* storage may be blocked */ }
	try { if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(JSON.stringify(clip)).catch(() => {}); } catch (e) { /* optional */ }
}

function clipSource() { return clip.source.replace(":", " "); }

function settingsOf(light) {
	const out = clone(light);
	for (const k of PLACEMENT_KEYS) delete out[k];
	if (out.frames) {
		for (const f of out.frames) for (const k of PLACEMENT_KEYS) delete f[k];
		out.frames = out.frames.filter((f) => Object.keys(f).length > 1);
		if (!out.frames.length) delete out.frames;
	}
	return out;
}

function updateClipButtons() {
	const one = $("btn-paste-light"), all = $("btn-paste-all");
	if (one) { one.disabled = !clip.light; one.title = clip.light ? "Paste the copied settings onto this light, keeping its position (Ctrl+V); from " + clipSource() : "Nothing copied yet (Ctrl+C copies the selected light)"; }
	if (all) { all.disabled = !clip.all; all.title = clip.all ? "Replace this fixture's lights with the copied list (Ctrl+Shift+V); from " + clipSource() : "Nothing copied yet (Ctrl+Shift+C copies every light)"; }
}

function copyLight() {
	const light = currentLights()[state.lightIndex];
	if (!light) { log("No light to copy."); return; }
	clip.light = settingsOf(light); clip.source = state.key;
	saveClip(); updateClipButtons();
	log("Copied the settings of light " + (state.lightIndex + 1) + " from " + clipSource() + ".");
}

function copyAllLights() {
	const lights = currentLights();
	if (!lights.length) { log("No lights to copy."); return; }
	clip.all = clone(lights); clip.source = state.key;
	saveClip(); updateClipButtons();
	log("Copied " + lights.length + " light(s) from " + clipSource() + ".");
}

function pasteLight() {
	if (!clip.light || !state.detail) return;
	recordEdit();
	const d = ensureDraft();
	let target = d.lights[state.lightIndex];
	if (!target) {
		if (d.lights.length >= MAX_LIGHTS) return;
		target = defaultLight(16, 16);
		d.lights.push(target);
		state.lightIndex = d.lights.length - 1;
	}
	const placement = {};
	for (const k of PLACEMENT_KEYS) if (k in target) placement[k] = target[k];
	// frame overrides keep the target's own placement keys
	const targetFrames = target.frames || [];
	const next = Object.assign(clone(clip.light), placement);
	const frames = (next.frames || []).map((f) => Object.assign({}, f));
	// every target frame override keeps its placement keys; the clip's settings merge into them
	for (const t of targetFrames) {
		const p = { frame: t.frame };
		for (const k of PLACEMENT_KEYS) if (k in t) p[k] = t[k];
		if (Object.keys(p).length === 1) continue;
		const hit = frames.find((f) => f.frame === t.frame);
		if (hit) Object.assign(hit, p); else frames.push(p);
	}
	if (frames.length) next.frames = frames.sort((a, b) => a.frame - b.frame); else delete next.frames;
	d.lights[state.lightIndex] = next;
	state.frameSel = null;
	buildControls(); afterEdit();
	log("Pasted the settings from " + clipSource() + " onto light " + (state.lightIndex + 1) + ".");
}

function pasteAllLights() {
	if (!clip.all || !state.detail) return;
	recordEdit();
	const d = ensureDraft();
	d.lights = clone(clip.all).slice(0, MAX_LIGHTS);
	state.lightIndex = 0; state.frameSel = null;
	buildControls(); afterEdit();
	log("Pasted " + d.lights.length + " light(s) from " + clipSource() + ".");
}

function clipboardRow() {
	const hasLight = currentLights().length > 0;
	return el("div", { class: "tabs" },
		el("button", { text: "Copy light", title: "Copy the selected light's settings, not its position (Ctrl+C)", disabled: hasLight ? null : "", onclick: copyLight }),
		el("button", { id: "btn-paste-light", text: "Paste light", onclick: pasteLight }),
		el("button", { text: "Copy all", title: "Copy every light of this fixture, positions included (Ctrl+Shift+C)", disabled: hasLight ? null : "", onclick: copyAllLights }),
		el("button", { id: "btn-paste-all", text: "Paste all", onclick: pasteAllLights }));
}

window.addEventListener("keydown", (ev) => {
	const mod = ev.ctrlKey || ev.metaKey, k = ev.key.toLowerCase(), t = ev.target;
	if (!mod || ev.altKey || (k !== "c" && k !== "v")) return;
	if (t.tagName === "TEXTAREA" || t.tagName === "SELECT" || (t.tagName === "INPUT" && TEXT_INPUT_TYPES.has(t.type))) return;
	if (document.querySelector(".modal") || !state.detail) return;
	if (window.getSelection && String(window.getSelection())) return;
	ev.preventDefault();
	if (k === "c") { if (ev.shiftKey) copyAllLights(); else copyLight(); }
	else if (ev.shiftKey) pasteAllLights();
	else pasteLight();
});

function removeLight() {
	recordEdit();
	const d = ensureDraft();
	d.lights.splice(state.lightIndex, 1);
	state.lightIndex = Math.max(0, state.lightIndex - 1);
	buildControls(); afterEdit();
}

function frameStrip(d) {
	const strip = el("div", { class: "frames" });
	const light = currentLights()[state.lightIndex];
	const mk = (label, frame) => {
		const canvas = el("canvas", { width: 44, height: 32 });
		const meta = frame == null ? d.frames[String(d.display_id)] : d.frames[String(d.display_id + frame)];
		const img = getImage(d.display_id + (frame == null ? 0 : frame));
		const paint = () => {
			const c2 = canvas.getContext("2d"); c2.imageSmoothingEnabled = false;
			const s = Math.min(44 / meta.w, 32 / meta.h, 2);
			if (img && img.complete && img.naturalWidth) c2.drawImage(img, 0, 0, meta.w * s, meta.h * s);
		};
		if (img && !img.complete) img.addEventListener("load", paint); else paint();
		const overridden = light && frame != null && frameOverride(light, frame);
		return el("button", { class: overridden ? "has-override" : "", title: frame == null ? "Edit the light as written (applies to every frame without an override)" : "Edit frame " + frame + "'s override",
			"aria-pressed": state.frameSel === frame ? "true" : "false", onclick: () => { state.frameSel = frame; buildControls(); drawEditor(); scheduleGame(true); } }, canvas, label);
	};
	strip.append(mk("base", null));
	for (let i = 0; i < d.frame_count; i++) strip.append(mk(String(i), i));
	return [el("h3", { text: "Frames (" + d.frame_count + ", " + d.fps + " fps)" }), strip,
		el("div", { class: "note", text: "Pick a frame to override that frame's light; the base applies to the frames without one." })];
}

function clusterControls(d, draft) {
	const out = [];
	const select = el("select");
	for (const s of d.stats) {
		const label = s.tile_id + " - glow " + s.glow_px + "px, " + s.in_full + " in clusters, " + s.outside + " outside" + (s.tile_id === d.suggested_anchor ? " (suggested)" : "");
		select.append(el("option", { value: String(s.tile_id), text: label }));
	}
	select.value = String(anchorTile());
	select.addEventListener("change", async () => { recordEdit(); ensureDraft().anchor = Number(select.value); await loadStrays(); buildControls(); markDirty(); drawEditor(); scheduleGame(true); });
	out.push(el("div", { class: "row" }, el("label", { text: "Anchor tile", title: "The one tile that carries the light. It should hold the flame and appear only inside the cluster." }), select));
	const stat = d.stats.find((s) => s.tile_id === anchorTile());
	out.push(el("div", { class: stat && stat.outside ? "warn" : "statrow", text: stat ? "Anchor " + stat.tile_id + ": " + stat.in_full + " in a full cluster, " + stat.outside + " outside one" + (stat.per_instance > 1 ? " - REPEATS inside the cluster, so it would burn " + stat.per_instance + " times; choose another" : "") : "" }));
	const offs = (draft && draft.offs) || [];
	if (state.strays.length) {
		out.push(el("div", { class: "warn", text: state.strays.length + " stray spot(s) hold the anchor tile outside a full cluster; each would light a bare wall." }));
		out.push(el("button", { text: offs.length ? "Re-add all " + state.strays.length + " as off (" + offs.length + " now)" : "Switch all " + state.strays.length + " strays off", onclick: () => { recordEdit(); const dr = ensureDraft(); dr.offs = state.strays.map((s) => ({ map: s.map, tile_x: s.tile_x, tile_y: s.tile_y })); markDirty(); buildControls(); } }));
		if (offs.length) out.push(el("button", { text: "Clear the off spots", onclick: () => { recordEdit(); ensureDraft().offs = []; markDirty(); buildControls(); } }));
	} else {
		out.push(el("div", { class: "note", text: "No stray anchor tiles: every cell holding the anchor sits in a full cluster." }));
	}
	return out;
}

// ---- the game view ------------------------------------------------------------------------------------

const game = $("game"), gctx = game.getContext("2d");
let offscreen = null;

function scheduleGame(rebuild) {
	if (rebuild) state.worldKey = "";
	if (state.gameQueued) return;
	state.gameQueued = true;
	requestAnimationFrame(() => { state.gameQueued = false; renderGame(); });
}

// Every light that applies in the region: object lights (drafts over the archive's), and tile lights by anchor tile.
function lightsForObject(d) {
	const fx = state.store.fixtures["object:" + d];
	if (fx && fx.lights.length) return fx.lights;
	if (d === (state.detail && state.detail.display_id) && state.key === "object:" + d) return currentLights();
	const s = state.summary && state.summary.groups.flatMap((g) => g.items).find((i) => i.key === "object:" + d);
	return s && s.archive_lights ? s.archive_lights : null;
}

function gatherEmitters() {
	const a = state.area, out = [];
	const seconds = $("animate").checked ? state.clock : null;
	for (const obj of objectsToDraw()) {
		const lights = obj.d === (state.detail && state.detail.display_id) && state.detail.kind === "object" ? currentLights() : lightsForObject(obj.d);
		if (!lights) continue;
		const frame = animationFrame(obj.d);
		const meta = a.frames[String(obj.d + frame)];
		if (!meta) continue;
		const ox = (obj.x - a.x0) * TILE + meta.pivot_x, oy = (obj.y - a.y0) * TILE + meta.pivot_y;
		lights.forEach((light, i) => out.push(LightPreview.emitterFrom(effective(light, a.animations[String(obj.d)] ? frame : null), ox, oy, seconds, a.x0 * TILE, a.y0 * TILE)));
	}
	const anchors = new Map();
	for (const [key, fx] of Object.entries(state.store.fixtures)) {
		if (!key.startsWith("object:") && fx.anchor && fx.lights.length) anchors.set(fx.anchor, fx);
	}
	if (state.detail && state.detail.kind !== "object" && !state.store.fixtures[state.key]) {
		const arch = archiveLights();
		if (arch && anchorTile()) anchors.set(anchorTile(), { lights: arch, offs: [] });
	}
	if (anchors.size) {
		a.cells.forEach((id, index) => {
			const fx = anchors.get(id);
			if (!fx) return;
			const cx = a.x0 + (index % a.w), cy = a.y0 + Math.floor(index / a.w);
			if ((fx.offs || []).some((o) => o.map === a.map && o.tile_x === cx && o.tile_y === cy)) return;
			fx.lights.forEach((light, i) => out.push(LightPreview.emitterFrom(light, (cx - a.x0) * TILE, (cy - a.y0) * TILE, seconds, a.x0 * TILE, a.y0 * TILE)));
		});
	}
	return out;
}

function buildWorld() {
	const a = state.area;
	const frames = Object.keys(a.animations).map((d) => d + ":" + animationFrame(Number(d))).join(",");
	const key = a.map + a.x0 + "," + a.y0 + "," + a.w + frames + state.images.size + (occurrence() && occurrence().virtual ? "v" + occurrence().x : "");
	if (offscreen && state.worldKey === key) return offscreen;
	if (!offscreen) offscreen = document.createElement("canvas");
	offscreen.width = a.w * TILE; offscreen.height = a.h * TILE;
	paintWorld(offscreen.getContext("2d"));
	state.worldKey = key;
	return offscreen;
}

function renderGame() {
	const a = state.area;
	if (!a) { gctx.clearRect(0, 0, game.width, game.height); return; }
	const world = buildWorld();
	const night = a.dungeon ? 1 : Number($("night").value);
	if (game.width !== world.width || game.height !== world.height) { game.width = world.width; game.height = world.height; }
	LightPreview.render(gctx, world, gatherEmitters(), night);
	$("night-out").textContent = night.toFixed(2) + (a.dungeon ? " (always night here)" : LightPreview.lampsOn(night) ? "" : " (lamps off)");
}

let lastFrame = 0;
function loop(now) {
	requestAnimationFrame(loop);
	if (document.hidden || !($("animate").checked || $("play").checked)) return;
	if (now - lastFrame < GAME_FRAME_MS) return;
	lastFrame = now;
	state.clock = now / 1000;
	if ($("play").checked) drawEditor();
	scheduleGame(false);
}

// ---- save, export, check in ---------------------------------------------------------------------------

// One promise chain: each save sends the revision the previous one returned, so key repeat, Save then Export and the
// stale-page poll never refuse their own tab.
let saveChain = Promise.resolve(true);
function queueWrite(task) {
	saveChain = saveChain.then(task, task);
	return saveChain;
}
function saveAll() { return queueWrite(saveOnce); }

async function saveOnce() {
	try {
		const sent = state.editCount;
		const res = await api("/api/store", { extra_objects: state.store.extra_objects || [], fixtures: state.store.fixtures, revision: state.revision });
		state.revision = res.revision;
		if (state.editCount === sent) state.dirty = false;      // an edit made while the request flew stays unsaved
		refreshStatus(); renderQueue();
		return true;
	} catch (error) { setStatus("save failed: " + error.message, "error"); return false; }
}

function reportText(r) {
	const lines = ["replaced: " + (r.replaced.join(", ") || "-"), "added:    " + (r.added.join(", ") || "-"),
		"removed:  " + (r.removed.join(", ") || "-"), "kept:     " + r.kept + " other entr" + (r.kept === 1 ? "y" : "ies") + " untouched", r.bytes + " bytes, parsed with the client's rules"];
	if (r.written) lines.push("written:  " + r.written);
	if (r.live) lines.push("live:     " + r.live);
	if (r.warnings && r.warnings.length) lines.push("", "client warnings (" + r.warnings.length + "):", ...r.warnings.slice(0, 12));
	return lines.join("\n");
}

function runExport(write, showText) { return queueWrite(() => exportOnce(write, showText)); }

async function exportOnce(write, showText) {
	if (!(await saveOnce())) return false;
	try {
		const res = await api("/api/export", { write, text: showText, revision: state.revision });
		if (res.report.revision != null) state.revision = res.report.revision;
		log(reportText(res.report) + (res.text ? "\n\n" + res.text : ""));
		setStatus(write ? "exported" : "export previewed (nothing written)");
		return true;
	} catch (error) { log("EXPORT REFUSED: " + error.message); setStatus("export refused", "error"); return false; }
}

function checkIn() { return queueWrite(checkInOnce); }

async function checkInOnce() {
	if (!(await saveOnce())) return false;
	try {
		const res = await api("/api/check_in", { revision: state.revision });
		if (res.report.revision != null) state.revision = res.report.revision;
		log(reportText(res.report) + "\n\nNow, from a PM-run client (bridge):\n  " + res.report.bridge_steps.join("\n  "));
		setStatus("written for the client: " + res.report.live);
		return true;
	} catch (error) { log("CHECK IN REFUSED: " + error.message); setStatus("check in refused", "error"); return false; }
}

// ---- stale page notice (never a reload by itself, never a lost edit) -----------------------------------

async function pollAssets() {
	try {
		const health = await (await fetch("/api/health")).json();
		if (state.assetsStamp == null) state.assetsStamp = health.assets;
		else if (health.assets !== state.assetsStamp && $("banner").hidden) {
			const saved = !state.dirty || await saveAll();      // the drafts are safe on disk before anyone is asked to reload
			$("banner").hidden = false;
			$("banner").replaceChildren(saved ? "The tool was updated (your drafts are saved). " : "The tool was updated, but saving your drafts failed: do not reload until it saves. ",
				el("button", { text: "Reload this page", onclick: () => location.reload() }));
		}
	} catch (e) { /* the server may be restarting */ }
}

// ---- the splitter between the pinned game view and the scrolling properties -----------------------------
const SPLIT_KEY = "light_painter.game_height";
const GAME_HEIGHT_DEFAULT = 300, GAME_HEIGHT_MIN = 120, PROPS_HEIGHT_MIN = 140;
function setGameHeight(px, remember) {
	const panel = $("side-panel").getBoundingClientRect().height;
	const chrome = $("game-panel").getBoundingClientRect().height - $("game-box").getBoundingClientRect().height + $("splitter").getBoundingClientRect().height;
	const h = clamp(px, GAME_HEIGHT_MIN, Math.max(GAME_HEIGHT_MIN, panel - chrome - PROPS_HEIGHT_MIN));
	$("game-box").style.height = h + "px";
	if (remember) { try { localStorage.setItem(SPLIT_KEY, String(Math.round(h))); } catch (e) { /* storage may be blocked */ } }
}
(function initSplitter() {
	let saved = GAME_HEIGHT_DEFAULT;
	try { const v = Number(localStorage.getItem(SPLIT_KEY)); if (v > 0) saved = v; } catch (e) { /* ignore */ }
	setGameHeight(saved, false);
	const bar = $("splitter");
	let drag = null;
	bar.addEventListener("pointerdown", (ev) => { drag = { y: ev.clientY, h: $("game-box").getBoundingClientRect().height }; bar.setPointerCapture(ev.pointerId); bar.classList.add("dragging"); });
	bar.addEventListener("pointermove", (ev) => { if (drag) setGameHeight(drag.h + ev.clientY - drag.y, false); });
	const end = () => { if (drag) { drag = null; bar.classList.remove("dragging"); setGameHeight($("game-box").getBoundingClientRect().height, true); } };
	bar.addEventListener("pointerup", end); bar.addEventListener("pointercancel", end);
	bar.addEventListener("dblclick", () => setGameHeight(GAME_HEIGHT_DEFAULT, true));
	bar.addEventListener("keydown", (ev) => { const step = ev.key === "ArrowUp" ? -20 : ev.key === "ArrowDown" ? 20 : 0; if (step) { ev.preventDefault(); setGameHeight($("game-box").getBoundingClientRect().height + step, true); } });
	window.addEventListener("resize", () => setGameHeight($("game-box").getBoundingClientRect().height, false));
})();

// ---- start --------------------------------------------------------------------------------------------

$("btn-save").addEventListener("click", saveAll);
$("btn-pick").addEventListener("click", () => setPick(!state.pick));
$("search").addEventListener("input", onSearch);
game.addEventListener("click", (ev) => {
	// the game view shows the same region letterboxed: map the click back to region px
	const r = game.getBoundingClientRect(), scale = Math.min(r.width / game.width, r.height / game.height);
	const px = (ev.clientX - r.left - (r.width - game.width * scale) / 2) / scale, py = (ev.clientY - r.top - (r.height - game.height * scale) / 2) / scale;
	if (px >= 0 && py >= 0 && px < game.width && py < game.height) pickAndOpen(px, py);
});
$("btn-revert-all").addEventListener("click", revertAll);
$("btn-undo").addEventListener("click", undo);
$("btn-redo").addEventListener("click", redo);
$("btn-export").addEventListener("click", () => runExport(true, false));
$("btn-preview-export").addEventListener("click", () => runExport(false, true));
$("btn-check").addEventListener("click", checkIn);
$("btn-fit").addEventListener("click", () => { fitView(); drawEditor(); });
$("occurrence").addEventListener("change", async () => { state.occ = Number($("occurrence").value); await loadArea(); });
$("radius").addEventListener("change", loadArea);
$("night").addEventListener("input", () => scheduleGame(false));
$("animate").addEventListener("change", () => scheduleGame(false));
$("play").addEventListener("change", () => { state.frameSel = null; buildControls(); drawEditor(); scheduleGame(true); });
$("add-form").addEventListener("submit", async (ev) => {
	ev.preventDefault();
	const id = Number($("add-id").value);
	if (!id) return;
	const added = await queueWrite(async () => {
		try { state.summary = await api("/api/add_object", { display_id: id, revision: state.revision }); state.store.extra_objects = state.summary.store.extra_objects; state.revision = state.summary.store.revision; renderQueue(); $("add-id").value = ""; return true; }
		catch (error) { setStatus(error.message, "error"); return false; }
	});
	if (added) await selectFixture("object:" + id);
});
window.addEventListener("resize", () => { resizeEditor(); fitView(); drawEditor(); });
window.addEventListener("beforeunload", (ev) => { if (state.dirty) { ev.preventDefault(); ev.returnValue = ""; } });

(async function start() {
	resizeEditor();
	await loadSummary();
	let key = null;
	try { key = localStorage.getItem(LAST_FIXTURE_KEY); } catch (e) { /* ignore */ }
	const keys = state.summary.groups.flatMap((g) => g.items.map((i) => i.key));
	await selectFixture(keys.includes(key) ? key : keys[0]);
	requestAnimationFrame(loop);
	setInterval(pollAssets, 4000);
	pollAssets();
})().catch((error) => setStatus("start failed: " + error.message, "error"));
