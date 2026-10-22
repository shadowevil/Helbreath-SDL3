"use strict";
// Water tile painter (HB-0714): paint water masks one tile at a time or across a whole map area at once,
// designate collision and shore foam, see the game's water pass live, and save every change in one go.

const TILE = 32, TILE_PX = TILE * TILE;
const MIN_SCALE = 1, MAX_SCALE = 64, WHEEL_STEP = 1.2, PIXEL_GRID_SCALE = 10, MAX_BRUSH = 32;
const CIRCLE_TIGHTEN = 0.9;          // trims the corner pixels so a 3 px circle is a plus, not the 3 px square
const MAX_UNDO = 200;
const DIM_ALPHA = 150;               // tiles that cannot be painted right now are darkened by this much
const EDGE_ALPHA = 230;
const SOLID_RGB = [224, 72, 160];    // solid pixels (no foam, no swash) are tinted magenta
const FRONT_RGB = [240, 150, 40];    // in front of the water (the water carries on behind) is tinted orange
const CLASSES = ["water", "shore", "solid", "front"];
// right-click paints the partner class: water <-> shore (the old wet / dry pair), solid and front -> shore
const RIGHT_CLASS = { water: "shore", shore: "solid", solid: "shore", front: "shore" };
const CURSOR_COLOUR = { water: "#2ec4e6", shore: "#5fc77a", solid: "#e048a0", front: "#f09628" };
const WRITE_HEADERS = { "Content-Type": "application/json", "X-Water-Painter": "1" };
// the user's locked shader settings (2026-10-21), as the game uses them
const LOCKED = { strength: 3.8, speed: 0.25, scale: 2.5, sparkle: 0.45, shimmer: 0.4, flow: -0.25, foam: 0.2, reach: 0.75,
	soft: 2.0, suds: 0.0 };
// sticky edges, as in the client (water_bake.h, water_surface.cpp): room saturates at the cap, and the ripple keeps
// this far inside it (a sub-sample's 0.354 px plus a nearest texel's 0.707 px half-diagonal)
const ROOM_CAP_PX = 16.0, EDGE_CLEARANCE_PX = 1.07;

const $ = id => document.getElementById(id);
const state = {
	mode: "area", tool: "brush", shape: "square", size: 3, tolerance: 18, overlay: 0.45, hideOverlay: false,
	queuedOnly: false, view: "shader",
	queue: [], queueIds: new Set(), selected: null, detail: null,
	anchor: null, radius: 17, region: null, ground: null, groundPx: null, cellsById: new Map(),
	// per tile id: the water mask, and the shore layer (null = no layer: every non-water pixel is shore)
	masks: new Map(), saved: new Map(), shore: new Map(), savedShore: new Map(),
	// and the front layer (null = nothing stands in the water)
	front: new Map(), savedFront: new Map(),
	kinds: new Map(), blue: new Map(), dirty: new Set(), cls: "water",
	undo: [], redo: [], stroke: null, painting: 0, last: null, pan: null, spaceDown: false, cursor: null,
	loadedRadius: 17, saving: false, pendingIds: new Set(), fullRebuild: false, drawQueued: false, regionSeq: 0, selectSeq: 0,
	shaderIds: new Set(), shaderFull: false, shaderBusy: false, recentring: false, loadPending: false, lastPaint: null, editSeq: 0, strokeStart: null, strokeAxis: null,
};

