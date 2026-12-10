"use strict";
// The snow painter page (HB-0905): the map, the season clock, the look sliders and presets, the bodies, the frame loop
// and captures. The grass is the grass painter's own simulation (GrassSim, sim.js) baked with the client's grass table and
// look; its blades are buried by the bake wrapper (snow_core.js). The snow ground, disturbance, caps and glints are
// SnowLayer (snow_layer.js), drawn between the world and the blades by handing GrassSim.frame a context that draws the
// snow layer just before the blades.
const $ = (id) => document.getElementById(id);
const TILE = 32;
const WRITE_HEADERS = { "Content-Type": "application/json", "X-Snow-Painter": "1" };
const VIEW_W = 720, VIEW_H = 520;          // the game view in world px (shown scaled to fit)
const POLL_MS = 2000, PERF_WINDOW = 60, BAKE_DEBOUNCE_MS = 400;
const LEVEL_BAKE_STEP = 0.02;              // the blade burial rebakes when the level moves by this much (a rebake is ~1-2 s)
const CPU_BLADES = new URLSearchParams(location.search).has("cpu");
const DEFAULT_MAP = "aresdencity";
const DEFAULT_DATE = 348;                  // 15 Dec
const SUN_FILL = [255, 244, 202], MOON_FILL = [56, 68, 100], NIGHT_AMOUNT = 0.8;   // the grass painter's night (light_painter's fills)
const MONTH_NAMES = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
const HOURS_PER_DAY = 24, SECONDS_PER_HOUR = 3600;
const SETTLE_RATE = 3;                     // exp(-3) = 5 %: storm snow is about gone after settle_hours
const SNOW_EPSILON = 1e-4;
const MELT_EASE_DEPTH = 0.05, MELT_EASE_FLOOR = 0.3;   // melt eases off over the last 0.05 of depth, never below 30 % rate
const SIM_STEP_HOURS = 0.25;               // the weather steps at most a quarter hour at a time
const SIM_START_DOY = 273, SIM_END_DOY = 89;   // 1 Oct .. 31 Mar
const SCRUB_MAX_DAYS = 200;                // a forward scrub further than this is read as going back a few days
const SIM_MIN_SPEED = 86400;               // simulate season: at least 1 day / s
const STORM_EVERY_HOURS = 60, STORM_MIN_H = 2, STORM_MAX_H = 10, STORM_MIN_PRECIP = 0.25;   // simulated storms
const PLACE_KEY = "snow_painter.place", VIEW_KEY = "snow_painter.view";
// bodies: real player and creature sprites (sprites.js), moving tile to tile as the client does, one walk / run cycle a tile
const FOOT_MAX_HALF_PX = 3, FOOT_LEN_PER_HALF = 1.7;   // a print's half width from the feet's contact (capped), its length
const STAMP_STEP_PX = 1.5;                 // the leg shape is pressed at least every 1.5 px along the path
const WANDER_RADIUS_TILES = 5, WANDER_PAUSE_MIN_S = 0.6, WANDER_PAUSE_MAX_S = 3;
const COMP_W = 160, COMP_H = 160, COMP_AX = 80, COMP_AY = 124;   // the offscreen a body is composed on, anchor inside it
const SPRITE_BOTTOM_PX = 6;                // the sprites reach a few px below the feet line (the toes and the pivot slack)
const FRINGE_H = 3;
const BODY_HALF_W = 13, BODY_TALL = 60;    // a player sprite's rough box round its feet (body_male frames: 26 x 61), for the glints
const MOON_GLINT = 0.45;                   // flake glints under the moon, against the sun's 1
const DEEP_PRINT_SHARE = 1.8;              // inside a trail, single footprints show while the snow is under 1.8 x the threshold
const DEFAULT_FEET_COVER_PX = 7;           // grass_gpu.h grass_feet_cover_default_px, when the grass look has none
// the steerable body's looks: appearance ids (appearance_colors) and worn item models with their equip position; color = an
// armor / weapon appearance_colors id (the client's item tint, add or luminance, sprites.js tintOf)
const E = { head: 1, body: 2, pants: 4, feet: 5, left_hand: 7, right_hand: 8 };
const PLAYER_LOOKS = {
	"male, light armour": { sex: 0, skin: "1", hair_style: 1, hair: "1", underwear: "1", worn: [{ model: "leatherarmor", pos: E.body }, { model: "trousers", pos: E.pants }, { model: "shoes", pos: E.feet }, { model: "longsword", pos: E.right_hand }] },
	"male, heavy armour": { sex: 0, skin: "2", hair_style: 2, hair: "8", underwear: "6", worn: [{ model: "platemail", pos: E.body, color: 2 }, { model: "plateleggings", pos: E.pants, color: 2 }, { model: "fullhelm", pos: E.head }, { model: "longboots", pos: E.feet }, { model: "broadsword", pos: E.right_hand }, { model: "ironshield", pos: E.left_hand }] },
	"female, light armour": { sex: 1, skin: "1", hair_style: 3, hair: "2", underwear: "9", worn: [{ model: "leatherarmor", pos: E.body, color: 7 }, { model: "trousers", pos: E.pants }, { model: "shoes", pos: E.feet }, { model: "longsword", pos: E.right_hand }] },
	"female, heavy armour": { sex: 1, skin: "3", hair_style: 0, hair: "3", underwear: "14", worn: [{ model: "platemail", pos: E.body }, { model: "plateleggings", pos: E.pants }, { model: "helm", pos: E.head }, { model: "longboots", pos: E.feet }, { model: "broadsword", pos: E.right_hand }, { model: "ironshield", pos: E.left_hand }] },
};
// the wanderers: a second player and the map's kind of creatures
const WANDERER_KINDS = [{ look: "female, light armour" }, { creature: "rudolph" }, { creature: "bunny" }, { creature: "chicken_white" }, { creature: "guard" }];

const state = { summary: null, map: null, data: null, frames: {}, look: null, dirtyLook: false, looks: null, caps: new Map(), capsRevision: null,
	doy: DEFAULT_DATE, held: 0, extra: 0, sim: null, bakeKey: "", bakeTimer: 0, bodies: [], keys: new Set(), perf: [], blocked: null,
	scene: null, lastT: 0, health: null, shaft: null, bank: new Map() };

// ---- helpers ----
const mainEl = document.querySelector("main");
function setStatus(text, cls) { const s = $("status"); s.textContent = text; s.className = "status " + (cls || ""); }
function loadImage(src) { return new Promise((ok) => { const i = new Image(); i.onload = () => ok(i); i.onerror = () => ok(null); i.src = src; }); }
async function api(path, body) {
	const res = await fetch(path, body === undefined ? {} : { method: "POST", headers: WRITE_HEADERS, body: JSON.stringify(body) });
	const json = await res.json().catch(() => ({}));
	if (!res.ok) throw new Error(json.error || ("HTTP " + res.status));
	return json;
}
const fmt = (v, n) => Number(v).toFixed(n === undefined ? 2 : n);
function el(tag, attrs, ...kids) { const e = document.createElement(tag); for (const [k, v] of Object.entries(attrs || {})) e.setAttribute(k, v); e.append(...kids); return e; }

// ---- the look: server values + client look, sliders made from the server's specs ----
function cloneLook(L) { return { server: Object.assign({}, L.server), client: Object.assign({}, L.client) }; }
function fullLook(L) { const d = state.summary.defaults; return { server: Object.assign({}, d.server, L.server), client: Object.assign({}, d.client, L.client) }; }
const sliderSync = [];
function buildSliders() {
	for (const group of ["server", "client"]) {
		const box = $("look-" + group);
		for (const [key, [min, max, , step, label]] of Object.entries(state.summary.specs[group])) {
			const input = el("input", { type: "range", min, max, step, id: "look-" + key }), out = el("span", {});
			input.addEventListener("input", () => {
				state.look[group][key] = Number(input.value); out.textContent = input.value;
				state.dirtyLook = true; lookNote();
			});
			box.append(el("div", { class: "row" }, el("label", { title: group + "." + key }, label, input, out)));
			sliderSync.push(() => { input.value = state.look[group][key]; out.textContent = String(state.look[group][key]); });
		}
	}
}
function syncSliders() { for (const f of sliderSync) f(); }
function applyLooks(view, takeActive) {
	state.looks = view;
	const sel = $("preset");
	sel.textContent = "";
	if (!view.presets.length) sel.append(el("option", { value: "-1" }, "(built-in starting values)"));
	view.presets.forEach((p, i) => sel.append(el("option", { value: String(i) }, p.name)));
	if (view.presets.length) sel.value = String(view.active);
	if (takeActive) {
		state.look = fullLook(view.presets.length ? view.presets[view.active].look : state.summary.defaults);
		state.dirtyLook = false;
		syncSliders();
	}
	lookNote();
}
function lookNote(extra) {
	const v = state.looks;
	const parts = [v.error ? "file unreadable: " + v.error : v.presets.length ? "bin/client/dev/snow_look.local.json, revision " + v.revision : "no snow_look.local.json yet: Save as new makes it",
		state.dirtyLook ? "unsaved edits" : ""];
	if (extra) parts.push(extra);
	$("look-note").textContent = parts.filter(Boolean).join("  |  ");
	$("btn-save-look").disabled = !!v.error || !v.presets.length;
	$("btn-add-look").disabled = !!v.error;
}
async function saveLook(add) {
	try {
		const v = state.looks;
		if (add) {
			const name = $("preset-name").value.trim();
			if (!name) { lookNote("type a preset name first"); return; }
			await api("/api/looks/add", { name, look: state.look, revision: v.revision });
		} else await api("/api/looks/save", { index: v.active, look: state.look, revision: v.revision });
		state.dirtyLook = false;
		applyLooks(await api("/api/looks"), false);
		state.health && (state.health.looks = state.looks.stamp);
		lookNote("saved");
	} catch (err) {
		applyLooks(await api("/api/looks"), false);   // the disk state; the edits stay unsaved
		lookNote(err.message);
	}
}

// ---- the season clock ----
function dateLabel(doy) { const d = SnowCore.dateOf(Math.floor(doy)); return d.day + " " + MONTH_NAMES[d.month - 1]; }
// One state per map, the snow depth (snow.md sect. 3): snow only arrives by falling. The date gives the month's hold
// level and storm cap only. held = snow that has settled (up to the hold level), extra = storm snow above it.
function season() {
	const d = SnowCore.dateOf(state.doy), S = state.look.server;
	const hold = SnowCore.seasonBase(d.month, d.day, S), cap = SnowCore.stormCap(d.month, S);
	return { month: d.month, day: d.day, hold, cap, inSeason: SnowCore.inSeason(d.month), level: Math.min(1, state.held + state.extra) };
}
// dtH game hours of weather: snowfall builds (held first, up to the hold level), storm snow settles back, held snow
// above a falling hold level melts
function stepSnow(dtH, snowing, precip) {
	const S = state.look.server, d = SnowCore.dateOf(state.doy), hold = SnowCore.seasonBase(d.month, d.day, S), cap = SnowCore.stormCap(d.month, S);
	const inSeason = SnowCore.inSeason(d.month);
	if (snowing && inSeason && precip > 0) {
		const ceiling = Math.min(1, hold + cap);
		let add = Math.max(0, Math.min(ceiling - state.held - state.extra, dtH * precip * cap / S.buildup_hours));
		const toHeld = Math.min(add, Math.max(0, hold - state.held));
		state.held += toHeld; state.extra += add - toHeld;
	} else if (state.extra > 0) {
		state.extra *= Math.exp(-dtH * SETTLE_RATE / S.settle_hours);   // eased: about 95 % gone after settle_hours
		if (state.extra < SNOW_EPSILON) state.extra = 0;
	}
	const over = state.held - (inSeason ? hold : 0);
	if (over > 0) state.held -= Math.min(over, dtH / HOURS_PER_DAY * S.melt_per_day * (MELT_EASE_FLOOR + (1 - MELT_EASE_FLOOR) * SnowCore.ease(over / MELT_EASE_DEPTH)));
	if (state.held < SNOW_EPSILON) state.held = 0;
}
function advance(dtH, snowing, precip) {
	for (let left = dtH; left > 0; left -= SIM_STEP_HOURS) {
		const h = Math.min(SIM_STEP_HOURS, left);
		state.doy = (state.doy + h / HOURS_PER_DAY) % 365;
		stepSnow(h, snowing, precip);
	}
}
// "simulate season": 1 Oct .. 31 Mar at the chosen speed, with random storms
function weatherNow(dtH) {
	const W = state.sim;
	if (!W) return { snowing: $("snowing").checked, precip: Number($("precip").value) };
	if (W.left > 0) W.left -= dtH;
	else if (Math.random() < 1 - Math.exp(-dtH / STORM_EVERY_HOURS)) { W.left = STORM_MIN_H + Math.random() * (STORM_MAX_H - STORM_MIN_H); W.precip = STORM_MIN_PRECIP + Math.random() * (1 - STORM_MIN_PRECIP); }
	const on = W.left > 0;
	$("snowing").checked = on; if (on) $("precip").value = String(W.precip);
	if (state.doy >= SIM_END_DOY && state.doy < SIM_START_DOY) { state.sim = null; $("run").checked = false; $("snowing").checked = false; }
	return { snowing: on, precip: W.precip };
}
function runClock(dt) {
	if (!$("run").checked) return;
	const dtH = dt * Number($("speed").value) / SECONDS_PER_HOUR, w = weatherNow(dtH);
	advance(dtH, w.snowing, w.precip);
}
function showClock(se) {
	$("date").value = String(Math.floor(state.doy)); $("date-out").textContent = dateLabel(state.doy);
	$("depth").value = String(se.level); $("depth-out").textContent = fmt(se.level);
	$("precip-out").textContent = fmt($("precip").value);
	$("level-out").textContent = "snow depth " + fmt(se.level) + " (settled " + fmt(state.held) + " + storm " + fmt(state.extra) + ", " + fmt(se.level * state.look.client.depth_px, 1) + " px)"
		+ (se.inSeason ? "\nhold level " + fmt(se.hold) + ", storm cap +" + fmt(se.cap) + (state.held > se.hold + SNOW_EPSILON ? ", melting" : "") : "\nout of season: precipitation is rain; snow melts")
		+ (state.sim ? "\nsimulating the season" + ($("snowing").checked ? ": storm" : "") : "");
}

// ---- the map ----
function simLook() {
	const L = state.summary.grass_look, g = Object.assign({}, L.globals || {});
	// the bald preview (a grass look value, not a snow one) overrides the grass passes' bald coverage when set
	const bald = baldPreview(), passes = (L.passes || []).filter(p => p.on).map(p => bald !== null && p.mask === "grass" ? Object.assign({}, p, { bald_coverage: bald }) : p);
	return Object.assign(g, { passes, high: L.high, variation: L.variation });
}
function baldPreview() { const on = $("bald-on"), v = $("bald"); return on && v && on.checked ? Number(v.value) : null; }
function snowOpts(level) {
	const v = state.summary.grass_view || {}, c = state.look.client;
	return { decals: v.decals || "object", decalsBlockRoots: v.decals_block_roots !== false, rootsUnderArt: !!v.roots_under_art,
		snow: { level: Math.round(level / LEVEL_BAKE_STEP) * LEVEL_BAKE_STEP, depth_px: c.depth_px, drift_strength: c.drift_strength, drift_scale: c.drift_scale,
			seed: SnowCore.mapSeed(state.map), threshold: c.threshold, cover_px: c.cover_px, frost: c.frost, bald: baldPreview() } };
}
// the bake key: the burial values only (the ground snow never waits for a rebake)
function requestBake(level, now) {
	const opts = snowOpts(level), key = JSON.stringify(opts);
	if (key === state.bakeKey) return;
	if (state.bakeKey && !now) { clearTimeout(state.bakeTimer); state.bakeTimer = setTimeout(() => requestBake(level, true), BAKE_DEBOUNCE_MS); return; }
	state.bakeKey = key;
	GrassSim.setBake(simLook(), opts, key);
}
async function loadMap(name, place) {
	setStatus("loading " + name + "...");
	const q = "?map=" + encodeURIComponent(name);
	const [data, atlas] = await Promise.all([api("/api/map" + q), loadImage("/api/atlas" + q)]);
	if (!atlas) throw new Error("the tile atlas failed to load");
	const ids = [...new Set(data.objects.map(o => o.d))].filter(d => !(d in state.frames));
	const imgs = await Promise.all(ids.map(d => loadImage("/api/frame/" + d + ".png")));
	ids.forEach((d, i) => { state.frames[d] = imgs[i]; });
	state.map = name; state.data = data; state.camera = null;
	$("map").value = name;
	const maskOf = (id) => { const m = SnowLayer.maskOf(id); return m ? { mask: m, source: 1 } : null; };
	SnowLayer.setMap(data, state.frames);
	GrassSim.setMap(data, atlas, state.frames, maskOf);
	state.bakeKey = "";
	requestBake(season().level, true);
	state.blocked = new Uint8Array(data.w * data.h);
	for (const o of data.objects) if (o.footprint != null) for (const [dx, dy] of o.footprint) { const x = o.x + dx, y = o.y + dy; if (x >= 0 && y >= 0 && x < data.w && y < data.h) state.blocked[y * data.w + x] = 1; }
	const start = place && place.map === name ? place : { x: Math.floor(data.w / 2), y: Math.floor(data.h / 2) };
	placeBodies(start.x, start.y);
	capObjects();
	setStatus(name + " (" + data.w + " x " + data.h + " tiles): " + data.objects.length + " objects, " + Object.keys(data.tiles).length + " grass tile ids");
}
function blockedAt(x, y) {
	const tx = Math.floor(x / TILE), ty = Math.floor(y / TILE), d = state.data;
	return tx < 0 || ty < 0 || tx >= d.w || ty >= d.h || !!state.blocked[ty * d.w + tx];
}