// ---- helpers ---------------------------------------------------------------------------------------------
function setStatus(text, cls) { const s = $("status"); s.textContent = text; s.className = "status " + (cls || ""); }
function rowsToMask(rows) {
	const m = new Uint8Array(TILE_PX);
	rows.forEach((r, y) => { const v = parseInt(r, 16) >>> 0; for (let x = 0; x < TILE; x++) m[y * TILE + x] = (v >>> (31 - x)) & 1; });
	return m;
}
function maskToRows(m) {
	const rows = [];
	for (let y = 0; y < TILE; y++) {
		let v = 0;
		for (let x = 0; x < TILE; x++) if (m[y * TILE + x]) v |= (1 << (31 - x));
		rows.push((v >>> 0).toString(16).padStart(8, "0"));
	}
	return rows;
}
const same = (a, b) => { for (let i = 0; i < TILE_PX; i++) if (a[i] !== b[i]) return false; return true; };
function loadImage(src) { return new Promise((ok, bad) => { const i = new Image(); i.onload = () => ok(i); i.onerror = bad; i.src = src; }); }
async function api(path, body) {
	const res = await fetch(path, body === undefined ? {} : { method: "POST", headers: WRITE_HEADERS, body: JSON.stringify(body) });
	const json = await res.json();
	if (!res.ok) throw new Error(json.error || res.status);
	return json;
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
const sameLayer = (a, b) => (a === null || b === null) ? a === b : same(a, b);
function normLayer(m, s) {
	// a layer with no solid pixel means the same as no layer, so it is stored, compared and saved as null
	if (!s) return null;
	for (let i = 0; i < TILE_PX; i++) if (!m[i] && !s[i]) return s;
	return null;
}
function normFront(m, f) {
	// a front layer with no front pixel (water wins) is no layer
	if (!f) return null;
	for (let i = 0; i < TILE_PX; i++) if (f[i] && !m[i]) return f;
	return null;
}
function updateDirty(id) {
	const m = state.masks.get(id), s = state.saved.get(id);
	const changed = m && s && (!same(m, s) || !sameLayer(normLayer(m, state.shore.get(id) ?? null), normLayer(s, state.savedShore.get(id) ?? null))
		|| !sameLayer(normFront(m, state.front.get(id) ?? null), normFront(s, state.savedFront.get(id) ?? null)));
	if (changed) state.dirty.add(id); else state.dirty.delete(id);
}
const copyLayer = s => s ? s.slice() : null;
function snapshot(id) {
	const m = state.masks.get(id);
	return { m: m.slice(), s: copyLayer(normLayer(m, state.shore.get(id) ?? null)), f: copyLayer(normFront(m, state.front.get(id) ?? null)) };
}
function restore(id, snap) { state.masks.set(id, snap.m.slice()); state.shore.set(id, copyLayer(snap.s)); state.front.set(id, copyLayer(snap.f ?? null)); }
const sameSnap = (a, b) => same(a.m, b.m) && sameLayer(a.s, b.s) && sameLayer(a.f, b.f);
function entryOf(snap) {
	// what is saved or sent: no "shore" key = every non-water pixel is shore, no "front" key = nothing in front
	const e = { rows: maskToRows(snap.m) };
	if (snap.s) e.shore = maskToRows(snap.s);
	if (snap.f) e.front = maskToRows(snap.f);
	return e;
}
function classOf(id, i) {
	const m = state.masks.get(id); if (!m) return null;
	if (m[i]) return "water";
	const f = state.front.get(id);
	if (f && f[i]) return "front";
	const s = state.shore.get(id);
	return !s || s[i] ? "shore" : "solid";
}
function setClass(id, i, cls) {
	// water wins over front, front over shore: a pixel's lower layers are kept clear
	const m = state.masks.get(id);
	let s = state.shore.get(id), f = state.front.get(id);
	if (cls === "front" && !f) { f = new Uint8Array(TILE_PX); state.front.set(id, f); }
	if (cls === "solid" && !s) {
		// the first solid pixel creates the layer: every other non-water pixel starts as shore
		s = new Uint8Array(TILE_PX);
		for (let k = 0; k < TILE_PX; k++) s[k] = m[k] ? 0 : 1;
		state.shore.set(id, s);
	}
	m[i] = cls === "water" ? 1 : 0;
	// under front the shore bit stays 1, so solid is always "no shore bit and no front bit"
	if (s) s[i] = cls === "shore" || cls === "front" ? 1 : 0;
	if (f) f[i] = cls === "front" ? 1 : 0;
}
function setPaintClass(cls) { state.cls = cls; pressSeg("class-seg", cls); requestDraw(); }
function refreshCounts() {
	const n = state.dirty.size;
	$("btn-save").textContent = n ? "Save all (" + n + ")" : "Save all";
	$("btn-save").disabled = !n; $("btn-discard").disabled = !n;
	renderQueue();
}

// ---- the queue -------------------------------------------------------------------------------------------
async function loadQueue() {
	const s = await api("/api/summary");
	state.queue = s.queue;
	state.queueIds = new Set(s.queue.map(q => q.id));
	renderQueue();
	markAll();  // "queued tiles only" decides what is editable, so the dimming follows the queue
	return s;
}
function renderQueue() {
	const ul = $("queue"); ul.textContent = "";
	let group = null;
	const painted = q => q.painted || state.kinds.get(q.id) === "painted";
	for (const q of state.queue) {
		if (q.group !== group) {
			group = q.group;
			const inGroup = state.queue.filter(x => x.group === group);
			const head = document.createElement("li");
			head.className = "group";
			head.textContent = (group || "other") + "  " + inGroup.filter(painted).length + " / " + inGroup.length;
			ul.appendChild(head);
		}
		const li = document.createElement("li");
		li.dataset.id = q.id;
		if (q.id === state.selected) li.classList.add("active");
		const name = document.createElement("span"); name.textContent = q.id; li.appendChild(name);
		const add = (text, cls) => { const b = document.createElement("span"); b.className = "badge " + cls; b.textContent = text; li.appendChild(b); };
		add(painted(q) ? "painted" : q.kind, painted(q) ? "painted" : "");
		if (state.dirty.has(q.id)) add("unsaved", "unsaved");
		if (q.collision === true) add("blocked", "blocked");
		if (q.collision === false) add("walk", "walk");
		if (q.no_foam === true) add("no foam", "nofoam");
		li.addEventListener("click", () => selectTile(q.id, true));
		ul.appendChild(li);
	}
}

// ---- selecting a tile and loading the area around it -----------------------------------------------------
async function selectTile(id, jump) {
	const seq = ++state.selectSeq;
	let detail;
	try { detail = await api("/api/tile/" + id); } catch (e) { setStatus("tile " + id + ": " + e.message, "error"); return; }
	if (seq !== state.selectSeq) return;
	state.selected = id; state.detail = detail;
	$("tile-title").textContent = "Tile " + id + " (" + (state.kinds.get(id) || detail.kind) + ")";
	pressSeg("collision-seg", String(detail.collision === undefined ? null : detail.collision));
	pressSeg("nofoam-seg", String(detail.no_foam === undefined ? null : detail.no_foam));
	const [blocked, total] = detail.map_blocked;
	$("collision-note").textContent = "maps today: blocked on " + blocked + " of " + total + " placements";
	$("nofoam-note").textContent = detail.table_no_foam ? "table: no foam" : "table: foam";
	const sel = $("occurrence"); sel.textContent = "";
	detail.occurrences.forEach((o, i) => { const opt = document.createElement("option"); opt.value = i; opt.textContent = o.map + " (" + o.x + ", " + o.y + ")"; sel.appendChild(opt); });
	const inView = state.cellsById.has(id);
	if (jump && !inView && detail.occurrences.length) await loadRegion(detail.occurrences[0], true);
	else { markAll(); if (state.mode === "tile") focusSelected(); }
	if (seq !== state.selectSeq) return;
	renderQueue();
	drawContextOverlay();
}
async function loadRegion(anchor, refit, keepView) {
	const seq = ++state.regionSeq;
	state.loadPending = true;
	setStatus("loading " + anchor.map + " (" + anchor.x + ", " + anchor.y + ")...");
	let r, ground, mask, room, editsAtRequest = 0;
	try {
		editsAtRequest = state.editSeq;
		r = await api("/api/region", { map: anchor.map, x: anchor.x, y: anchor.y, radius: state.radius, overrides: overridesFor(null) });
		if (seq !== state.regionSeq) return;
		[ground, mask, room] = await Promise.all([loadImage(r.ground), loadImage(r.mask), loadImage(r.room)]);
	}
	catch (e) {
		if (seq === state.regionSeq) { state.loadPending = false; setStatus("area: " + (e.message || "image failed to load"), "error"); }
		return;
	}
	if (seq !== state.regionSeq) return;
	for (const [key, t] of Object.entries(r.tile_masks)) {
		const id = Number(key);
		state.kinds.set(id, t.kind);
		state.blue.set(id, t.blue_rule);
		if (!state.masks.has(id)) {
			const layer = t.shore ? rowsToMask(t.shore) : null, before = t.front ? rowsToMask(t.front) : null;
			state.masks.set(id, rowsToMask(t.rows)); state.saved.set(id, rowsToMask(t.rows));
			state.shore.set(id, copyLayer(layer)); state.savedShore.set(id, copyLayer(layer));
			state.front.set(id, copyLayer(before)); state.savedFront.set(id, copyLayer(before));
		}
	}
	// the anchor changes only once the area is in, so a game-view refresh never pairs the new spot with the old images
	state.anchor = anchor; state.loadedRadius = state.radius;
	state.loadPending = false;
	// a stroke in progress ends with the area it was painted in; the next stroke starts in the new one
	if (state.painting) { endStroke(); state.lastPaint = state.last; state.painting = null; }
	const before = state.region;
	// the Shift+click line's start is a pixel of the area: it moves with the origin, and is lost on another map
	if (state.lastPaint && before && before.map === r.map) {
		state.lastPaint = [state.lastPaint[0] + (before.origin[0] - r.origin[0]) * TILE, state.lastPaint[1] + (before.origin[1] - r.origin[1]) * TILE];
	}
	else state.lastPaint = null;
	state.region = r; state.ground = ground;
	if (keepView && before && before.map === r.map) {
		// the same map spot stays under the same screen pixel: shift by how far the area's origin moved
		view.ox += (r.origin[0] - before.origin[0]) * TILE * view.scale;
		view.oy += (r.origin[1] - before.origin[1]) * TILE * view.scale;
		if (state.pan) {
			// a drag in progress measures from where it started: move that start by the same amount
			state.pan.ox += (r.origin[0] - before.origin[0]) * TILE * view.scale;
			state.pan.oy += (r.origin[1] - before.origin[1]) * TILE * view.scale;
		}
		clampView();
	}
	const read = document.createElement("canvas"); read.width = ground.width; read.height = ground.height;
	const rc = read.getContext("2d"); rc.drawImage(ground, 0, 0);
	state.groundPx = rc.getImageData(0, 0, ground.width, ground.height).data;
	state.cellsById = new Map();
	r.grid.forEach((row, ty) => row.forEach((cell, tx) => {
		if (!cell.id) return;
		if (!state.cellsById.has(cell.id)) state.cellsById.set(cell.id, []);
		state.cellsById.get(cell.id).push([tx, ty]);
	}));
	uploadGround(ground);
	markAll();
	if (refit) { if (state.mode === "tile") focusSelected(); else fit(); }
	uploadContext(ground, mask, room);
	drawContextOverlay();
	// edits made while this area was loading are not in its mask: their refreshes, still queued, run now
	if (state.editSeq !== editsAtRequest) state.shaderFull = true;
	if (!state.shaderBusy && (state.shaderFull || state.shaderIds.size)) runShader();
	setTimeout(maybeRecentre, 0);  // a recentre blocked while this area loaded runs now
	setStatus(anchor.map + " (" + anchor.x + ", " + anchor.y + ")" + (state.dirty.size ? "  |  " + state.dirty.size + " unsaved" : ""));
}
function overridesFor(region) {
	// every unsaved mask goes along, so the game view shows the paint before it is saved
	const out = {};
	for (const id of state.dirty) if (!region || state.cellsById.has(id)) out[id] = entryFor(id);
	return out;
}
function entryFor(id) {
	return entryOf(snapshot(id));
}

// ---- the editor view: WebGL draws the art, the layers, their outlines and both grids --------------------
// Each pixel's class lives in one byte texture; a stroke uploads only the 32x32 tiles it touched.
const editor = $("editor"), hud = $("editor-hud"), hctx = hud.getContext("2d");
const view = { scale: 2, ox: 0, oy: 0 };
function editable(id) {
	if (!id) return false;
	if (state.mode === "tile" && id !== state.selected) return false;
	return !state.queuedOnly || state.queueIds.has(id);
}
// a pixel's class as a number: 1 water, 2 shore, 3 solid, 4 front, 0 no mask, -1 outside the area
const WATER = 1, SHORE = 2, SOLID = 3, FRONT = 4;
const CLASS_STEP = 63;               // class n is stored as n * 63 in the byte texture: 0, 63 ... 252
function classAt(px, py) {
	const r = state.region; if (!r || px < 0 || py < 0) return -1;
	const tx = (px / TILE) | 0, ty = (py / TILE) | 0;
	const row = r.grid[ty]; if (!row) return -1;
	const cell = row[tx]; if (!cell) return -1;
	const m = state.masks.get(cell.id); if (!m) return 0;
	const i = (py - ty * TILE) * TILE + (px - tx * TILE);
	if (m[i]) return WATER;
	const f = state.front.get(cell.id);
	if (f && f[i]) return FRONT;
	const s = state.shore.get(cell.id);
	return !s || s[i] ? SHORE : SOLID;
}
const egl = editor.getContext("webgl", { antialias: false, alpha: false, preserveDrawingBuffer: false });
const EDITOR_FS = `
precision highp float;
uniform sampler2D u_ground, u_class, u_tiles;
uniform vec2 u_canvas, u_map, u_tiles_n, u_off;
uniform float u_scale, u_alpha, u_hide, u_pixel_grid;
const vec3 WATER_RGB = vec3(0.18, 0.77, 0.9), SOLID_RGB = vec3(${SOLID_RGB.map(v => (v / 255).toFixed(3)).join(", ")});
const vec3 FRONT_RGB = vec3(${FRONT_RGB.map(v => (v / 255).toFixed(3)).join(", ")});
const float CLASS_SCALE = ${(255 / CLASS_STEP).toFixed(4)};
const float EDGE_A = ${(EDGE_ALPHA / 255).toFixed(3)}, DIM_A = ${(DIM_ALPHA / 255).toFixed(3)};
float cls(vec2 p) {
	// -1 outside the area; a tile with no mask (0) is dry land, so it reads as shore
	if (p.x < 0.0 || p.y < 0.0 || p.x >= u_map.x || p.y >= u_map.y) return -1.0;
	float c = floor(texture2D(u_class, (p + 0.5) / u_map).r * CLASS_SCALE + 0.5);
	return c < 0.5 ? 2.0 : c;
}
bool differs(float c, float n) {
	if (n < 0.0) return false;
	// water against land, or solid / front against anything else
	return n != c && (c >= 3.0 || n >= 3.0 || (c == 1.0) != (n == 1.0));
}
void main() {
	vec2 screen = vec2(gl_FragCoord.x, u_canvas.y - gl_FragCoord.y);
	vec2 mp = (screen - u_off) / u_scale;
	if (mp.x < 0.0 || mp.y < 0.0 || mp.x >= u_map.x || mp.y >= u_map.y) { gl_FragColor = vec4(0.031, 0.043, 0.051, 1.0); return; }
	vec2 ip = floor(mp);
	vec3 col = texture2D(u_ground, (ip + 0.5) / u_map).rgb;
	float raw = floor(texture2D(u_class, (ip + 0.5) / u_map).r * CLASS_SCALE + 0.5);
	float c = raw < 0.5 ? 0.0 : raw;
	vec3 tint = vec3(0.0); float a = 0.0;
	if (u_hide < 0.5) {
		if (c == 1.0) { tint = WATER_RGB; a = u_alpha; }
		if (c == 3.0) { tint = SOLID_RGB; a = u_alpha; }
		if (c == 4.0) { tint = FRONT_RGB; a = u_alpha; }
		// the outline is drawn bright so it reads at any zoom, across tile borders too
		if ((c == 1.0 || c >= 3.0) && (differs(c, cls(ip + vec2(1.0, 0.0))) || differs(c, cls(ip - vec2(1.0, 0.0)))
			|| differs(c, cls(ip + vec2(0.0, 1.0))) || differs(c, cls(ip - vec2(0.0, 1.0))))) {
			tint = c == 1.0 ? vec3(1.0) : c == 4.0 ? vec3(1.0, 0.82, 0.55) : vec3(1.0, 0.59, 0.84); a = EDGE_A;
		}
	}
	if (texture2D(u_tiles, (floor(ip / 32.0) + 0.5) / u_tiles_n).r < 0.5) { tint *= 0.35; a = max(a * 0.6, DIM_A); }
	col = mix(col, tint, a);
	// grids, one device pixel wide on the left/top edge of each map pixel and each tile
	vec2 inPixel = (mp - ip) * u_scale;
	if (u_pixel_grid > 0.5 && (inPixel.x < 1.0 || inPixel.y < 1.0)) col = mix(col, vec3(0.0), 0.25);
	vec2 inTile = (mp - floor(mp / 32.0) * 32.0) * u_scale;
	if (inTile.x < 1.0 || inTile.y < 1.0) col = mix(col, vec3(1.0), 0.14);
	gl_FragColor = vec4(col, 1.0);
}`;
function glProgram(gl, vs, fs) {
	const make = (type, src) => {
		const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s);
		if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
		return s;
	};
	const p = gl.createProgram();
	gl.attachShader(p, make(gl.VERTEX_SHADER, vs)); gl.attachShader(p, make(gl.FRAGMENT_SHADER, fs));
	gl.linkProgram(p); gl.useProgram(p);
	gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
	gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);
	const a = gl.getAttribLocation(p, "a");
	gl.enableVertexAttribArray(a); gl.vertexAttribPointer(a, 2, gl.FLOAT, false, 0, 0);
	return p;
}
function glTexture(gl, unit, filter) {
	const tex = gl.createTexture(), f = filter || gl.NEAREST;
	gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_2D, tex);
	gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, f);
	gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, f);
	gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
	gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
	return tex;
}
const EDITOR_VS = "attribute vec2 a; void main(){ gl_Position = vec4(a, 0.0, 1.0); }";
const eprog = glProgram(egl, EDITOR_VS, EDITOR_FS);
const EU = {};
["u_ground", "u_class", "u_tiles", "u_canvas", "u_map", "u_tiles_n", "u_off", "u_scale", "u_alpha", "u_hide", "u_pixel_grid"]
	.forEach(n => EU[n] = egl.getUniformLocation(eprog, n));