// ---- bodies: the steerable player and the wanderers, real sprites, moving tile to tile ----
function tileFree(tx, ty) { const d = state.data; return tx >= 0 && ty >= 0 && tx < d.w && ty < d.h && !state.blocked[ty * d.w + tx]; }
function newBody(kind, tx, ty) {
	const x = tx * TILE + TILE / 2, y = ty * TILE + TILE / 2;
	const b = { kind: kind.creature ? "creature" : "player", look: kind.look ? PLAYER_LOOKS[kind.look] : null, lookName: kind.look || null, creature: kind.creature || null,
		tx, ty, x, y, px: x, py: y, fx: x, fy: y, from: null, move: 0, moveDur: 0, facing: 4, action: "stand", anim: 0, step: 0,
		target: null, pause: Math.random() * WANDER_PAUSE_MAX_S, home: [tx, ty], comp: null };
	Sprites.preload(b.look, b.creature);
	return b;
}
function placeBodies(tx, ty) {
	const still = state.scene && state.scene.still;
	state.bodies = [newBody(state.as ? { creature: state.as } : { look: $("player-look").value }, tx, ty)];
	if ($("wanderers").checked && !still) WANDERER_KINDS.forEach((k, i) => {
		for (let r = 2; r < 8; r++) {   // the nearest free tile on a ring round the start
			const a = i / WANDERER_KINDS.length * Math.PI * 2, wx = tx + Math.round(Math.cos(a) * r), wy = ty + Math.round(Math.sin(a) * r);
			if (tileFree(wx, wy)) { state.bodies.push(newBody(k, wx, wy)); break; }
		}
	});
}
function player() { return state.bodies[0]; }
function keyVector() {
	let x = 0, y = 0;
	if (state.keys.has("a") || state.keys.has("arrowleft")) x--;
	if (state.keys.has("d") || state.keys.has("arrowright")) x++;
	if (state.keys.has("w") || state.keys.has("arrowup")) y--;
	if (state.keys.has("s") || state.keys.has("arrowdown")) y++;
	return [x, y];
}
// the next tile toward a target: the free neighbour nearest to it (a greedy step, as a click-to-walk preview)
function stepToward(b, tx, ty) {
	let best = null, bestD = Math.hypot(tx - b.tx, ty - b.ty);
	for (let dy = -1; dy <= 1; dy++) for (let dx = -1; dx <= 1; dx++) {
		if (!dx && !dy || !tileFree(b.tx + dx, b.ty + dy)) continue;
		const d = Math.hypot(tx - b.tx - dx, ty - b.ty - dy);
		if (d < bestD - 1e-6) { bestD = d; best = [dx, dy]; }
	}
	return best;
}
function cycleMs(b, action) {
	if (b.kind === "creature") return Sprites.CREATURE[action].ms * Math.max(1, Sprites.creatureFrames(b.creature, action));
	return Sprites.PLAYER[action].ms * Math.max(1, Sprites.playerFrames(b.look, action));
}
function framesOf(b, action) { return b.kind === "creature" ? Sprites.creatureFrames(b.creature, action) : Sprites.playerFrames(b.look, action); }
// a body's next tile step, or null to stand
function nextStep(b) {
	if (b === player()) {
		const [kx, ky] = keyVector();
		if (kx || ky) { b.target = null; return tileFree(b.tx + kx, b.ty + ky) ? [kx, ky] : null; }
	} else if (!b.target && b.pause <= 0) {
		for (let k = 0; k < 8; k++) {
			const tx = b.home[0] + Math.round((Math.random() * 2 - 1) * WANDER_RADIUS_TILES), ty = b.home[1] + Math.round((Math.random() * 2 - 1) * WANDER_RADIUS_TILES);
			if (tileFree(tx, ty)) { b.target = [tx, ty]; break; }
		}
	}
	if (!b.target) return null;
	// a scene walk chains its legs without stopping, so a turn is walked through (and its trail rounds)
	if (b.target[0] === b.tx && b.target[1] === b.ty && b === player() && state.scene && state.scene.phase === "walk" && state.scene.leg < state.scene.walk.length) {
		const S = state.scene, [dx, dy] = S.walk[S.leg++];
		b.target = [S.start[0] + dx, S.start[1] + dy];
	}
	if (b.target[0] === b.tx && b.target[1] === b.ty) { b.target = null; b.pause = WANDER_PAUSE_MIN_S + Math.random() * (WANDER_PAUSE_MAX_S - WANDER_PAUSE_MIN_S); return null; }
	const s = stepToward(b, b.target[0], b.target[1]);
	if (!s) b.target = null;
	return s;
}
function moveBody(b, dt, now) {
	b.px = b.x; b.py = b.y;
	if (!b.from) {
		b.pause -= dt;
		// the step decided ahead (lookahead, so the furrow can round the corner), or a fresh one
		const queued = b.queued;
		b.queued = undefined;
		const s = queued !== undefined ? (queued === QUEUED_STOP ? null : queued) : nextStep(b);
		b.prevDir = b.lastDir && s && b.wasMoving ? b.lastDir : null;
		if (s) {
			b.lastDir = unit(s[0], s[1]);
			b.from = [b.x, b.y]; b.tx += s[0]; b.ty += s[1]; b.move = 0;
			b.action = b.kind === "player" && $("run-mode").checked ? "run" : "walk";
			b.moveDur = cycleMs(b, b.action) / 1000;   // the slide lasts one cycle of the action (entity.cpp begin_slide)
			b.facing = Sprites.facingOf(s[0], s[1]);
		} else if (b.action !== "stand") b.action = "stand";
	}
	b.wasMoving = false;
	if (b.from) {
		// a linear slide between tile centres (entity.cpp move_progress)
		b.move = Math.min(1, b.move + dt / Math.max(1e-3, b.moveDur));
		const toX = b.tx * TILE + TILE / 2, toY = b.ty * TILE + TILE / 2;
		b.x = b.from[0] + (toX - b.from[0]) * b.move; b.y = b.from[1] + (toY - b.from[1]) * b.move;
		// near the tile centre the next step is decided now, so the trail can bend into it
		const L = Math.hypot(toX - b.from[0], toY - b.from[1]);
		if (b.queued === undefined && (1 - b.move) * L <= turnRadius(L)) { const s = nextStep(b); b.queued = s || QUEUED_STOP; }
		if (b.move >= 1) { b.from = null; b.x = toX; b.y = toY; b.wasMoving = true; }
	}
	const tp = trailPoint(b);
	if (!b.tp || b.action === "stand" && !b.from) b.tp = tp;
	// looping actions keep one continuous leg phase across tiles and action changes (entity.cpp start_action)
	const lastStep = b.step, period = (b.kind === "creature" ? Sprites.CREATURE : Sprites.PLAYER)[b.action].ms, n = Math.max(1, framesOf(b, b.action));
	b.anim += dt * 1000;
	b.step = Math.floor(b.anim / period) % n;
	compose(b);
	const shape = legShape(b), from = b.tp;
	b.tp = tp;
	if (!shape || b.action === "stand") return;
	const falls = b.kind === "player" ? Sprites.FOOTFALL_STEPS : [0, n >> 1];   // creatures: the cycle's first and middle frames
	if (b.step !== lastStep && falls.includes(b.step)) footfall(b, shape, now);
	if (from[0] !== tp[0] || from[1] !== tp[1]) trail(b, shape, now, from, tp);
}
// ---- rounded turns (snow.md sect. 5 "Turns are rounded in the trail only") ----
// The body keeps the client's straight tile-to-tile slide; the furrow is pressed along a trail point that, within
// turnRadius of a tile centre where the path turns, follows a quadratic curve from the incoming segment to the outgoing
// one (the next step is decided at that distance, QUEUED_STOP when the body will stop). A reversal stays straight.
const TURN_RADIUS_PX = 22;                 // the bend starts up to 22 px before the corner and ends as far after it (half a step)
const REVERSAL_DOT = -0.5;                 // a turn sharper than 120 deg is not rounded
const QUEUED_STOP = "stop";
function unit(x, y) { const l = Math.hypot(x, y) || 1; return [x / l, y / l]; }
function turnRadius(L) { return Math.min(TURN_RADIUS_PX, L / 2); }
function bend(cx, cy, d1, d2, R, t) {   // the quadratic from (c - d1 R) through the control point c to (c + d2 R), at t
	const ax = cx - d1[0] * R, ay = cy - d1[1] * R, bx = cx + d2[0] * R, by = cy + d2[1] * R, u = 1 - t;
	return [u * u * ax + 2 * u * t * cx + t * t * bx, u * u * ay + 2 * u * t * cy + t * t * by];
}
function rounds(d1, d2) { const dot = d1[0] * d2[0] + d1[1] * d2[1]; return dot < 1 - 1e-6 && dot > REVERSAL_DOT; }
function trailPoint(b) {
	if (!b.from) return [b.x, b.y];
	const toX = b.tx * TILE + TILE / 2, toY = b.ty * TILE + TILE / 2, L = Math.hypot(toX - b.from[0], toY - b.from[1]), R = turnRadius(L);
	const d1 = unit(toX - b.from[0], toY - b.from[1]), left = (1 - b.move) * L, done = b.move * L;
	if (Array.isArray(b.queued) && left <= R) {
		const d2 = unit(b.queued[0], b.queued[1]), Rt = Math.min(R, turnRadius(TILE * Math.hypot(b.queued[0], b.queued[1])));
		if (rounds(d1, d2) && left <= Rt) return bend(toX, toY, d1, d2, Rt, (Rt - left) / (2 * Rt));
	}
	if (b.prevDir && done < R && rounds(b.prevDir, d1)) {
		const Rin = Math.min(turnRadius(L), turnRadius(TILE * Math.hypot(b.prevDir[0] ? 1 : 0, b.prevDir[1] ? 1 : 0)));
		return bend(b.from[0], b.from[1], b.prevDir, d1, Rin, 0.5 + done / (2 * Rin));
	}
	return [b.x, b.y];
}
// the travel direction of a body's current step
function travel(b) {
	if (!b.from) return [0, 1];
	const dx = b.tx * TILE + TILE / 2 - b.from[0], dy = b.ty * TILE + TILE / 2 - b.from[1], l = Math.hypot(dx, dy) || 1;
	return [dx / l, dy / l];
}
// ---- the leg shape (snow.md sect. 5 "The trail takes the shape of the walker's legs") ----
// Per sprite frame, measured once from the composed frame and cached: the opaque pixels of the leg band (the bottom
// LEG_SHARE of the sprite's height above its feet) laid onto the ground (rows squashed by GROUND_SQUASH round the feet
// line), softened into a press (the furrow) and a ridge (the pushed shoulder); plus where the feet touch the ground.
const LEG_SHARE = 0.3;                     // the leg band: the bottom 30 % of a sprite's height above its feet
const MIN_LEG_BAND_PX = 3;
const GROUND_SQUASH = 0.5;                 // a leg band row lands on the ground at half its screen height (a standing leg)
const LEG_ALPHA = 128;                     // an opaque leg pixel
const PRESS_SOFT_PX = 1.5, RIDGE_REACH_PX = 4, RIDGE_GAIN = 1.4, SHAPE_PAD = 6;
const CONTACT_ROWS = 2;                    // the feet: the opaque pixels in the band's bottom 2 rows
const PLAYER_LEG_BAND_PX = 16;             // a player's leg band (body_male: 61 px tall above ~4 px of toes); the sink scale
const shapes = new Map();
function shapeKey(b) { return (b.creature || b.lookName) + "|" + b.action + "|" + b.facing + "|" + b.step + "|gear"; }
function boxBlur1(src, w, h, r) {   // a separable box blur of radius r (px) over a w x h grid, in place
	const tmp = new Float32Array(src.length), k = 1 / (2 * r + 1);
	for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { let s = 0; for (let d = -r; d <= r; d++) { const xx = x + d; if (xx >= 0 && xx < w) s += src[y * w + xx]; } tmp[y * w + x] = s * k; }
	for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) { let s = 0; for (let d = -r; d <= r; d++) { const yy = y + d; if (yy >= 0 && yy < h) s += tmp[yy * w + x]; } src[y * w + x] = s * k; }
	return src;
}
function legShape(b) {
	const key = shapeKey(b);
	if (shapes.has(key)) return shapes.get(key);
	if (b.kind === "creature" ? !Sprites.creatureFrames(b.creature, b.action) : !Sprites.playerFrames(b.look, b.action)) return null;
	const px = (b.legComp || b.comp).getContext("2d").getImageData(0, 0, COMP_W, COMP_H).data, A = (x, y) => px[(y * COMP_W + x) * 4 + 3];
	let top = -1, bottom = -1;
	for (let y = 0; y < COMP_H && top < 0; y++) for (let x = 0; x < COMP_W; x++) if (A(x, y) >= LEG_ALPHA) { top = y; break; }
	for (let y = COMP_H - 1; y >= 0 && bottom < 0; y--) for (let x = 0; x < COMP_W; x++) if (A(x, y) >= LEG_ALPHA) { bottom = y; break; }
	if (top < 0) { shapes.set(key, null); return null; }
	const band = Math.max(MIN_LEG_BAND_PX, Math.round(LEG_SHARE * (Math.min(bottom, COMP_AY) - top))), y0 = bottom - band;
	// the ground grid: band columns, band rows squashed round the feet line (COMP_AY)
	let xmin = COMP_W, xmax = -1;
	for (let y = y0; y <= bottom; y++) for (let x = 0; x < COMP_W; x++) if (A(x, y) >= LEG_ALPHA) { xmin = Math.min(xmin, x); xmax = Math.max(xmax, x); }
	const gy0 = Math.floor((y0 - COMP_AY) * GROUND_SQUASH) - SHAPE_PAD, gy1 = Math.ceil((bottom - COMP_AY) * GROUND_SQUASH) + SHAPE_PAD;
	const w = xmax - xmin + 1 + 2 * SHAPE_PAD, h = gy1 - gy0 + 1, cov = new Float32Array(w * h);
	let cx = 0, cy = 0, cn = 0, cmin = COMP_W, cmax = -1;
	for (let y = y0; y <= bottom; y++) for (let x = xmin; x <= xmax; x++) {
		if (A(x, y) < LEG_ALPHA) continue;
		const gx = x - xmin + SHAPE_PAD, gy = Math.round((y - COMP_AY) * GROUND_SQUASH) - gy0;
		cov[gy * w + gx] = 1;
		if (y > bottom - CONTACT_ROWS) { cx += x; cy += y; cn++; cmin = Math.min(cmin, x); cmax = Math.max(cmax, x); }
	}
	const press = boxBlur1(cov.slice(), w, h, Math.ceil(PRESS_SOFT_PX)), wide = boxBlur1(cov.slice(), w, h, RIDGE_REACH_PX), ridge = new Float32Array(w * h);
	for (let i = 0; i < w * h; i++) { press[i] = SnowCore.ease(press[i] * 2); ridge[i] = Math.max(0, Math.min(1, (wide[i] - press[i] * 0.6) * RIDGE_GAIN)) * (1 - press[i]); }
	const s = { x0: xmin - SHAPE_PAD - COMP_AX, y0: gy0, w, h, press, ridge, band,
		contact: cn ? { x: cx / cn - COMP_AX, y: (cy / cn - COMP_AY) * GROUND_SQUASH, width: Math.max(1, cmax - cmin + 1) } : null };
	shapes.set(key, s);
	return s;
}
// a footprint on a footfall frame, where the leg band touches the ground, its size from the contact, facing travel.
// light snow: every print; inside a trail they still show while the snow is shallow enough to keep a print's shape
function footfall(b, shape, now) {
	if (SnowLayer.flat() || !shape.contact) return;
	const u = SnowLayer.units(b.x, b.y), th = state.look.client.threshold;
	if (u <= 0 || u >= th * DEEP_PRINT_SHARE) return;
	b.prints = (b.prints || 0) + 1;
	if (SnowLayer.footprintsThin() && b.prints % 2) return;
	const [dx, dy] = travel(b), c = shape.contact, half = Math.max(1, Math.min(FOOT_MAX_HALF_PX, c.width / 2));
	SnowLayer.stampFoot(b.x + c.x, b.y + c.y, dx, dy, now, u >= th, half * FOOT_LEN_PER_HALF, half);
}
// deep snow: the leg shape pressed in along the path since the last frame (at most every STAMP_STEP_PX)
function trail(b, shape, now, from, to) {
	if (SnowLayer.flat() || SnowLayer.units(b.x, b.y) < state.look.client.threshold) return;
	const d = Math.hypot(to[0] - from[0], to[1] - from[1]), n = Math.max(1, Math.ceil(d / STAMP_STEP_PX));
	for (let i = 1; i <= n; i++) SnowLayer.stampShape(from[0] + (to[0] - from[0]) * i / n, from[1] + (to[1] - from[1]) * i / n, shape, now);
}
function objectRowAt(o, x) {   // grass_core.js rowAt: an object's depth row at map px column x
	const cols = o.cols;
	if (!cols || !cols.large) return o.y + 0.5;
	const first = (o.x + cols.firstDx) * TILE, c = Math.min(cols.frontDy.length - 1, Math.max(0, Math.floor((x - first) / TILE)));
	return o.y + cols.frontDy[c] + 0.5;
}
// a body's sprite composed on its own offscreen, its anchor (the feet) at (COMP_AX, COMP_AY)
function compose(b) {
	if (!b.comp) { b.comp = document.createElement("canvas"); b.comp.width = COMP_W; b.comp.height = COMP_H; }
	const g = b.comp.getContext("2d");
	g.clearRect(0, 0, COMP_W, COMP_H);
	if (b.kind === "creature") Sprites.drawCreature(g, b.creature, b.action, b.facing, b.step, COMP_AX, COMP_AY);
	else Sprites.drawPlayer(g, b.look, b.action, b.facing, b.step, COMP_AX, COMP_AY);
	// the leg band is measured from the body and worn gear only: never the weapon or shield (snow.md sect. 5)
	if (b.kind === "player" && !shapes.has(shapeKey(b))) {
		if (!b.legComp) { b.legComp = document.createElement("canvas"); b.legComp.width = COMP_W; b.legComp.height = COMP_H; }
		const lg = b.legComp.getContext("2d", { willReadFrequently: true });
		lg.clearRect(0, 0, COMP_W, COMP_H);
		Sprites.drawPlayer(lg, b.look, b.action, b.facing, b.step, COMP_AX, COMP_AY, true);
	}
}
function bodyRect(b) { const x = Math.round(b.x), y = Math.round(b.y); return { x0: x - COMP_AX, y0: y - COMP_AY, x1: x - COMP_AX + COMP_W, y1: y - COMP_AY + COMP_H, x, y }; }
// sinking by the body's own leg band: the local snow over a player's leg band, scaled to this sprite's band, never past it
function sinkOf(b) {
	if (SnowLayer.flat()) return 0;
	const shape = shapes.get(shapeKey(b)), band = shape ? shape.band : PLAYER_LEG_BAND_PX;
	const share = SnowLayer.baseDepth(Math.round(b.x), Math.round(b.y)) * state.look.client.sink / PLAYER_LEG_BAND_PX;
	return Math.round(Math.min(1, share) * band);
}
// one body: its rows above `rowLimit` (screen rows of the composed sprite), less the part sunk into the snow, then the
// objects nearer than it (their depth row past its row) over it again, as the client's draw order does
function drawBody(g, b, clip, rowLimit) {
	const r = bodyRect(b), sx = r.x0 - clip.x, sy = r.y0 - clip.y;
	if (sx > clip.w || sy > clip.h || sx + COMP_W < 0 || sy + COMP_H < 0) return;
	const sink = sinkOf(b), bottom = Math.min(rowLimit, COMP_AY + SPRITE_BOTTOM_PX - sink);
	if (bottom <= 0) return;
	g.drawImage(b.comp, 0, 0, COMP_W, bottom, sx, sy, COMP_W, bottom);
	if (sink > 0 && rowLimit > COMP_AY) {
		g.fillStyle = "rgba(" + SnowLayer.SNOW_RGB.join(",") + ",0.9)";
		const shape = shapes.get(shapeKey(b)), half = shape && shape.contact ? Math.max(2, shape.w / 2 - SHAPE_PAD) : 7;
		g.beginPath(); g.ellipse(sx + COMP_AX, sy + bottom, half, Math.min(FRINGE_H, half / 2), 0, 0, Math.PI * 2); g.fill();
	}
	const row = b.y / TILE;
	for (const o of GrassSim.objectsIn({ x0: r.x0, y0: r.y0, x1: r.x1, y1: r.y0 + bottom })) {
		if (objectRowAt(o, b.x) <= row) continue;
		g.save(); g.beginPath(); g.rect(sx, sy, COMP_W, bottom); g.clip();
		SnowLayer.drawObject(g, o, clip.x, clip.y);
		g.restore();
	}
}
// before the blades: every body whole (back to front); after them, each body again above its feet line less the grass
// look's feet_cover, so grass covers the feet up to feet_cover px as the client draws it (grass_gpu.h feet_cover_px)
function feetCover() { const g = state.summary.grass_look.globals || {}; return g.feet_cover != null ? g.feet_cover : DEFAULT_FEET_COVER_PX; }
function sortedBodies() { return [...state.bodies].sort((p, q) => p.y - q.y); }
function drawBodiesUnder(g, clip) { for (const b of sortedBodies()) drawBody(g, b, clip, COMP_H); }
function drawBodiesOver(g, clip) { const limit = COMP_AY - Math.round(feetCover()); for (const b of sortedBodies()) drawBody(g, b, clip, limit); }

// ---- the frame ----
const game = $("game"), gctx = game.getContext("2d");
let gameClip = null;
// a context that draws the snow layer just before the blades (sim.js draws them with the only 3-argument drawImage), or at
// restore() when no blades are drawn; everything else goes straight to the real context
function snowContext(real, layer, under) {
	let done = false;
	const drawSnow = () => { if (!done) { done = true; real.drawImage(layer, 0, 0); under(real); } };
	return new Proxy(real, {
		get(t, k) {
			if (k === "drawImage") return (...a) => { if (a.length === 3) drawSnow(); return t.drawImage(...a); };
			if (k === "restore") return () => { drawSnow(); return t.restore(); };
			const v = t[k];
			return typeof v === "function" ? v.bind(t) : v;
		},
		set(t, k, v) { t[k] = v; return true; },
	});
}
function clipAround(x, y) {
	const d = state.data, W = d.w * TILE, H = d.h * TILE, w = Math.min(VIEW_W, W), h = Math.min(VIEW_H, H);
	return { x: Math.max(0, Math.min(W - w, Math.round(x - w / 2))), y: Math.max(0, Math.min(H - h, Math.round(y - h / 2))), w, h };
}
// the cap editor's view in the game view ("Follow editor"): the same part of the same placed instance, at the editor's zoom.
// The clip is the region the editor shows (in world px, nearest-neighbour via the canvas' pixelated CSS scale); it is held
// between a smallest size (the game view's zoom-in limit) and the largest the panel shows at its minimum scale
const FOLLOW_MIN_W = 160, FOLLOW_MIN_H = 120, FOLLOW_MAX_PX = 2048;
function followClip() {
	const f = state.focus, r = state.camera && f && CapsEditor.follow() ? CapsEditor.region() : null, o = r && r.d === f.d ? placementsOf(f.d)[f.i] : null;
	if (!o) { followNote(""); return null; }
	const d = state.data, box = $("game-box");
	let w = r.w, h = r.h, why = "";
	const room = Math.min(FOLLOW_MAX_PX, box.clientWidth / GAME_MIN_SCALE || FOLLOW_MAX_PX), roomH = Math.min(FOLLOW_MAX_PX, box.clientHeight / GAME_MIN_SCALE || FOLLOW_MAX_PX);
	const shrink = Math.min(1, room / w, roomH / h);
	if (shrink < 1) { w *= shrink; h *= shrink; why = "zoomed-out limit"; }
	const grow = Math.max(1, FOLLOW_MIN_W / w, FOLLOW_MIN_H / h);
	if (grow > 1) { w *= grow; h *= grow; why = "zoomed-in limit"; }
	const W = d.w * TILE, H = d.h * TILE;
	w = Math.min(W, Math.max(1, Math.round(w))); h = Math.min(H, Math.max(1, Math.round(h)));
	const x = o.x * TILE + o.frame.pivot_x + r.cx, y = o.y * TILE + o.frame.pivot_y + r.cy;
	followNote(why ? "game view follows the editor, held at its " + why + " (the editor shows more or less than the game view)" : "");
	return { x: Math.max(0, Math.min(W - w, Math.round(x - w / 2))), y: Math.max(0, Math.min(H - h, Math.round(y - h / 2))), w, h };
}
function followNote(text) {
	if (state.followNote === text) return;
	state.followNote = text;
	if (text) setStatus(text); else if ($("status").textContent.startsWith("game view follows")) setStatus("");
}
const GAME_MIN_SCALE = 0.25, GAME_SCALE_STEP = 4;   // the game view shrinks to fit a narrow side panel, in quarter steps
function fitCanvas(clip) {
	if (game.width !== clip.w || game.height !== clip.h) { game.width = clip.w; game.height = clip.h; }
	const box = $("game-box"), fitK = Math.min(box.clientWidth / clip.w, box.clientHeight / clip.h);
	const k = Math.max(GAME_MIN_SCALE, fitK >= 1 ? Math.floor(fitK * GAME_SCALE_STEP) / GAME_SCALE_STEP : fitK);
	const cw = Math.floor(clip.w * k) + "px", ch = Math.floor(clip.h * k) + "px";
	if (game.style.width !== cw) { game.style.width = cw; game.style.height = ch; }
}
function tick(now) {
	requestAnimationFrame(tick);
	if (!GrassSim.ready() || !state.look) return;
	const t0 = performance.now(), dt = state.fixedDt || Math.min(0.1, state.lastT ? (now - state.lastT) / 1000 : 0);
	state.simMs = (state.simMs || 0) + dt * 1000;   // the scene clock (fixeddt= makes captures evenly spaced in game time)
	state.lastT = now;
	runClock(dt);
	const se = season(), c = state.look.client, intensity = Number($("intensity").value);
	const p = player();
	for (const b of state.bodies) moveBody(b, dt, now);
	const clip = followClip() || (state.camera ? clipAround(state.camera.x, state.camera.y) : clipAround(p.x, p.y));
	gameClip = clip;
	if (!state.shaft) {
		const p = player(), a = state.shaftAt;
		state.shaft = a && p ? { x: p.x + a[0] * TILE, y: p.y + a[1] * TILE } : { x: clip.x + clip.w * 0.5, y: clip.y + clip.h * 0.5 };
	}
	// the thin blanket grows with the map's snow depth, to its full depth once the depth reaches the peak hold level
	const blanket = c.blanket * Math.min(1, se.level / Math.max(SNOW_EPSILON, state.look.server.peak_depth));
	SnowLayer.setParams(se.level, c, intensity, Number($("theta").value), !$("moon").checked,
		$("shaft").checked ? { x: state.shaft.x, y: state.shaft.y, width: Number($("shaft-w").value) } : null, blanket);
	requestBake(se.level, false);
	CapsEditor.draw(false);
	// full width: the editor has the page; the game view pauses (the clock still runs)
	if (mainEl.classList.contains("wide") && !state.scene) { showClock(se); return; }
	GrassSim.setView(clip.x + clip.w / 2, clip.y + clip.h / 2);
	fitCanvas(clip);
	const layer = SnowLayer.compose(clip, now);
	const view = { blades: $("blades").checked, quality: "standard", scale: { sx: 1, sy: 1 }, vis: null, displace: false, night: false, gpu: !CPU_BLADES, overlays: {} };
	const stats = GrassSim.frame(snowContext(gctx, layer, (g) => drawBodiesUnder(g, clip)), now / 1000, simLook(), view, clip);
	drawBodiesOver(gctx, clip);
	// snowfall over the world, before the night tint (snow.md sect. 6: lit by the light layer, dim at night)
	const falling = $("snowing").checked && se.inSeason;
	Snowfall.step(falling ? dt : 0, clip, falling ? Number($("precip").value) : 0, intensity);
	const flakes = falling && $("snowfall").checked ? Snowfall.draw(gctx, clip, Number($("theta").value), $("moon").checked ? MOON_GLINT : 1) : 0;
	if ($("moon").checked) {
		gctx.globalCompositeOperation = "multiply";
		gctx.fillStyle = "rgb(" + SUN_FILL.map((s, i) => Math.round(s * (1 - NIGHT_AMOUNT) + MOON_FILL[i] * NIGHT_AMOUNT)).join(",") + ")";
		gctx.fillRect(0, 0, clip.w, clip.h);
		gctx.globalCompositeOperation = "source-over";
	}
	const tg = performance.now();
	const rects = state.bodies.map(b => ({ x0: b.x - BODY_HALF_W, x1: b.x + BODY_HALF_W, y0: b.y - BODY_TALL, y1: b.y + SPRITE_BOTTOM_PX }));
	const glints = SnowLayer.drawGlints(gctx, clip, now, (x, y) => rects.some(r => x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1));
	const glintMs = performance.now() - tg;
	state.perf.push({ total: performance.now() - t0, snow: SnowLayer.stats.ms, glint: glintMs, blades: stats ? stats.ms : 0 });
	if (state.perf.length > PERF_WINDOW) state.perf.shift();
	if (!(Math.floor(now / 250) % 2) || !tick.shown) { showClock(se); showCost(intensity, glints, flakes); tick.shown = true; }
	highlightCap(gctx, clip);
	rememberPlace(p);
	if (state.scene) runScene(now);
}
// the object open in the cap editor, in play: the game view centres on one of its placements (prev / next cycle them) and a
// soft pulsing glow follows its silhouette (a ring just outside the art's alpha, never a box)
const RING_PX = 2, RING_RGB = [127, 178, 230], PULSE_MS = 1400, PULSE_MIN = 0.35, PULSE_MAX = 0.8;
const rings = new Map();
function ringOf(d) {
	if (rings.has(d)) return rings.get(d);
	const art = SnowLayer.artOf(d);
	let c = null;
	if (art) {
		const w = art.w + 2 * RING_PX, h = art.h + 2 * RING_PX, A = (x, y) => (x >= 0 && y >= 0 && x < art.w && y < art.h ? art.px[(y * art.w + x) * 4 + 3] : 0);
		c = el("canvas", { width: w, height: h });
		const g = c.getContext("2d"), img = g.createImageData(w, h);
		for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
			const ax = x - RING_PX, ay = y - RING_PX;
			if (A(ax, ay)) continue;
			let near = RING_PX + 1;
			for (let dy = -RING_PX; dy <= RING_PX; dy++) for (let dx = -RING_PX; dx <= RING_PX; dx++) if (A(ax + dx, ay + dy)) near = Math.min(near, Math.max(Math.abs(dx), Math.abs(dy)));
			if (near > RING_PX) continue;
			const q = (y * w + x) * 4;
			img.data[q] = RING_RGB[0]; img.data[q + 1] = RING_RGB[1]; img.data[q + 2] = RING_RGB[2]; img.data[q + 3] = 255 * (1 - (near - 1) / RING_PX);
		}
		g.putImageData(img, 0, 0);
	}
	rings.set(d, c);
	return c;
}
function placementsOf(d) { return state.data ? state.data.objects.filter(o => o.d === d) : []; }
// centre the game view on placement i of display id d (wrapping), or say it is placed nowhere on this map
function focusCap(d, i) {
	const list = placementsOf(d);
	state.focus = { d, i: 0, n: list.length };
	if (!list.length) { $("cap-inst-out").textContent = "not placed on " + state.map; return; }
	const k = ((i % list.length) + list.length) % list.length, o = list[k];
	state.focus.i = k;
	state.camera = { x: o.x * TILE + o.frame.pivot_x + o.frame.w / 2, y: o.y * TILE + o.frame.pivot_y + o.frame.h / 2 };
	$("cap-inst-out").textContent = (k + 1) + " of " + list.length + "  (" + o.x + ", " + o.y + ")";
}
$("btn-inst-prev").addEventListener("click", () => { if (state.focus) focusCap(state.focus.d, state.focus.i - 1); });
$("btn-inst-next").addEventListener("click", () => { if (state.focus) focusCap(state.focus.d, state.focus.i + 1); });
function highlightCap(g, clip) {
	const d = CapsEditor.current(), ring = d && !state.scene ? ringOf(d) : null;
	if (!ring) return;
	g.save();
	g.globalAlpha = PULSE_MIN + (PULSE_MAX - PULSE_MIN) * (0.5 + 0.5 * Math.sin(performance.now() / PULSE_MS * Math.PI * 2));
	for (const o of placementsOf(d)) {
		const x = o.x * TILE + o.frame.pivot_x - clip.x - RING_PX, y = o.y * TILE + o.frame.pivot_y - clip.y - RING_PX;
		if (x > clip.w || y > clip.h || x + ring.width < 0 || y + ring.height < 0) continue;
		g.drawImage(ring, x, y);
	}
	g.restore();
}
function showCost(intensity, glints, flakes) {
	const n = state.perf.length || 1, avg = (k) => state.perf.reduce((a, s) => a + s[k], 0) / n, st = SnowLayer.stats;
	const T = SnowLayer.tier(), K = SnowLayer.constants;
	$("intensity-out").textContent = fmt(intensity);
	$("intensity-tier").textContent = T.flat ? "flat lit pass (under " + K.FLAT_BELOW + "): hard caps, no disturbance, trails or sinking; sparse glints"
		: "drift " + T.texel + " px texels, disturbance " + T.field + " px texels" + (intensity < K.FOOTPRINT_THIN_BELOW ? ", every 2nd footprint, thin trails" : "")
		+ (intensity < K.GLINT_BLOOM_FROM ? ", no bloom" : "") + (intensity < K.GLINT_CROSS_FROM ? ", plain glints" : "");
	$("cost").textContent = "browser (this tab, CPU side; not a game measurement), mean of " + n + " frames:\n frame " + fmt(avg("total"), 1) + " ms = snow layer " + fmt(avg("snow"), 1)
		+ " + glints " + fmt(avg("glint"), 1) + " + blades " + fmt(avg("blades"), 1) + " (" + (CPU_BLADES ? "CPU" : "WebGL2 submit") + ")\n snow: " + st.chunks + " chunks, " + st.blocks + " disturbed blocks, "
		+ glints + " glints lit, " + flakes + " flakes drawn" + (st.pending ? ", " + st.pending + " chunks pending" : "") + (GrassSim.baking() ? ", grass baking " + GrassSim.baking() : "");
	const p = player(), u = SnowLayer.units(p.x, p.y);
	$("game-out").textContent = "tile " + Math.floor(p.x / TILE) + "," + Math.floor(p.y / TILE) + "  snow here " + fmt(u) + (u > 0 ? (u < state.look.client.threshold ? " (light: footprints)" : " (deep: trail)") : " (none)")
		+ (SnowLayer.onGrass(Math.round(p.x), Math.round(p.y)) ? "  on grass" : "");
}
function rememberPlace(p) {
	const tx = Math.floor(p.x / TILE), ty = Math.floor(p.y / TILE);
	if (rememberPlace.at === state.map + tx + "," + ty) return;
	rememberPlace.at = state.map + tx + "," + ty;
	if (document.activeElement !== $("go-x") && document.activeElement !== $("go-y")) { $("go-x").value = tx; $("go-y").value = ty; }
	try { localStorage.setItem(PLACE_KEY, JSON.stringify({ map: state.map, x: tx, y: ty })); } catch (e) { /* storage blocked */ }
}