const groundTex = glTexture(egl, 0), classTex = glTexture(egl, 1), tilesTex = glTexture(egl, 2);
egl.uniform1i(EU.u_ground, 0); egl.uniform1i(EU.u_class, 1); egl.uniform1i(EU.u_tiles, 2);
egl.pixelStorei(egl.UNPACK_ALIGNMENT, 1);
const tileBytes = new Uint8Array(TILE_PX);
function tileClassBytes(id) {
	const m = state.masks.get(id), s = state.shore.get(id), f = state.front.get(id);
	for (let i = 0; i < TILE_PX; i++) tileBytes[i] = (!m ? 0 : m[i] ? WATER : f && f[i] ? FRONT : !s || s[i] ? SHORE : SOLID) * CLASS_STEP;
	return tileBytes;
}
function uploadGround(ground) {
	egl.activeTexture(egl.TEXTURE0); egl.bindTexture(egl.TEXTURE_2D, groundTex);
	egl.texImage2D(egl.TEXTURE_2D, 0, egl.RGBA, egl.RGBA, egl.UNSIGNED_BYTE, ground);
}
function uploadAllClasses() {
	const r = state.region, W = state.ground.width, H = state.ground.height, all = new Uint8Array(W * H);
	r.grid.forEach((row, ty) => row.forEach((cell, tx) => {
		const b = tileClassBytes(cell.id);
		for (let y = 0; y < TILE; y++) all.set(b.subarray(y * TILE, y * TILE + TILE), (ty * TILE + y) * W + tx * TILE);
	}));
	egl.activeTexture(egl.TEXTURE1); egl.bindTexture(egl.TEXTURE_2D, classTex);
	egl.texImage2D(egl.TEXTURE_2D, 0, egl.LUMINANCE, W, H, 0, egl.LUMINANCE, egl.UNSIGNED_BYTE, all);
}
function uploadTileFlags() {
	// one texel per tile: editable or not, for the dimming
	const r = state.region, [cw, ch] = r.size, flags = new Uint8Array(cw * ch);
	r.grid.forEach((row, ty) => row.forEach((cell, tx) => { flags[ty * cw + tx] = editable(cell.id) ? 255 : 0; }));
	egl.activeTexture(egl.TEXTURE2); egl.bindTexture(egl.TEXTURE_2D, tilesTex);
	egl.texImage2D(egl.TEXTURE_2D, 0, egl.LUMINANCE, cw, ch, 0, egl.LUMINANCE, egl.UNSIGNED_BYTE, flags);
}
function markId(id) { state.pendingIds.add(id); requestDraw(); }
function markAll() { state.fullRebuild = true; requestDraw(); }
function flushLayers() {
	const r = state.region; if (!r || !state.ground) return;
	if (state.fullRebuild) { uploadTileFlags(); uploadAllClasses(); }
	else if (state.pendingIds.size) {
		egl.activeTexture(egl.TEXTURE1); egl.bindTexture(egl.TEXTURE_2D, classTex);
		for (const id of state.pendingIds) {
			const cells = state.cellsById.get(id); if (!cells) continue;
			const b = tileClassBytes(id);
			for (const [tx, ty] of cells) egl.texSubImage2D(egl.TEXTURE_2D, 0, tx * TILE, ty * TILE, TILE, TILE, egl.LUMINANCE, egl.UNSIGNED_BYTE, b);
		}
	}
	state.fullRebuild = false; state.pendingIds.clear();
}
function requestDraw() { if (!state.drawQueued) { state.drawQueued = true; requestAnimationFrame(drawEditor); } }
function resizeEditor() {
	const w = editor.clientWidth, h = editor.clientHeight;
	if (editor.width !== w || editor.height !== h) { editor.width = hud.width = w; editor.height = hud.height = h; clampView(); requestDraw(); }
}
new ResizeObserver(resizeEditor).observe(editor);
function clampView() {
	// the view stops at the loaded area's edge (an area smaller than the view is centred), so no black shows
	if (!state.ground) return;
	const W = state.ground.width * view.scale, H = state.ground.height * view.scale;
	const top = toolsInset(), room = editor.height - top;
	view.ox = W <= editor.width ? (editor.width - W) / 2 : Math.min(0, Math.max(editor.width - W, view.ox));
	// a short map is centred in the band below the bars; a tall one may scroll its top rows under them
	view.oy = H <= room ? top + (room - H) / 2 : Math.min(top, Math.max(editor.height - H, view.oy));
}
const TOOLS_GAP = 8;                 // css px between the floating toolbars and the fitted map
function toolsInset() { const t = document.querySelector(".vp-tools"); return t ? t.offsetTop + t.offsetHeight + TOOLS_GAP : 0; }
function fitRect(x, y, w, h, margin) {
	const top = toolsInset(), room = Math.max(1, editor.height - top);
	view.scale = Math.max(MIN_SCALE, Math.min(MAX_SCALE, Math.min(editor.width / (w + margin * 2), room / (h + margin * 2))));
	view.ox = (editor.width - w * view.scale) / 2 - x * view.scale;
	view.oy = top + (room - h * view.scale) / 2 - y * view.scale;
	clampView(); requestDraw();
}
function fit() { if (state.region) fitRect(0, 0, state.ground.width, state.ground.height, 4); }
function selectedCell() {
	const cells = state.cellsById.get(state.selected); if (!cells || !state.region) return null;
	const [cx, cy] = state.region.centre;
	return cells.reduce((best, c) => Math.hypot(c[0] - cx, c[1] - cy) < Math.hypot(best[0] - cx, best[1] - cy) ? c : best);
}
function focusSelected() { const c = selectedCell(); if (c) fitRect(c[0] * TILE, c[1] * TILE, TILE, TILE, 6); else fit(); }
function drawEditor() {
	state.drawQueued = false;
	hctx.setTransform(1, 0, 0, 1, 0, 0);
	hctx.clearRect(0, 0, hud.width, hud.height);
	const r = state.region;
	egl.viewport(0, 0, editor.width, editor.height);
	if (!r || !state.ground) { egl.clearColor(0.031, 0.043, 0.051, 1); egl.clear(egl.COLOR_BUFFER_BIT); return; }
	flushLayers();
	egl.useProgram(eprog);
	egl.uniform2f(EU.u_canvas, editor.width, editor.height);
	egl.uniform2f(EU.u_map, state.ground.width, state.ground.height);
	egl.uniform2f(EU.u_tiles_n, r.size[0], r.size[1]);
	egl.uniform2f(EU.u_off, view.ox, view.oy);
	egl.uniform1f(EU.u_scale, view.scale);
	egl.uniform1f(EU.u_alpha, state.overlay);
	egl.uniform1f(EU.u_hide, state.hideOverlay ? 1 : 0);
	egl.uniform1f(EU.u_pixel_grid, view.scale >= PIXEL_GRID_SCALE ? 1 : 0);
	egl.drawArrays(egl.TRIANGLE_STRIP, 0, 4);
	// the hud: unsaved and selected tile boxes, and the brush
	const s = view.scale;
	const box = (tx, ty, colour, width, dash) => {
		hctx.strokeStyle = colour; hctx.lineWidth = width; hctx.setLineDash(dash || []);
		hctx.strokeRect(Math.round(view.ox + tx * TILE * s) + 0.5, Math.round(view.oy + ty * TILE * s) + 0.5, TILE * s - 1, TILE * s - 1);
		hctx.setLineDash([]);
	};
	for (const id of state.dirty) for (const [tx, ty] of state.cellsById.get(id) || []) box(tx, ty, "#d7a94b", 1, [3, 3]);
	for (const [tx, ty] of state.cellsById.get(state.selected) || []) box(tx, ty, "#ffd36b", 2);
	if (state.cursor) {
		const [x, y] = state.cursor;
		if (state.tool !== "wand") {
			// snap previews only the pixels the dab would take
			hctx.fillStyle = CURSOR_COLOUR[state.cls]; hctx.globalAlpha = 0.35;
			for (const [px, py] of brushPixels(x, y, state.cls)) hctx.fillRect(view.ox + px * s, view.oy + py * s, Math.max(1, s), Math.max(1, s));
			hctx.globalAlpha = 1;
		}
		hctx.strokeStyle = CURSOR_COLOUR[state.cls]; hctx.lineWidth = 1;
		hctx.strokeRect(view.ox + x * s + 0.5, view.oy + y * s + 0.5, Math.max(1, s - 1), Math.max(1, s - 1));
	}
	drawContextOverlay();
}