// ---- input ----
const typing = () => { const a = document.activeElement; return a && (a.tagName === "INPUT" && a.type !== "range" && a.type !== "checkbox" || a.tagName === "SELECT"); };
window.addEventListener("keydown", (e) => {
	const k = e.key.toLowerCase();
	if (typing() || e.ctrlKey || e.altKey) return;
	// page keys: L folds the object list, M gives the editor the full width
	if (k === "l") { foldList(!mainEl.classList.contains("list-folded")); return; }
	if (k === "m") { setWide(!mainEl.classList.contains("wide")); return; }
	// over the editor its own hotkeys (B / W / S ...) win; WASD steers only off it
	if (CapsEditor.hot() || !["w", "a", "s", "d", "arrowleft", "arrowright", "arrowup", "arrowdown"].includes(k)) return;
	state.keys.add(k); e.preventDefault();
	state.camera = null;   // steering hands the view back to the body
});
window.addEventListener("keyup", (e) => state.keys.delete(e.key.toLowerCase()));
window.addEventListener("blur", () => state.keys.clear());
function gamePoint(e) {
	const r = game.getBoundingClientRect();
	return [gameClip.x + (e.clientX - r.left) * gameClip.w / r.width, gameClip.y + (e.clientY - r.top) * gameClip.h / r.height];
}
game.addEventListener("mousedown", (e) => {
	if (!gameClip) return;
	const [x, y] = gamePoint(e);
	if (e.altKey) { const o = GrassSim.coverAt(Math.round(x), Math.round(y)); if (o) CapsEditor.select(o.d); e.preventDefault(); return; }
	if (e.shiftKey) { state.shaft = { x, y }; return; }
	if (state.camera) { state.camera = null; placeBodies(Math.floor(x / TILE), Math.floor(y / TILE)); return; }   // a click on a shown object's view puts the body there
	player().target = [Math.floor(x / TILE), Math.floor(y / TILE)];
});
$("go-form").addEventListener("submit", (e) => {
	e.preventDefault();
	const x = Number($("go-x").value), y = Number($("go-y").value);
	if (Number.isFinite(x) && Number.isFinite(y)) placeBodies(x, y);
});
$("map").addEventListener("change", () => loadMap($("map").value).catch(err => setStatus(err.message, "error")));
$("wanderers").addEventListener("change", () => { const p = player(); placeBodies(p.tx, p.ty); });
$("player-look").addEventListener("change", () => { const p = player(); p.lookName = $("player-look").value; p.look = PLAYER_LOOKS[p.lookName]; Sprites.preload(p.look, null); });
// scrubbing the date forward lives through the days in between (no snowfall unless snowing is on); backward only moves
// the calendar (the depth stays)
$("date").addEventListener("input", () => {
	const to = Number($("date").value), days = (to - Math.floor(state.doy) + 365) % 365;
	if (days > 0 && days < SCRUB_MAX_DAYS) advance(days * HOURS_PER_DAY, $("snowing").checked, Number($("precip").value));
	state.doy = to;
});
// the depth slider sets the settled snow directly (a test shortcut; the clock is how snow normally arrives)
$("depth").addEventListener("input", () => { const v = Number($("depth").value); state.held = Math.min(v, season().hold); state.extra = v - state.held; });
$("btn-bare").addEventListener("click", () => { state.held = 0; state.extra = 0; state.sim = null; });
$("btn-sim").addEventListener("click", () => {
	state.held = 0; state.extra = 0; state.doy = SIM_START_DOY; state.sim = { left: 0, precip: 0 };
	if (Number($("speed").value) < SIM_MIN_SPEED) $("speed").value = String(SIM_MIN_SPEED);
	$("run").checked = true;
});
$("btn-save-look").addEventListener("click", () => saveLook(false));
$("btn-add-look").addEventListener("click", () => saveLook(true));
$("btn-defaults").addEventListener("click", () => { state.look = cloneLook(state.summary.defaults); state.dirtyLook = true; syncSliders(); lookNote(); });
$("preset").addEventListener("change", async () => {
	const i = Number($("preset").value);
	if (i < 0) return;
	if (state.dirtyLook && !confirm("Drop the unsaved look edits?")) { $("preset").value = String(state.looks.active); return; }
	try { await api("/api/looks/active", { index: i, revision: state.looks.revision }); } catch (err) { lookNote(err.message); }
	applyLooks(await api("/api/looks"), true);
});
for (const id of ["theta", "shaft-w"]) $(id).addEventListener("input", () => { $(id + "-out").textContent = $(id).value; });
for (const id of ["bald-on", "bald"]) $(id).addEventListener("input", () => { $("bald-out").textContent = $("bald").value; requestBake(season().level); });
$("btn-capture").addEventListener("click", () => capture($("capture-name").value.trim().toLowerCase(), true).then(r => setStatus("saved " + r.path)).catch(err => setStatus(err.message, "error")));

// ---- the page shell: the grass painter's splitters, a foldable object list, and a full-width editor ----
// Each splitter sets a CSS variable on <main>; a double-click removes it (the stylesheet default comes back). Sizes are per
// viewer in localStorage; the page works the same when storage is blocked.
const SPLIT_DRAG_MIN_PX = 3, SPLIT_STEP_PX = 20, CENTRE_MIN_PX = 360, LIST_MIN_PX = 150, SIDE_MIN_PX = 260, GAME_MIN_PX = 120, PROPS_MIN_PX = 120;
const LIST_FOLD_KEY = "snow_painter.list_folded", WIDE_KEY = "snow_painter.wide";
const widthOf = (id) => $(id).getBoundingClientRect().width, heightOf = (id) => $(id).getBoundingClientRect().height;
const SPLITS = [
	{ bar: "split-left", prop: "--list", axis: "x", sign: 1, key: "snow_painter.split.list", size: () => widthOf("list-panel"),
		limits: () => [LIST_MIN_PX, mainEl.clientWidth - widthOf("side-panel") - widthOf("split-left") * 2 - CENTRE_MIN_PX] },
	{ bar: "split-right", prop: "--side", axis: "x", sign: -1, key: "snow_painter.split.side", size: () => widthOf("side-panel"),
		limits: () => [SIDE_MIN_PX, mainEl.clientWidth - widthOf("list-panel") - widthOf("split-right") * 2 - CENTRE_MIN_PX] },
	{ bar: "split-side", prop: "--game-height", axis: "y", sign: 1, key: "snow_painter.split.game", size: () => heightOf("game-panel"),
		limits: () => [GAME_MIN_PX, heightOf("side-panel") - heightOf("split-side") - PROPS_MIN_PX] },
];
function remember(key, value) { try { if (value === null) localStorage.removeItem(key); else localStorage.setItem(key, value); } catch (e) { /* storage blocked */ } }
function recall(key) { try { return localStorage.getItem(key); } catch (e) { return null; } }
function setSplit(s, px, keep) {
	const [low, high] = s.limits(), v = Math.round(Math.min(Math.max(low, high), Math.max(low, px)));
	mainEl.style.setProperty(s.prop, v + "px");
	if (keep) remember(s.key, String(v));
}
for (const s of SPLITS) {
	const bar = $(s.bar);
	let drag = null;
	const at = (ev) => (s.axis === "x" ? ev.clientX : ev.clientY);
	bar.addEventListener("pointerdown", (ev) => {
		if (s.bar === "split-left" && mainEl.classList.contains("list-folded")) return;
		drag = { at: at(ev), size: s.size(), moved: false }; bar.setPointerCapture(ev.pointerId); bar.classList.add("dragging"); ev.preventDefault();
	});
	bar.addEventListener("pointermove", (ev) => {
		if (!drag || (Math.abs(at(ev) - drag.at) < SPLIT_DRAG_MIN_PX && !drag.moved)) return;
		drag.moved = true;
		setSplit(s, drag.size + s.sign * (at(ev) - drag.at), false);
	});
	const end = () => { if (!drag) return; const moved = drag.moved; drag = null; bar.classList.remove("dragging"); if (moved) setSplit(s, s.size(), true); };
	bar.addEventListener("pointerup", end); bar.addEventListener("pointercancel", end);
	bar.addEventListener("dblclick", () => { mainEl.style.removeProperty(s.prop); remember(s.key, null); });
	bar.addEventListener("keydown", (ev) => {
		const back = s.axis === "x" ? "ArrowLeft" : "ArrowUp", fwd = s.axis === "x" ? "ArrowRight" : "ArrowDown";
		const d = ev.key === back ? -SPLIT_STEP_PX : ev.key === fwd ? SPLIT_STEP_PX : 0;
		if (!d) return;
		ev.preventDefault(); ev.stopPropagation();
		setSplit(s, s.size() + s.sign * d, true);
	});
}
for (const s of SPLITS) { const v = Number(recall(s.key)); if (v > 0) setSplit(s, v, false); }
window.addEventListener("resize", () => { for (const s of SPLITS) if (mainEl.style.getPropertyValue(s.prop)) setSplit(s, s.size(), false); });
function foldList(folded) {
	mainEl.classList.toggle("list-folded", folded);
	const b = $("btn-list"); b.innerHTML = folded ? "&raquo;" : "&laquo;"; b.setAttribute("aria-expanded", String(!folded));
	remember(LIST_FOLD_KEY, folded ? "1" : null);
}
function setWide(on) {
	mainEl.classList.toggle("wide", on);
	$("btn-wide").setAttribute("aria-pressed", String(on));
	remember(WIDE_KEY, on ? "1" : null);
}
$("btn-list").addEventListener("click", () => foldList(!mainEl.classList.contains("list-folded")));
$("btn-wide").addEventListener("click", () => setWide(!mainEl.classList.contains("wide")));
if (recall(LIST_FOLD_KEY)) foldList(true);
if (recall(WIDE_KEY)) setWide(true);