// ---- painting --------------------------------------------------------------------------------------------
function screenPoint(e) { const b = editor.getBoundingClientRect(); return [e.clientX - b.left, e.clientY - b.top]; }
function pixelAt(e) { const [sx, sy] = screenPoint(e); return [Math.floor((sx - view.ox) / view.scale), Math.floor((sy - view.oy) / view.scale)]; }
function cellOf(px, py) {
	const r = state.region; if (!r || px < 0 || py < 0) return null;
	const tx = (px / TILE) | 0, ty = (py / TILE) | 0;
	const row = r.grid[ty]; return row && row[tx] ? { tx, ty, id: row[tx].id } : null;
}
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
	const i = (py - c.ty * TILE) * TILE + (px - c.tx * TILE);
	if (classOf(c.id, i) === cls) return;
	if (!state.stroke.has(c.id)) state.stroke.set(c.id, snapshot(c.id));
	setClass(c.id, i, cls);
	state.strokeIds.add(c.id);
}
const AXIS_LOCK_PX = 2;              // map px a Shift-drag moves before its axis is chosen
function straighten(q, shift) {
	// Shift held while dragging: the stroke runs straight along the axis it moved along first, as in Photoshop
	if (!shift) { state.strokeAxis = null; state.strokeStart = q; return q; }
	const [sx, sy] = state.strokeStart, dx = Math.abs(q[0] - sx), dy = Math.abs(q[1] - sy);
	if (!state.strokeAxis) { if (Math.max(dx, dy) < AXIS_LOCK_PX) return state.last; state.strokeAxis = dx >= dy ? "x" : "y"; }
	return state.strokeAxis === "x" ? [q[0], sy] : [sx, q[1]];
}
// snap: the brush takes only the pixels on its side of the art's edge, judged against the water around it
const SNAP_WINDOW_PX = 12;           // half-width of the square the water colour is read from
const SNAP_MIN_SAMPLES = 8;          // fewer water pixels than this nearby: no edge to snap to, paint as a plain brush
const RGB_CHANNELS = 3;              // the tolerance is per channel; colour distance sums the three
function waterColour(x, y) {
	// per-channel median of the water pixels around (x, y): a few pillar pixels still marked water do not move it
	const g = state.groundPx, W = state.ground.width, H = state.ground.height, ch = [[], [], []];
	for (let py = Math.max(0, y - SNAP_WINDOW_PX); py <= Math.min(H - 1, y + SNAP_WINDOW_PX); py++) {
		for (let px = Math.max(0, x - SNAP_WINDOW_PX); px <= Math.min(W - 1, x + SNAP_WINDOW_PX); px++) {
			if (classAt(px, py) !== WATER) continue;
			const j = (py * W + px) * 4;
			ch[0].push(g[j]); ch[1].push(g[j + 1]); ch[2].push(g[j + 2]);
		}
	}
	if (ch[0].length < SNAP_MIN_SAMPLES) return null;
	return ch.map(c => { c.sort((a, b) => a - b); return c[c.length >> 1]; });
}
function snapTakes(px, py, ref, cls) {
	// water takes the pixels that look like the water; every other class the ones that do not
	if (!ref || px < 0 || py < 0 || px >= state.ground.width || py >= state.ground.height) return true;
	const g = state.groundPx, j = (py * state.ground.width + px) * 4;
	const looksWet = Math.abs(g[j] - ref[0]) + Math.abs(g[j + 1] - ref[1]) + Math.abs(g[j + 2] - ref[2]) <= state.tolerance * RGB_CHANNELS;
	return looksWet === (cls === "water");
}
function snapRef(x, y) {
	// within a stroke the colour is read once per half window, so the dabs repainting water do not shift it
	const c = state.stroke && state.snapRef;
	if (c && Math.abs(c.x - x) <= SNAP_WINDOW_PX / 2 && Math.abs(c.y - y) <= SNAP_WINDOW_PX / 2) return c.ref;
	const ref = waterColour(x, y);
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
function wandPixel(px, py, cls) {
	// shore, solid and front are kinds of land: the wand never turns water into them
	if (cls !== "water" && classAt(px, py) === WATER) return;
	setPixel(px, py, cls);
}
function wand(x, y, cls, global) {
	// flood the contiguous pixels whose colour is within tolerance of the clicked one, over editable tiles;
	// global (Shift) takes every matching pixel in the area instead, so one click marks all the pillars
	const g = state.groundPx, W = state.ground.width, H = state.ground.height, seed = y * W + x;
	const sr = g[seed * 4], sg = g[seed * 4 + 1], sb = g[seed * 4 + 2], tol = state.tolerance * 3;
	if (global) {
		for (let j = 0; j < W * H; j++) {
			if (Math.abs(g[j * 4] - sr) + Math.abs(g[j * 4 + 1] - sg) + Math.abs(g[j * 4 + 2] - sb) <= tol) wandPixel(j % W, (j / W) | 0, cls);
		}
		return;
	}
	const seen = new Uint8Array(W * H), stack = [seed];
	seen[seed] = 1;
	while (stack.length) {
		const i = stack.pop(), cx = i % W, cy = (i / W) | 0;
		wandPixel(cx, cy, cls);
		for (const [nx, ny] of [[cx + 1, cy], [cx - 1, cy], [cx, cy + 1], [cx, cy - 1]]) {
			if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
			const j = ny * W + nx;
			if (seen[j]) continue;
			seen[j] = 1;
			const c = cellOf(nx, ny);
			if (!c || !editable(c.id)) continue;
			if (Math.abs(g[j * 4] - sr) + Math.abs(g[j * 4 + 1] - sg) + Math.abs(g[j * 4 + 2] - sb) <= tol) stack.push(j);
		}
	}
}
function beginStroke() { state.stroke = new Map(); state.strokeIds = new Set(); state.snapRef = null; }
function flushStrokeIds() { for (const id of state.strokeIds) markId(id); state.strokeIds.clear(); }
function endStroke() {
	if (!state.stroke) return;
	flushStrokeIds();
	if (state.stroke.size) {
		state.undo.push(state.stroke); if (state.undo.length > MAX_UNDO) state.undo.shift();
		state.redo = [];
		for (const id of state.stroke.keys()) updateDirty(id);
		refreshCounts(); requestShader(state.stroke.keys());
	}
	state.stroke = null;
}
function applyHistory(from, to) {
	const entry = from.pop(); if (!entry) return;
	const back = new Map();
	for (const [id, prev] of entry) {
		if (!state.masks.has(id)) continue;
		back.set(id, snapshot(id)); restore(id, prev); updateDirty(id); markId(id);
	}
	if (back.size) to.push(back);
	refreshCounts(); requestShader(back.keys());
}
function forgetHistory(id) {
	// a removed painting has no mask to step back into; drop it from every undo and redo entry
	for (const list of [state.undo, state.redo]) {
		for (const entry of list) entry.delete(id);
		for (let k = list.length - 1; k >= 0; k--) if (!list[k].size) list.splice(k, 1);
	}
}
editor.addEventListener("contextmenu", e => e.preventDefault());
editor.addEventListener("auxclick", e => e.preventDefault());
editor.addEventListener("pointerdown", e => {
	if (!state.region) return;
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
		flashKey("ctrl", "Recentre");
		// recentre the area on the clicked tile (a double-click would paint twice first)
		if (state.mode === "area" && c) loadRegion({ map: state.region.map, x: state.region.origin[0] + c.tx, y: state.region.origin[1] + c.ty }, true);
		return;
	}
	if (e.button !== 0 && e.button !== 2) return;
	const cls = e.button === 2 ? RIGHT_CLASS[state.cls] : state.cls;
	const line = e.shiftKey && state.tool !== "wand" && state.lastPaint;
	flashKey(state.tool === "wand" && e.shiftKey ? "shift" : line ? "shift-line" : e.button === 2 ? "rmb" : "lmb");
	beginStroke();
	if (state.tool === "wand") { if (c) wand(x, y, cls, e.shiftKey); endStroke(); return; }
	state.painting = cls;
	// Shift+click: a straight line from where the last stroke ended, as in Photoshop
	if (line) brushLine(state.lastPaint, [x, y], cls); else brush(x, y, cls);
	state.last = [x, y]; state.strokeStart = [x, y]; state.strokeAxis = null;
	flushStrokeIds();
});
editor.addEventListener("pointermove", e => {
	if (state.pan) {
		view.ox = state.pan.ox + (e.clientX - state.pan.sx); view.oy = state.pan.oy + (e.clientY - state.pan.sy);
		clampView(); maybeRecentre();  // the area starts following while the drag is still going
		state.pan = { sx: e.clientX, sy: e.clientY, ox: view.ox, oy: view.oy };
		requestDraw(); return;
	}
	const p = pixelAt(e);
	state.cursor = cellOf(p[0], p[1]) ? p : null;
	if (state.painting) {
		// coalesced events keep a fast stroke continuous without a redraw per event
		const events = e.getCoalescedEvents ? e.getCoalescedEvents() : [e];
		for (const ev of events.length ? events : [e]) { const q = straighten(pixelAt(ev), ev.shiftKey); brushLine(state.last, q, state.painting); state.last = q; }
		flushStrokeIds();
	}
	const c = state.cursor && cellOf(p[0], p[1]);
	$("cursor-out").textContent = c ? "tile " + c.id + " (" + (state.kinds.get(c.id) || "?") + ") px " + (p[0] - c.tx * TILE) + ", " + (p[1] - c.ty * TILE)
		+ "  map " + (state.region.origin[0] + c.tx) + ", " + (state.region.origin[1] + c.ty) : "";
	requestDraw();
});
// free panning: when the view's centre drifts this far from the loaded area's centre, the area follows it
const RECENTRE_FRACTION = 0.35;      // of the area's half-width
const RECENTRE_DELAY_MS = 250;       // after the last wheel step
function maybeRecentre() {
	const r = state.region; if (!r || state.recentring || state.loadPending || state.painting) return;
	const tx = Math.floor((editor.width / 2 - view.ox) / view.scale / TILE), ty = Math.floor((editor.height / 2 - view.oy) / view.scale / TILE);
	const reach = Math.max(1, Math.round(state.loadedRadius * RECENTRE_FRACTION));
	if (Math.abs(tx - r.centre[0]) <= reach && Math.abs(ty - r.centre[1]) <= reach) return;
	const [mw, mh] = r.map_size;
	const x = Math.max(0, Math.min(mw - 1, r.origin[0] + tx)), y = Math.max(0, Math.min(mh - 1, r.origin[1] + ty));
	if (x === state.anchor.x && y === state.anchor.y) return;
	state.recentring = true;
	loadRegion({ map: r.map, x, y }, false, true).finally(() => { state.recentring = false; maybeRecentre(); });
}
let recentreTimer = 0;
const stopPointer = () => {
	if (state.painting) { endStroke(); state.lastPaint = state.last; }
	const panned = !!state.pan;
	state.painting = null; state.pan = null; editor.classList.remove("panning");
	maybeRecentre();
};
editor.addEventListener("pointerup", stopPointer);
editor.addEventListener("pointercancel", stopPointer);
editor.addEventListener("pointerleave", () => { state.cursor = null; requestDraw(); });
editor.addEventListener("wheel", e => {
	e.preventDefault();
	const [sx, sy] = screenPoint(e);
	const next = Math.max(MIN_SCALE, Math.min(MAX_SCALE, view.scale * (e.deltaY < 0 ? WHEEL_STEP : 1 / WHEEL_STEP)));
	view.ox = sx - (sx - view.ox) * next / view.scale; view.oy = sy - (sy - view.oy) * next / view.scale;
	view.scale = next; clampView(); requestDraw(); flashKey("wheel");
	clearTimeout(recentreTimer); recentreTimer = setTimeout(maybeRecentre, RECENTRE_DELAY_MS);
}, { passive: false });

// ---- whole-tile actions on the selected tile -------------------------------------------------------------
function wholeTile(fn) {
	// fn(id, m) changes the mask in place and returns the new layers { s, f } (null = none)
	const id = state.selected; if (!state.masks.has(id) || !editable(id)) return;
	const before = snapshot(id);
	const layers = fn(id, state.masks.get(id));
	state.shore.set(id, layers.s); state.front.set(id, layers.f);
	if (sameSnap(before, snapshot(id))) return;
	state.undo.push(new Map([[id, before]])); if (state.undo.length > MAX_UNDO) state.undo.shift();
	state.redo = [];
	updateDirty(id); markId(id); refreshCounts(); requestShader([id]);
}
// land kept as it was: new water clears its layer bits, and a pixel that stops being water becomes shore
function keepLand(id, before, m) {
	const s = copyLayer(state.shore.get(id) ?? null), f = copyLayer(state.front.get(id) ?? null);
	for (let i = 0; i < TILE_PX; i++) {
		if (s) s[i] = m[i] ? 0 : (before[i] ? 1 : s[i]);
		if (f && m[i]) f[i] = 0;
	}
	return { s, f };
}
$("btn-blue").addEventListener("click", () => wholeTile((id, m) => { const before = m.slice(), b = state.blue.get(id); if (b) m.set(rowsToMask(b)); return keepLand(id, before, m); }));
const NO_LAYERS = { s: null, f: null };
$("btn-all").addEventListener("click", () => wholeTile((id, m) => { m.fill(1); return NO_LAYERS; }));
$("btn-clear").addEventListener("click", () => wholeTile((id, m) => { m.fill(0); return NO_LAYERS; }));
$("btn-invert").addEventListener("click", () => wholeTile((id, m) => {
	// water becomes shore, all land (shore, solid and front) becomes water
	const hadLayer = !!state.shore.get(id);
	for (let i = 0; i < TILE_PX; i++) m[i] ^= 1;
	if (!hadLayer) return NO_LAYERS;
	const s = new Uint8Array(TILE_PX); for (let i = 0; i < TILE_PX; i++) s[i] = m[i] ? 0 : 1;
	return { s, f: null };
}));
// shore vs solid is about the land; what stands in front of the water stays
$("btn-land-shore").addEventListener("click", () => wholeTile(id => ({ s: null, f: copyLayer(state.front.get(id) ?? null) })));
$("btn-land-solid").addEventListener("click", () => wholeTile(id => {
	const f = copyLayer(state.front.get(id) ?? null), s = new Uint8Array(TILE_PX);
	if (f) for (let i = 0; i < TILE_PX; i++) s[i] = f[i];  // a front pixel keeps its shore bit, as setClass does
	return { s, f };
}));
$("btn-revert").addEventListener("click", () => wholeTile((id, m) => {
	m.set(state.saved.get(id));
	return { s: copyLayer(state.savedShore.get(id) ?? null), f: copyLayer(state.savedFront.get(id) ?? null) };
}));
// ---- Auto objects: the object finder's front layer, applied as one undoable change -----------------------
async function autoObjects(ids) {
	if (state.autoBusy) return;
	state.autoBusy = true;
	setStatus("finding what stands in the water...");
	let res;
	try { res = await api("/api/auto", { ids, overrides: overridesFor(null) }); }
	catch (e) { setStatus("auto objects: " + e.message, "error"); return; }
	finally { state.autoBusy = false; }
	const entry = new Map(), changed = [];
	let found = 0;
	for (const [key, t] of Object.entries(res.tiles)) {
		const id = Number(key);
		if (!state.masks.has(id)) {
			// a painted tile outside this area: start from its painting as it stands
			const layer = rows => rows ? rowsToMask(rows) : null;
			state.masks.set(id, rowsToMask(t.rows)); state.saved.set(id, rowsToMask(t.rows));
			state.shore.set(id, layer(t.shore)); state.savedShore.set(id, layer(t.shore));
			state.front.set(id, layer(t.front)); state.savedFront.set(id, layer(t.front));
			state.kinds.set(id, t.kind);
		}
		// Auto all painted is a deliberate whole-set action; Auto objects respects what can be painted here
		if (ids !== "painted" && state.cellsById.has(id) && !editable(id)) continue;
		const before = snapshot(id), m = state.masks.get(id), s = state.shore.get(id) ?? null, old = state.front.get(id) ?? null;
		const auto = t.auto_front ? rowsToMask(t.auto_front) : null;
		// a pixel you made solid stays solid; water stays water
		const f = new Uint8Array(TILE_PX);
		let any = false;
		const solid = i => s && !s[i] && !(old && old[i]);
		if (auto) for (let i = 0; i < TILE_PX; i++) if (auto[i] && !m[i] && !solid(i)) { f[i] = 1; any = true; }
		state.front.set(id, any ? f : null);
		if (sameSnap(before, snapshot(id))) continue;
		entry.set(id, before); changed.push(id); updateDirty(id); markId(id);
		if (any) found++;
	}
	if (entry.size) { state.undo.push(entry); if (state.undo.length > MAX_UNDO) state.undo.shift(); state.redo = []; }
	refreshCounts(); requestShader(changed);
	setStatus("Auto objects: " + changed.length + " tile" + (changed.length === 1 ? "" : "s") + " changed, " + found + " with something in front; review, then Save all");
}
$("btn-auto").addEventListener("click", () => {
	// the finder looks for structures, so in an area it runs on the bridge and dock tiles (painted or queued), never on
	// natural bank tiles, whose rocks it would take for objects
	const structure = id => state.kinds.get(id) === "painted" || state.queueIds.has(id);
	const ids = state.mode === "tile" ? [state.selected] : [...state.cellsById.keys()].filter(id => editable(id) && state.masks.has(id) && structure(id));
	if (ids.length) autoObjects(ids.filter(Boolean));
});
$("btn-auto-all").addEventListener("click", () => autoObjects("painted"));
$("btn-remove").addEventListener("click", async () => {
	const id = state.selected;
	if (!id || state.kinds.get(id) !== "painted" || !confirm("Delete the saved painting of tile " + id + "? It goes back to its list's rule.")) return;
	try { await api("/api/painted/" + id + "/clear", {}); } catch (e) { setStatus("remove failed: " + e.message, "error"); return; }
	for (const map of [state.masks, state.saved, state.shore, state.savedShore, state.front, state.savedFront]) map.delete(id);
	state.dirty.delete(id); forgetHistory(id);
	await loadQueue();
	if (state.anchor) await loadRegion(state.anchor, false);
	refreshCounts();
});