// ---- caps ----
function capObjects() {
	const counts = new Map();
	for (const o of state.data.objects) {
		const e = counts.get(o.d) || { d: o.d, category_name: o.category_name, w: o.frame.w, h: o.frame.h, count: 0 };
		e.count++; counts.set(o.d, e);
	}
	CapsEditor.setObjects([...counts.values()].sort((a, b) => b.w * b.h - a.w * a.h));
}
function setCaps(view) {
	state.capsRevision = view.revision;
	state.caps = new Map(view.caps.filter(c => c.rle).map(c => [c.display_id, CapsEditor.decode(c.rle, c.w * c.h)]));
	state.bank = new Map(view.caps.filter(c => c.bank_shade != null).map(c => [c.display_id, c.bank_shade]));
	SnowLayer.setCaps(state.caps);
	if (SnowLayer.setBankShades) SnowLayer.setBankShades(state.bank, CapsEditor.DEFAULT_BANK_SHADE);
}
// art for any display id: placed ones are loaded with the map; others are fetched on demand
async function ensureArt(d) {
	if (!(d in state.frames)) state.frames[d] = await loadImage("/api/frame/" + d + ".png");
	return !!state.frames[d] && !!SnowLayer.artOf(d);
}
CapsEditor.init({
	artOf: (d) => SnowLayer.artOf(d), frameImage: (d) => state.frames[d], savedValues: (d) => state.caps.get(d) || null, hasCap: (d) => state.caps.has(d),
	savedBank: (d) => (state.bank.has(d) ? state.bank.get(d) : CapsEditor.DEFAULT_BANK_SHADE), ensureArt,
	level: () => season().level, capEdge: () => state.look.client.cap_edge, hard: () => SnowLayer.flat(),
	// the unsaved mask in the game view, live; null = no cap
	// rect: the art px changed since the last preview (the scene patches only those columns); rendered: the editor's whole
	// render of this mask, which the scene copies when its depth and look match
	preview: (d, values, range, rect, rendered) => SnowLayer.setCap(d, values && values.some(v => v) ? values : null, range, rect, rendered),
	previewBank: (d, v) => { if (SnowLayer.setBankShade) SnowLayer.setBankShade(d, v); },
	focus: (d) => focusCap(d, 0),
	save: async (d, w, h, rle, bank) => {
		const r = await api("/api/caps/save", { display_id: d, w, h, rle, bank_shade: bank, revision: state.capsRevision });
		setCaps(await api("/api/caps")); capObjects();
		return r.revision;
	},
	clear: async (d) => { await api("/api/caps/clear", { display_id: d, revision: state.capsRevision }); setCaps(await api("/api/caps")); capObjects(); },
});