// ---- saving ----------------------------------------------------------------------------------------------
async function saveAll() {
	if (!state.dirty.size || state.saving) return;
	// what is sent is captured now: a stroke made while the save is in flight stays unsaved
	const sent = [...state.dirty].map(id => [id, snapshot(id)]);
	state.saving = true;
	try {
		await api("/api/painted/bulk", { tiles: sent.map(([id, snap]) => ({ id, ...entryOf(snap) })) });
	} catch (e) { setStatus("save failed: " + e.message, "error"); return; }
	finally { state.saving = false; }
	const ids = sent.map(([id]) => id);
	for (const [id, snap] of sent) {
		if (!state.masks.has(id)) continue;
		state.saved.set(id, snap.m); state.savedShore.set(id, snap.s); state.savedFront.set(id, snap.f); state.kinds.set(id, "painted");
		updateDirty(id); markId(id);
	}
	await loadQueue(); refreshCounts();
	setStatus("saved " + ids.length + " tile" + (ids.length === 1 ? "" : "s"));
}
$("btn-save").addEventListener("click", saveAll);
const QUEUE_FOLD_KEY = "water-painter.queue-folded";
function foldQueue(folded) {
	$("queue-panel").parentElement.classList.toggle("queue-folded", folded);
	const b = $("btn-queue"); b.innerHTML = folded ? "&raquo;" : "&laquo;"; b.setAttribute("aria-expanded", String(!folded));
	// a per-viewer convenience: browser storage may be blocked, and the panel then just starts open
	try { localStorage.setItem(QUEUE_FOLD_KEY, folded ? "1" : ""); } catch (e) { /* storage blocked */ }
}
$("btn-queue").addEventListener("click", () => foldQueue(!$("queue-panel").parentElement.classList.contains("queue-folded")));
try { if (localStorage.getItem(QUEUE_FOLD_KEY)) foldQueue(true); } catch (e) { /* storage blocked */ }
$("btn-discard").addEventListener("click", () => {
	if (state.saving) { setStatus("a save is running; discard after it finishes", "error"); return; }
	if (!state.dirty.size || !confirm("Throw away unsaved changes to " + state.dirty.size + " tiles?")) return;
	for (const id of state.dirty) { restore(id, { m: state.saved.get(id), s: state.savedShore.get(id) ?? null, f: state.savedFront.get(id) ?? null }); markId(id); }
	const thrown = [...state.dirty];
	state.dirty.clear(); state.undo = []; state.redo = [];
	refreshCounts(); requestShader(thrown);
});
async function setProperty(key, raw) {
	if (!state.selected) return;
	const value = raw === "null" ? null : raw === "true";
	try {
		await api("/api/property/" + state.selected, { key, value });
		if (state.region) state.region.grid.forEach(row => row.forEach(c => { if (c.id === state.selected) c[key] = value; }));
		await loadQueue(); requestShader([state.selected]); drawContextOverlay();
		setStatus(key + " for tile " + state.selected + ": " + (value === null ? "unset" : value));
	} catch (e) { setStatus(key + " failed: " + e.message, "error"); }
}

// ---- controls --------------------------------------------------------------------------------------------
function setMode(m) { state.mode = m; pressSeg("mode-seg", m); markAll(); if (m === "tile") focusSelected(); else fit(); }
function setSize(n) { state.size = Math.max(1, Math.min(MAX_BRUSH, n)); $("size").value = state.size; $("size-out").textContent = state.size + " px"; requestDraw(); }
segmented("mode-seg", setMode);
segmented("class-seg", setPaintClass);
segmented("tool-seg", v => { state.tool = v; requestDraw(); });
segmented("shape-seg", v => { state.shape = v; requestDraw(); });
segmented("collision-seg", v => setProperty("collision", v));
segmented("nofoam-seg", v => setProperty("no_foam", v));
segmented("view-seg", v => { state.view = v; drawContextOverlay(); });
$("size").addEventListener("input", e => setSize(Number(e.target.value)));
$("tolerance").addEventListener("input", e => { state.tolerance = Number(e.target.value); $("tolerance-out").textContent = e.target.value; });
$("overlay").addEventListener("input", e => { state.overlay = Number(e.target.value) / 100; $("overlay-out").textContent = e.target.value + "%"; markAll(); });
$("queued-only").addEventListener("change", e => { state.queuedOnly = e.target.checked; markAll(); });
$("radius").addEventListener("change", e => { state.radius = Number(e.target.value); if (state.anchor) loadRegion(state.anchor, false, true); });
$("occurrence").addEventListener("change", () => { const o = state.detail && state.detail.occurrences[Number($("occurrence").value)]; if (o) loadRegion(o, true); });
$("btn-fit").addEventListener("click", () => state.mode === "tile" ? focusSelected() : fit());
$("add-form").addEventListener("submit", async e => {
	e.preventDefault();
	const id = Number($("add-id").value); if (!(id > 0)) return;
	try { if (!state.queueIds.has(id)) await api("/api/queue", { ids: state.queue.map(q => q.id).concat([id]) }); }
	catch (err) { setStatus(err.message, "error"); return; }
	$("add-id").value = ""; await loadQueue(); selectTile(id, true);
});
function step(delta) {
	if (!state.queue.length) return;
	const i = state.queue.findIndex(q => q.id === state.selected);
	const next = state.queue[(i + delta + state.queue.length) % state.queue.length];
	if (next) selectTile(next.id, true);
}
// ---- hotkeys, and the overlay that lists them and lights each one up as it is used -----------------------
const HOTKEYS = [
	{ ids: ["1"], keys: "1", label: "Paint water" }, { ids: ["2"], keys: "2", label: "Paint shore" },
	{ ids: ["3"], keys: "3", label: "Paint solid" }, { ids: ["4"], keys: "4", label: "Paint in front (water behind)" }, { ids: ["`"], keys: "`", label: "Next layer" },
	{ ids: ["lmb", "rmb"], keys: "L / R click", label: "Layer / its partner" },
	{ ids: ["b", "w", "s"], keys: "B / W / S", label: "Brush / wand / snap brush" }, { ids: ["q", "e"], keys: "Q / E", label: "Square / circle" },
	{ ids: ["[", "]"], keys: "[ / ]", label: "Brush size" }, { ids: ["shift"], keys: "Shift+wand", label: "Every match in area" },
	{ ids: ["shift-line"], keys: "Shift+click", label: "Line from the last stroke" },
	{ ids: ["shift-drag"], keys: "Shift+drag", label: "Straight stroke" },
	{ ids: [" ", "mmb"], keys: "Space / mid drag", label: "Pan (the area follows)" }, { ids: ["wheel"], keys: "Wheel", label: "Zoom" },
	{ ids: ["alt"], keys: "Alt+click", label: "Select tile" }, { ids: ["ctrl"], keys: "Ctrl+click", label: "Recentre area" },
	{ ids: ["h"], keys: "H (hold)", label: "Hide layers" }, { ids: ["g"], keys: "G", label: "Foam view" },
	{ ids: ["f"], keys: "F", label: "Fit" }, { ids: ["t", "a"], keys: "T / A", label: "Tile / area mode" },
	{ ids: ["n", "p"], keys: "N / P", label: "Next / previous tile" }, { ids: ["ctrl+z", "ctrl+y"], keys: "Ctrl+Z / Y", label: "Undo / redo" },
	{ ids: ["ctrl+s"], keys: "Ctrl+S", label: "Save all" }, { ids: ["l"], keys: "L", label: "Fold the tile list" }, { ids: ["?"], keys: "?", label: "Show / hide every key" },
];
const KEY_FLASH_MS = 180;
const KEY_PEEK_MS = 1400;            // a folded menu shows the used key's row this long
const KEYS_OPEN_KEY = "water-painter.keys-open";
const keyRows = new Map();          // key id -> its row in the overlay
(function buildKeys() {
	const ul = $("keys-list");
	for (const h of HOTKEYS) {
		const li = document.createElement("li");
		const kbd = document.createElement("kbd"); kbd.textContent = h.keys;
		const span = document.createElement("span"); span.textContent = h.label;
		li.append(span, kbd); ul.appendChild(li);
		for (const id of h.ids) keyRows.set(id, li);
	}
})();
let lastKeyTimer = 0;
function flashKey(id, said) {
	// a short highlight on the row, and what the key did in the overlay's header
	const li = keyRows.get(id);
	if (li) {
		li.classList.add("hit"); clearTimeout(li.hitTimer); li.hitTimer = setTimeout(() => li.classList.remove("hit"), KEY_FLASH_MS);
		// folded: only this row shows, for a moment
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
	try { localStorage.setItem(KEYS_OPEN_KEY, folded ? "" : "1"); } catch (e) { /* storage blocked: it starts folded */ }
	return folded;
}
$("keys-head").addEventListener("click", () => foldKeys(!$("keys").classList.contains("collapsed")));
try { if (localStorage.getItem(KEYS_OPEN_KEY)) foldKeys(false); } catch (e) { /* storage blocked */ }
function holdKey(id, on) { const li = keyRows.get(id); if (li) li.classList.toggle("on", on); }
function syncModifiers(e) { holdKey("shift", e.shiftKey); holdKey("alt", e.altKey); holdKey("ctrl", e.ctrlKey); }
document.addEventListener("keydown", e => {
	syncModifiers(e);
	const typing = e.target.tagName === "SELECT" || e.target.tagName === "TEXTAREA" || (e.target.tagName === "INPUT" && /^(text|number|search)$/.test(e.target.type));
	if (typing) return;
	const k = e.key.toLowerCase();
	if (e.ctrlKey && k === "s") { e.preventDefault(); flashKey("ctrl+s", "Save all"); saveAll(); return; }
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
		"1": () => { setPaintClass("water"); return "Water"; }, "2": () => { setPaintClass("shore"); return "Shore"; },
		"3": () => { setPaintClass("solid"); return "Solid"; }, "4": () => { setPaintClass("front"); return "In front"; },
		"`": () => { setPaintClass(CLASSES[(CLASSES.indexOf(state.cls) + 1) % CLASSES.length]); return state.cls[0].toUpperCase() + state.cls.slice(1); },
		g: () => { state.view = state.view === "foam" ? "shader" : "foam"; pressSeg("view-seg", state.view); drawContextOverlay(); return state.view === "foam" ? "Foam view" : "Shader view"; },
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
// a key held while the window loses focus never sends its keyup
window.addEventListener("blur", () => {
	state.spaceDown = false;
	for (const id of [" ", "h", "shift", "alt", "ctrl"]) holdKey(id, false);
	if (state.hideOverlay) { state.hideOverlay = false; markAll(); }
});
window.addEventListener("beforeunload", e => { if (state.dirty.size) { e.preventDefault(); e.returnValue = ""; } });

// ---- the game view: the game's water pass with the unsaved paint -----------------------------------------
// The refresh re-bakes only a window around the changed tiles, padded so the bake's reach (soften, shore
// distance, speck fill: under 48 px) sees the same pixels as a whole-area bake; the padding is then cut off.
// One refresh runs at a time and changes made meanwhile wait for the next, so no window is ever dropped.
const SHADER_PAD_TILES = 2;
const cropCanvas = document.createElement("canvas");
function requestShader(ids) {
	if (!state.region) return;
	if (ids) { for (const id of ids) state.shaderIds.add(id); ++state.editSeq; } else state.shaderFull = true;
	if (!state.shaderBusy) runShader();
}
async function runShader() {
	const r = state.region; if (!r || (!state.shaderFull && !state.shaderIds.size)) return;
	const [cw, ch] = r.size;
	let x0 = cw, y0 = ch, x1 = -1, y1 = -1;
	for (const id of state.shaderIds) for (const [tx, ty] of state.cellsById.get(id) || []) {
		x0 = Math.min(x0, tx); y0 = Math.min(y0, ty); x1 = Math.max(x1, tx); y1 = Math.max(y1, ty);
	}
	const full = state.shaderFull || Math.max(x1 - x0, y1 - y0) + 1 + SHADER_PAD_TILES * 2 >= Math.max(cw, ch);
	state.shaderIds.clear(); state.shaderFull = false;
	if (!full && x1 < 0) return;  // nothing changed inside the area
	const a = state.anchor, [ox, oy] = r.origin;
	const body = full ? { map: a.map, x: a.x, y: a.y, radius: state.loadedRadius }
		: { map: a.map, x: ox + ((x0 + x1) >> 1), y: oy + ((y0 + y1) >> 1), radius: ((Math.max(x1 - x0, y1 - y0) + 1) >> 1) + 1 + SHADER_PAD_TILES };
	state.shaderBusy = true;
	try {
		const res = await api("/api/region", { ...body, overrides: overridesFor(null), full: false });
		const [mask, room] = await Promise.all([loadImage(res.mask), loadImage(res.room)]);
		if (r !== state.region) {
			// the area changed under this refresh: the new area's mask may lack these edits, so re-bake it whole
			state.shaderFull = true; return;
		}
		if (full) { uploadMask(mask, room); return; }
		// keep the window minus its padding (no padding where the window stops at the map edge), inside the area
		const [rx, ry] = res.origin, [rw, rh] = res.size, [mw, mh] = res.map_size;
		const kx0 = Math.max(ox, rx > 0 ? rx + SHADER_PAD_TILES : rx), ky0 = Math.max(oy, ry > 0 ? ry + SHADER_PAD_TILES : ry);
		const kx1 = Math.min(ox + cw, rx + rw < mw ? rx + rw - SHADER_PAD_TILES : rx + rw), ky1 = Math.min(oy + ch, ry + rh < mh ? ry + rh - SHADER_PAD_TILES : ry + rh);
		if (kx1 <= kx0 || ky1 <= ky0) return;
		cropCanvas.width = mask.width; cropCanvas.height = mask.height;
		const cx = cropCanvas.getContext("2d", { willReadFrequently: true });
		for (const [img, unit, tex] of [[mask, gl.TEXTURE1, maskTex], [room, gl.TEXTURE2, roomTex]]) {
			cx.drawImage(img, 0, 0);
			const part = cx.getImageData((kx0 - rx) * TILE, (ky0 - ry) * TILE, (kx1 - kx0) * TILE, (ky1 - ky0) * TILE);
			gl.activeTexture(unit); gl.bindTexture(gl.TEXTURE_2D, tex);
			gl.texSubImage2D(gl.TEXTURE_2D, 0, (kx0 - ox) * TILE, (ky0 - oy) * TILE, gl.RGBA, gl.UNSIGNED_BYTE, part);
		}
	} catch (e) { setStatus("game view: " + (e.message || "image failed to load"), "error"); }
	finally {
		state.shaderBusy = false;
		if (state.shaderFull || state.shaderIds.size) runShader();
	}
}
const ctxCanvas = $("context"), over = $("context-over"), octx = over.getContext("2d");
const gl = ctxCanvas.getContext("webgl");
const VS = EDITOR_VS;
// the browser preview's water pass (locked 2026-10-21), plus the green foam gate the client bake writes
const FS = `
precision highp float;
uniform vec2 u_canvas, u_off;
uniform float u_view_scale;
uniform sampler2D u_scene, u_mask, u_room;
uniform float u_room_cap, u_clearance;
uniform vec2 u_size;
uniform float u_time, u_strength, u_scale, u_sparkle, u_shimmer, u_flow, u_mode;
uniform float u_foam, u_reach, u_suds, u_soft;
vec2 hash2(vec2 p) { vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973)); p3 += dot(p3, p3.yzx + 33.33); return fract((p3.xx + p3.yz) * p3.zy); }
vec2 bubbles(vec2 p, float cs, float cover, float t, float seed) {
	vec2 cell = floor(p / cs); float a = 0.0, h = 0.0;
	for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) {
		vec2 c = cell + vec2(float(x), float(y));
		vec2 r1 = hash2(c + seed);
		float ph = t / (2.5 + 2.0 * r1.y) + r1.x; float gen = floor(ph), k = fract(ph);
		vec2 r2 = hash2(c + gen * 13.7 + seed);
		if (r2.x > cover) continue;
		vec2 ctr = (c + 0.2 + 0.6 * hash2(c + gen * 5.3 + seed + 3.1)) * cs;
		float rad = cs * (0.2 + 0.32 * r2.y) * smoothstep(0.0, 0.1, k) * (1.0 - smoothstep(0.9, 1.0, k));
		if (rad < 0.3) continue;
		float dd = length(p - ctr); float edge = 0.35 + 0.6 * u_soft;
		float body = 1.0 - smoothstep(rad - edge, rad + edge * 0.6, dd);
		float rim = body * smoothstep(rad - 1.2 - edge, rad - 0.2, dd);
		float halo = (1.0 - smoothstep(rad, rad + (0.6 + rad * 0.9) * u_soft, dd)) * 0.38 * u_soft;
		a = max(a, max(rim * 0.85 + body * 0.22, halo));
		float hd = length(p - ctr + vec2(0.35, 0.35) * rad);
		h = max(h, body * (1.0 - smoothstep(0.0, max(0.45, rad * 0.28), hd)));
	}
	return vec2(a, h);
}
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float noise(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f);
	return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y); }
float maskAt(vec2 px) { return texture2D(u_mask, (px + 0.5) / u_size).r; }
// the texel holding a position (clamped to the area) and its class code: 0 sticky, 1 front, 2 other land, 3 and up
// water with its room over 252 levels; the scene is read at that same texel's centre, so the guard and the read agree
vec2 texelOf(vec2 p) { return clamp(floor(p), vec2(0.0), u_size - 1.0); }
float codeAt(vec2 p) { return texture2D(u_room, (texelOf(p) + 0.5) / u_size).r * 255.0; }
bool isWater(vec2 p) { return codeAt(p) > 2.5; }
float roomAt(vec2 p) { float c = codeAt(p); return c < 2.5 ? 0.0 : (c - 3.0) / 252.0 * u_room_cap; }
vec3 sceneAt(vec2 p) { return texture2D(u_scene, (texelOf(p) + 0.5) / u_size).rgb; }
vec3 foamAt(vec2 fp, float t) {
	vec4 mk = texture2D(u_mask, fp / u_size);
	float d = mk.b >= 0.502 ? (mk.b - 0.502) / 0.498 * 32.0 : (mk.b - 0.502) / 0.502 * 16.0;
	float gate = mk.g;
	float clingW = 3.5 * u_reach, lapW = 15.0 * u_reach;
	float surge = sin(t * 0.85 * 6.2832 + noise(fp * 0.03) * 4.0) * 0.5 + 0.5;
	float swash = (1.0 + 4.0 * surge) * u_reach;
	float cling = smoothstep(-swash, -swash + 1.5, d) * (1.0 - smoothstep(0.5, clingW * (0.6 + 0.6 * surge), d));
	float wet = d < 0.0 ? 1.0 - smoothstep(0.0, 5.5 * u_reach, -d) : 0.0;
	float wave = sin((d / (5.5 * u_reach) + t * 0.85) * 6.2832) * 0.5 + 0.5;
	float lap = smoothstep(0.5, 1.0, wave) * (1.0 - smoothstep(clingW, lapW, d)) * step(0.0, d);
	float gaps = noise(fp * 0.04 + vec2(t * 0.08, -t * 0.05));
	float rag = noise(fp * 0.14 + vec2(-t * 0.22, t * 0.17));
	float shore = (cling * smoothstep(0.15, 0.6, gaps * 0.75 + rag * 0.45) + lap * 0.8 * smoothstep(0.25, 0.7, rag * 0.6 + gaps * 0.5)) * u_foam * gate;
	wet *= gate;
	vec2 sq = (fp + vec2(u_flow * t * 22.0, 0.0)) * vec2(0.6, 1.0);
	float crest = noise(sq / (48.0 * u_scale) + vec2(t * 0.12, t * 0.05));
	// as in the client: the suds keep to water texels and fade in over 2 px from a sticky edge
	float suds = 0.0;
	if (u_suds > 0.0) suds = smoothstep(0.60, 0.88, crest) * smoothstep(6.0, 16.0, d) * u_suds
		* (isWater(fp) ? clamp(roomAt(fp) / 2.0, 0.0, 1.0) : 0.0);
	float cover = clamp(max(shore, suds * 0.9), 0.0, 1.0);
	if (cover < 0.02) return vec3(0.0, 0.0, wet * u_foam);
	vec2 drift = vec2(u_flow * t * 10.0 + t * 0.5, t * 0.3);
	vec2 b1 = bubbles(fp + drift, 2.4, cover * 1.05, t, 0.0);
	vec2 b2 = bubbles(fp + drift * 0.8, 4.0, cover * 0.9, t, 7.0);
	vec2 b3 = bubbles(fp + drift * 1.2, 1.4, cover * 1.15, t * 1.3, 19.0);
	float film = smoothstep(0.3, 1.0, cover) * (0.3 + 0.3 * noise(fp * 0.35 + t * 0.2));
	float a = max(max(max(b1.x, b2.x), b3.x * 0.85), film);
	float h = max(max(b1.y, b2.y), b3.y * 0.7);
	return vec3(a, h, wet * u_foam);
}
void main() {
	// the same view as the editor: a screen pixel to a map pixel, the dark editor background outside the area
	vec2 mp = (vec2(gl_FragCoord.x, u_canvas.y - gl_FragCoord.y) - u_off) / u_view_scale;
	if (mp.x < 0.0 || mp.y < 0.0 || mp.x >= u_size.x || mp.y >= u_size.y) { gl_FragColor = vec4(0.031, 0.043, 0.051, 1.0); return; }
	vec2 v = mp / u_size;
	vec2 px = floor(mp);
	vec3 base = texture2D(u_scene, v).rgb;
	float m = maskAt(px);
	if (u_mode > 1.5) {
		// the foam gate: white where foam and the swash may reach, black on solid pixels, over the dimmed water mask
		float g = texture2D(u_mask, (px + 0.5) / u_size).g;
		gl_FragColor = vec4(mix(base * 0.3, vec3(0.18, 0.77, 0.9), m * 0.35) * (0.35 + 0.65 * g) + vec3(0.25 * (1.0 - g), 0.0, 0.2 * (1.0 - g)), 1.0);
		return;
	}
	if (u_mode > 0.5) { gl_FragColor = vec4(mix(base * 0.35, vec3(0.18, 0.77, 0.9), m), 1.0); return; }
	// the client's pixel, whole: every screen pixel inside a map pixel shows that map pixel's result
	vec2 centre = px + 0.5;
	base = sceneAt(centre);
	// a front object stands in front of the water: nothing of the pass draws over it
	if (abs(codeAt(centre) - 1.0) < 0.5) { gl_FragColor = vec4(base, 1.0); return; }
	float t = u_time; vec2 off = vec2(0.0), refractOff = vec2(0.0);
	float shimmerGain = 1.0, rippled = 0.0;
	if (m > 0.001) {
		vec2 q = (px + vec2(u_flow * t * 14.0, 0.0)) / (32.0 * u_scale);
		float w1 = sin(q.x * 2.1 + q.y * 0.9 + t * 1.3);
		float w2 = sin(q.x * -1.2 + q.y * 2.4 + t * 1.7);
		float n1 = noise(q * 2.3 + vec2(t * 0.35, -t * 0.22)) - 0.5;
		float n2 = noise(q * 2.3 + vec2(-t * 0.27, t * 0.31) + 17.0) - 0.5;
		off = vec2(w1 * 0.55 + n1 * 1.4, w2 * 0.55 + n2 * 1.4) * u_strength * m;
		// sticky edges (dry tiles, solid objects): the sample stays inside the room, less the clearance
		float limit = max(roomAt(centre) - u_clearance, 0.0), len = length(off);
		refractOff = len > limit ? off * (limit / len) : off;
		rippled = smoothstep(0.0, 0.6, m);
		float band = noise(q * 0.9 + vec2(t * 0.18, t * 0.11));
		shimmerGain = 1.0 + (band - 0.5) * 0.22 * u_shimmer * m;
	}
	float lum = dot(base, vec3(0.3, 0.5, 0.2));
	float s1 = noise(px * 0.23 + vec2(t * 1.1, t * 0.5));
	float s2 = noise(px * 0.41 - vec2(t * 0.6, t * 0.9) + 9.0);
	float spark = smoothstep(0.86, 0.98, s1 * s2 * 1.25) * smoothstep(0.35, 0.6, lum) * u_sparkle * m;
	// four sub-pixel points, as in the client: water never takes colour from a front, shore or land texel
	vec3 sum = vec3(0.0);
	for (int i = 0; i < 4; i++) {
		vec2 sub = px + vec2(mod(float(i), 2.0) > 0.5 ? 0.75 : 0.25, i >= 2 ? 0.75 : 0.25);
		vec3 moved = base;  // a sub-sample's own texel is the pixel's
		if (rippled > 0.0) {
			if (isWater(sub + refractOff)) moved = sceneAt(sub + refractOff);
			else if (isWater(sub - refractOff)) moved = sceneAt(sub - refractOff);
		}
		vec3 col = mix(base, moved, rippled) * shimmerGain;
		vec2 fp = sub + off * 0.6;
		vec3 f = foamAt(fp, t);
		float shadowA = foamAt(fp - vec2(0.0, 1.0), t).x;
		col *= 1.0 - f.z * 0.2;
		col = mix(col, col * 0.78, shadowA * 0.4 * (1.0 - f.x));
		vec3 froth = mix(col + vec3(0.16, 0.18, 0.18), vec3(0.9, 0.93, 0.94), smoothstep(0.3, 1.0, f.x));
		col = mix(col, froth, f.x * 0.85);
		col += f.y * vec3(0.35, 0.37, 0.38);
		sum += col;
	}
	gl_FragColor = vec4(clamp(sum * 0.25 + spark * vec3(0.6, 0.7, 0.8), 0.0, 1.0), 1.0);
}`;
const prog = glProgram(gl, VS, FS);
const U = {};
["u_scene", "u_mask", "u_room", "u_room_cap", "u_clearance", "u_size", "u_canvas", "u_off", "u_view_scale", "u_time", "u_strength", "u_scale", "u_sparkle", "u_shimmer", "u_flow", "u_mode", "u_foam", "u_reach", "u_suds", "u_soft"]
	.forEach(n => U[n] = gl.getUniformLocation(prog, n));
const sceneTex = glTexture(gl, 0), maskTex = glTexture(gl, 1, gl.LINEAR);  // the mask is sampled smoothly, as in game
const roomTex = glTexture(gl, 2);    // the client's mask alpha (room and front codes), read per texel
gl.uniform1i(U.u_scene, 0); gl.uniform1i(U.u_mask, 1); gl.uniform1i(U.u_room, 2);
gl.uniform1f(U.u_room_cap, ROOM_CAP_PX); gl.uniform1f(U.u_clearance, EDGE_CLEARANCE_PX);
gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
for (const [k, v] of Object.entries(LOCKED)) if (U["u_" + k]) gl.uniform1f(U["u_" + k], v);
let contextReady = false;
function sizeContext() {
	// the game view fills its panel at device resolution and shows what the editor shows (see contextView)
	const box = $("context-box"), dpr = window.devicePixelRatio || 1;
	const W = Math.max(1, Math.round(box.clientWidth * dpr)), H = Math.max(1, Math.round(box.clientHeight * dpr));
	for (const c of [ctxCanvas, over]) { c.width = W; c.height = H; c.style.width = box.clientWidth + "px"; c.style.height = box.clientHeight + "px"; }
	gl.viewport(0, 0, W, H);
	drawContextOverlay();
}
function contextView() {
	// the editor's pan and zoom in the game view's device pixels; the two panels are centred on each other
	const box = $("context-box"), dpr = window.devicePixelRatio || 1;
	return { ox: (view.ox + (box.clientWidth - editor.width) / 2) * dpr, oy: (view.oy + (box.clientHeight - editor.height) / 2) * dpr, s: view.scale * dpr };
}
new ResizeObserver(sizeContext).observe($("context-box"));
(function watchPixelRatio() {
	// the CSS size can stay the same while the device pixel ratio changes (another monitor)
	matchMedia("(resolution: " + (window.devicePixelRatio || 1) + "dppx)").addEventListener("change", () => { sizeContext(); watchPixelRatio(); }, { once: true });
})();
function uploadContext(ground, mask, room) {
	sizeContext();
	gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, sceneTex);
	gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, ground);
	gl.uniform2f(U.u_size, ground.width, ground.height);
	uploadMask(mask, room);
	contextReady = true;
}
function uploadMask(mask, room) {
	gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, maskTex);
	gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, mask);
	gl.activeTexture(gl.TEXTURE2); gl.bindTexture(gl.TEXTURE_2D, roomTex);
	gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, room);
}
function frame(now) {
	if (contextReady) {
		gl.uniform1f(U.u_time, now / 1000 * LOCKED.speed);
		gl.uniform1f(U.u_mode, state.view === "mask" ? 1 : state.view === "foam" ? 2 : 0);
		const cv = contextView();
		gl.uniform2f(U.u_canvas, ctxCanvas.width, ctxCanvas.height); gl.uniform2f(U.u_off, cv.ox, cv.oy); gl.uniform1f(U.u_view_scale, cv.s);
		gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
	}
	requestAnimationFrame(frame);
}
requestAnimationFrame(frame);
function drawContextOverlay() {
	octx.clearRect(0, 0, over.width, over.height);
	const r = state.region; if (!r) return;
	const cv = contextView(), s = TILE * cv.s;
	r.grid.forEach((row, ty) => row.forEach((cell, tx) => {
		const x = cv.ox + tx * s, y = cv.oy + ty * s;
		if (x > over.width || y > over.height || x + s < 0 || y + s < 0) return;
		if (state.view === "collision") {
			if (cell.blocked) { octx.fillStyle = "rgba(224, 97, 79, 0.38)"; octx.fillRect(x, y, s, s); }
			if (cell.collision === true || cell.collision === false) {
				octx.strokeStyle = cell.collision ? "#e0614f" : "#5fc77a"; octx.lineWidth = 4;
				octx.strokeRect(x + 3, y + 3, s - 6, s - 6);
			}
		}
		if (cell.id === state.selected) { octx.strokeStyle = "#ffd36b"; octx.lineWidth = 2; octx.strokeRect(x + 1, y + 1, s - 2, s - 2); }
	}));
}
over.addEventListener("click", e => {
	const r = state.region; if (!r) return;
	const b = over.getBoundingClientRect(), cv = contextView(), dpr = window.devicePixelRatio || 1;
	const tx = Math.floor(((e.clientX - b.left) * dpr - cv.ox) / cv.s / TILE), ty = Math.floor(((e.clientY - b.top) * dpr - cv.oy) / cv.s / TILE);
	const cell = r.grid[ty] && r.grid[ty][tx];
	if (cell && cell.id) selectTile(cell.id, false);
});

// ---- start -----------------------------------------------------------------------------------------------
refreshCounts();
loadQueue().then(s => {
	setStatus("saving to " + s.painted_path);
	const first = s.queue.find(q => !q.painted) || s.queue[0];
	if (first) selectTile(first.id, true);
}).catch(e => setStatus("could not reach the painter: " + e.message, "error"));