// ---- capture: the game view at 2x (nearest), with the cap editor's view beside it when one is open ----
// crop = x,y,w,h in game view px (a proof shows only what it is about, so the screenshots folder stays small)
const CAPTURE_SCALE = 2, CAPTION_H = 22, GAP = 8;
async function capture(name, withCaps, caption) {
	if (!/^[a-z0-9_-]{1,48}$/.test(name)) throw new Error("capture name: 1-48 of a-z 0-9 _ -");
	const capC = withCaps && CapsEditor.current() ? CapsEditor.snapshot() : null;
	const q = new URLSearchParams(location.search), crop = q.has("crop") ? q.get("crop").split(",").map(Number) : [0, 0, game.width, game.height];
	const scale = q.has("cscale") ? Number(q.get("cscale")) : CAPTURE_SCALE, noGame = q.get("capgame") === "0";
	const gw = noGame ? 0 : crop[2] * scale, gh = noGame ? 0 : crop[3] * scale;
	const W = Math.max(1, gw + (capC ? (noGame ? 0 : GAP) + capC.width : 0)), H = Math.max(gh, capC ? capC.height : 0) + CAPTION_H;
	const c = el("canvas", { width: W, height: H }), g = c.getContext("2d");
	g.fillStyle = "#14181f"; g.fillRect(0, 0, W, H);
	g.imageSmoothingEnabled = false;
	if (!noGame) g.drawImage(game, crop[0], crop[1], crop[2], crop[3], 0, CAPTION_H, gw, gh);
	if (capC) g.drawImage(capC, noGame ? 0 : gw + GAP, CAPTION_H);
	const se = season();
	g.fillStyle = "#d7dde8"; g.font = "13px Consolas, monospace"; g.textBaseline = "middle";
	g.fillText(caption || (state.map + " " + dateLabel(state.doy) + "  level " + fmt(se.level) + "  intensity " + fmt($("intensity").value) + "  " + ($("moon").checked ? "moon" : "sun")
		+ (capC ? "  |  cap " + CapsEditor.current() + " at depth " + $("cap-depth-out").textContent : "") + ""), 6, CAPTION_H / 2);
	return api("/api/capture", { name, png: c.toDataURL("image/png") });
}

// ---- scenes: URL-driven states for proof captures (map, x, y, date=MM-DD, acc, intensity, moon, theta, walk=dx,dy;...
// tiles relative to the start, still=1 (no wanderers), cap=<display id>, capdepth, shots=ms,ms (after the walk), capture=name) ----
function parseScene() {
	const q = new URLSearchParams(location.search);
	if (!q.has("capture") && !q.has("walk") && !q.has("cap")) return null;
	return { capture: q.get("capture"), walk: (q.get("walk") || "").split(";").filter(Boolean).map(s => s.split(",").map(Number)), shots: (q.get("shots") || "0").split(",").map(Number),
		cap: Number(q.get("cap") || 0), capdepth: q.has("capdepth") ? Number(q.get("capdepth")) : null, still: q.get("still") === "1", phase: "settle", leg: 0, t: 0, shot: 0, caption: q.get("caption") };
}
function applySceneParams() {
	const q = new URLSearchParams(location.search);
	if (q.has("date")) { const [m, d] = q.get("date").split("-").map(Number); state.doy = SnowCore.dayOfYear(m, d); }
	// depth=: the snow on the ground at the start (default bare); hold=1 puts it all in the settled share
	if (q.has("depth")) { const v = Number(q.get("depth")), hold = season().hold; state.held = Math.min(v, hold); state.extra = v - state.held; }
	if (q.has("intensity")) $("intensity").value = q.get("intensity");
	if (q.has("moon")) $("moon").checked = q.get("moon") === "1";
	if (q.has("theta")) $("theta").value = q.get("theta");
	if (q.has("blades")) $("blades").checked = q.get("blades") === "1";
	if (q.has("shaft")) $("shaft").checked = q.get("shaft") === "1";
	if (q.has("bald")) { $("bald-on").checked = true; $("bald").value = q.get("bald"); }
	if (q.has("snowing")) $("snowing").checked = q.get("snowing") === "1";
	if (q.has("precip")) $("precip").value = q.get("precip");
	if (q.has("speed")) $("speed").value = q.get("speed");
	if (q.has("look")) $("player-look").value = q.get("look");
	if (q.has("fixeddt")) state.fixedDt = Number(q.get("fixeddt"));   // seconds of game time per frame, for motion captures
	if (q.has("as")) state.as = q.get("as");   // the steerable body is this creature (a proof of its leg-shaped trail)
	if (q.has("runmode")) $("run-mode").checked = q.get("runmode") === "1";
	if (q.has("snowfall")) $("snowfall").checked = q.get("snowfall") === "1";
	// shaftx / shafty: the shaft's centre in tiles relative to the start tile (the default is the view's centre)
	if (q.has("shaftx")) state.shaftAt = [Number(q.get("shaftx")), Number(q.get("shafty") || 0)];
	// look.<key>=v: one look value for this scene (before/after proofs from one build, e.g. look.bank_height=0)
	for (const [k, v] of q) {
		if (!k.startsWith("look.")) continue;
		const key = k.slice(5), group = key in state.look.client ? "client" : key in state.look.server ? "server" : null;
		if (group) { state.look[group][key] = Number(v); state.dirtyLook = true; }
	}
	if (q.has("nocaps")) SnowLayer.setCaps(new Map());   // the "before caps" view
}
const SCENE_SETTLE_MS = 600;
function runScene(now) {
	const S = state.scene;
	if (S.phase === "settle") {
		if (GrassSim.baking() || SnowLayer.stats.pending || Sprites.pending() || state.bakeTimer && state.bakeKey !== JSON.stringify(snowOpts(season().level))) { S.t = now; return; }
		if (now - S.t < SCENE_SETTLE_MS) return;
		const p = player(); S.start = [p.tx, p.ty]; S.phase = "walk";
	}
	if (S.phase === "walk") {
		const p = player();
		if (S.leg < S.walk.length) {
			if (!p.target) { const [dx, dy] = S.walk[S.leg]; p.target = [S.start[0] + dx, S.start[1] + dy]; S.leg++; }
			return;
		}
		if (p.target || p.from) return;
		S.phase = "shoot"; S.t = state.simMs;
	}
	if (S.phase === "shoot") {
		if (S.shot >= S.shots.length) { S.phase = "done"; document.title = "done"; return; }
		if (state.simMs - S.t < S.shots[S.shot]) return;
		const name = S.capture + (S.shots.length > 1 ? "_" + S.shots[S.shot] : "");
		const ms = S.shots[S.shot];
		S.shot++;
		if (S.capture) capture(name, !!S.cap, S.caption ? S.caption + (S.shots.length > 1 ? "  (+" + ms + " ms after the walk)" : "") : null).then(r => setStatus("saved " + r.path)).catch(err => setStatus(err.message, "error"));
	}
}

// cap=<display id> opens it in the editor; capdepth, capmode (rendered | values | art), capview (fit or a scale) with capcx /
// capcy (the art px at the view's centre), wide=1 (the editor full width) make an editor proof reproducible
async function openCapFromUrl(q) {
	if (q.has("wide")) setWide(q.get("wide") === "1");
	const d = Number(q.get("cap") || 0);
	if (!d || !await ensureArt(d)) return;
	CapsEditor.select(d);
	if (q.has("capdepth")) CapsEditor.setDepth(Number(q.get("capdepth")));
	if (q.has("capmode")) CapsEditor.setMode(q.get("capmode"));
	const v = q.get("capview");
	if (v && v !== "fit") { const art = SnowLayer.artOf(d); CapsEditor.setView(Number(v), Number(q.get("capcx") || art.w / 2), Number(q.get("capcy") || art.h / 2)); }
}

// ---- live refresh: script changes show a banner; another tab's caps or look saves are followed ----
async function poll() {
	try {
		const h = await api("/api/health");
		const old = state.health;
		state.health = h;
		if (old && old.scripts !== h.scripts) { const b = $("banner"); b.hidden = false; b.textContent = "scripts changed: reload the page"; }
		if (old && h.caps !== state.capsRevision) { setCaps(await api("/api/caps")); capObjects(); }
		if (old && JSON.stringify(old.looks) !== JSON.stringify(h.looks)) {
			const v = await api("/api/looks");
			applyLooks(v, !state.dirtyLook);
			if (state.dirtyLook) lookNote("the file changed outside the painter; pick the preset again to reload it");
		}
	} catch (e) { /* the server is restarting */ }
	setTimeout(poll, POLL_MS);
}

// ---- start ----
async function start() {
	SnowCore.patchBake(GrassCore);      // the page-side bake (no Workers) buries blades too
	state.summary = await api("/api/summary");
	buildSliders();
	applyLooks(state.summary.looks, true);
	setCaps(state.summary.caps);
	for (const m of state.summary.maps) $("map").append(el("option", { value: m }, m));
	for (const k of Object.keys(PLAYER_LOOKS)) $("player-look").append(el("option", { value: k }, k));
	Sprites.setRules(await api("/api/players"));
	if (!await Snowfall.load()) setStatus("no flake art in build/snowflakes: run src/tools/snowflake_art/snowflake_art.py", "error");
	state.scene = parseScene();
	applySceneParams();
	if (state.scene && state.scene.still) $("wanderers").checked = false;
	const q = new URLSearchParams(location.search);
	let place = null;
	try { place = JSON.parse(localStorage.getItem(PLACE_KEY) || "null"); } catch (e) { place = null; }
	if (q.has("map")) place = { map: q.get("map"), x: Number(q.get("x") || 0), y: Number(q.get("y") || 0) };
	const name = place && state.summary.maps.includes(place.map) ? place.map : DEFAULT_MAP;
	$("theta-out").textContent = $("theta").value; $("shaft-w-out").textContent = $("shaft-w").value; $("bald-out").textContent = $("bald").value;
	await loadMap(name, place);
	await openCapFromUrl(q);
	requestAnimationFrame(tick);
	poll();
}
start().catch(err => { setStatus(err.message, "error"); console.error(err); });
