"use strict";
// The game's own 2D sprites (HB-0905): players composed as the client composes them (player_renderer.cpp) and creatures
// from their entity sheets, with the client's frame timing (shared/game/animation_table.h) and pivots. Sheets come from
// the server (/api/sprite.png + .json, extracted from entities.hba / items.hba and cached under build/snow_painter/sprites).
// A sprite draws at (anchor + frame pivot); the anchor is the entity's tile centre in world px (camera.cpp
// entity_render_center), which is where the feet land.
const Sprites = (() => {
	const DIRECTIONS = 8;                      // facing 0..7 = N, NE, E, SE, S, SW, W, NW (player_layers.json)
	const ACTION_COUNT = 12;                   // entity_action_count: item sheets are male actions 0..11, then female
	const PLAYER = { stand: { id: 0, ms: 64 }, walk: { id: 2, ms: 68 }, run: { id: 4, ms: 38 } };   // animation_table.h
	const CREATURE = { stand: { sheet: 0, ms: 150 }, walk: { sheet: 1, ms: 80 } };                     // animation_table.h
	const FOOTFALL_STEPS = [0, 4];             // the walk / run frames whose front foot is planted (read off body_male/02)
	const FEMALE = 1;
	const EQUIP = { head: 1, body: 2, pants: 4, feet: 5, left_hand: 7, right_hand: 8, two_hand: 9, back: 12, bow: 13 };
	const WEAPONS = new Set([EQUIP.right_hand, EQUIP.two_hand, EQUIP.bow]);
	const HELD = new Set([EQUIP.right_hand, EQUIP.two_hand, EQUIP.bow, EQUIP.left_hand]);   // weapons and the shield
	const sheets = new Map();
	let rules = null, colours = null, itemTints = null;

	function pad2(n) { return n < 10 ? "0" + n : String(n); }
	function sheet(archive, path) {
		const key = archive + "|" + path;
		let e = sheets.get(key);
		if (e) return e;
		e = { ready: false, missing: false, img: null, meta: null, tints: new Map() };
		sheets.set(key, e);
		const q = "?archive=" + archive + "&path=" + encodeURIComponent(path);
		Promise.all([fetch("/api/sprite.json" + q).then(r => r.ok ? r.json() : null), new Promise(ok => { const i = new Image(); i.onload = () => ok(i); i.onerror = () => ok(null); i.src = "/api/sprite.png" + q; })])
			.then(([meta, img]) => { if (meta && img) { e.meta = meta; e.img = img; e.ready = true; } else e.missing = true; })
			.catch(() => { e.missing = true; });
		return e;
	}
	// a worn piece's colour (item_art::tint_for -> tint_recolor::recolor_frame): the whole piece, no tint mask sheet
	// (the client applies one when the item has it; this preview does not load mask sheets)
	const LUMA = [0.3, 0.59, 0.11], LUMA_EPS = 0.01, EXP_MIN = 0.25, EXP_MAX = 4, ADD_MODE = 0;
	function tintOf(p) {
		if (!p.color || !itemTints) return null;
		const row = itemTints[WEAPONS.has(p.pos) ? "weapon" : "armor"][String(p.color)];
		return row ? { mode: row[0], r: row[1], g: row[2], b: row[3] } : null;
	}
	const lumOf = (r, g, b) => LUMA[0] * r + LUMA[1] * g + LUMA[2] * b;
	function withLuminance(c, target) {   // tint_recolor.cpp with_luminance
		const shift = target - lumOf(c[0], c[1], c[2]);
		let o = [c[0] + shift, c[1] + shift, c[2] + shift];
		const l = lumOf(o[0], o[1], o[2]), lo = Math.min(...o), hi = Math.max(...o);
		if (lo < 0) o = o.map(v => l + (v - l) * l / (l - lo));
		if (hi > 1) o = o.map(v => l + (v - l) * (1 - l) / (hi - l));
		return o;
	}
	function recolored(e, spec) {
		const c = document.createElement("canvas"); c.width = e.img.width; c.height = e.img.height;
		const g = c.getContext("2d", { willReadFrequently: true });
		g.drawImage(e.img, 0, 0);
		const img = g.getImageData(0, 0, c.width, c.height), d = img.data, W = c.width;
		const t = [Math.max(0, Math.min(255, spec.r)) / 255, Math.max(0, Math.min(255, spec.g)) / 255, Math.max(0, Math.min(255, spec.b)) / 255];
		for (const f of e.meta.frames) {
			if (!f.w) continue;
			const each = (fn) => { for (let y = f.y; y < f.y + f.h; y++) for (let x = f.x; x < f.x + f.w; x++) { const q = (y * W + x) * 4; if (d[q + 3]) fn(q); } };
			if (spec.mode === ADD_MODE) { each(q => { d[q] = Math.max(0, Math.min(255, d[q] + spec.r)); d[q + 1] = Math.max(0, Math.min(255, d[q + 1] + spec.g)); d[q + 2] = Math.max(0, Math.min(255, d[q + 2] + spec.b)); }); continue; }
			let sum = 0, n = 0;
			each(q => { sum += lumOf(d[q], d[q + 1], d[q + 2]) / 255; n++; });
			if (!n) continue;
			const from = Math.max(LUMA_EPS, Math.min(1 - LUMA_EPS, sum / n)), to = Math.max(LUMA_EPS, Math.min(1 - LUMA_EPS, lumOf(t[0], t[1], t[2])));
			const ex = Math.max(EXP_MIN, Math.min(EXP_MAX, Math.log(to) / Math.log(from)));
			each(q => { const o = withLuminance(t, Math.pow(lumOf(d[q], d[q + 1], d[q + 2]) / 255, ex)); d[q] = o[0] * 255; d[q + 1] = o[1] * 255; d[q + 2] = o[2] * 255; });
		}
		g.putImageData(img, 0, 0);
		return c;
	}
	// the client's draw_tinted: each channel multiplied by the tint, alpha kept; a worn piece's colour spec recolors instead
	function tinted(e, rgb) {
		if (!rgb) return e.img;
		if (!Array.isArray(rgb)) {
			const key = "spec" + JSON.stringify(rgb);
			if (!e.tints.has(key)) e.tints.set(key, recolored(e, rgb));
			return e.tints.get(key);
		}
		const key = rgb.join(",");
		let c = e.tints.get(key);
		if (c) return c;
		c = document.createElement("canvas"); c.width = e.img.width; c.height = e.img.height;
		const g = c.getContext("2d");
		g.drawImage(e.img, 0, 0);
		g.globalCompositeOperation = "multiply"; g.fillStyle = "rgb(" + key + ")"; g.fillRect(0, 0, c.width, c.height);
		g.globalCompositeOperation = "destination-in"; g.drawImage(e.img, 0, 0);
		e.tints.set(key, c);
		return c;
	}
	function framesPerDirection(e) { return Math.max(1, Math.floor(e.meta.frames.length / DIRECTIONS)); }
	// animation.h: frame = direction * frames_per_direction + step
	function blit(g, e, facing, step, x, y, rgb) {
		if (!e.ready) return false;
		const fpd = framesPerDirection(e), f = e.meta.frames[facing * fpd + (step % fpd)];
		if (!f || !f.w) return true;
		g.drawImage(tinted(e, rgb), f.x, f.y, f.w, f.h, x + f.pivot_x, y + f.pivot_y, f.w, f.h);
		return true;
	}

	// ---- players ----
	function setRules(view) { rules = view.layers; colours = view.colours; itemTints = view.item_tints || null; }
	function sexName(look) { return look.sex === FEMALE ? "female" : "male"; }
	function capeDepth(facing, running) { return (running ? rules.cape_depth_on_run_by_facing : rules.cape_depth_by_facing)[facing]; }
	function behindBody(piece, facing, running) {
		return (piece.pos === EQUIP.back && capeDepth(facing, running) === "behind_body") || (WEAPONS.has(piece.pos) && rules.weapon_behind_by_facing[facing]);
	}
	function rankOf(piece, facing, running) {
		if (piece.pos === EQUIP.back) return capeDepth(facing, running) === "over_head" ? rules.cape_rank.over_head : rules.cape_rank.frontmost;
		const r = rules.equip_rank[String(piece.pos)];
		return r === undefined ? rules.default_rank : r;
	}
	// a worn piece's sheet: male actions first, then female (player_renderer worn_item_sprite); fewer than 8 frames = no art
	function pieceSheet(look, piece, actionId) {
		const e = sheet("items", "sprites/items/" + piece.model + "/" + pad2(actionId + (look.sex === FEMALE ? ACTION_COUNT : 0)));
		return e.ready && e.meta.frames.length < DIRECTIONS ? null : e;
	}
	// draw_equipment_under_body, then the body / underwear / hair (draw_character_layers), then draw_equipment by rank
	// gearOnly: the body and worn equipment without the weapon or shield (the leg band a trail is measured from; user,
	// 2026-12-08: "it should only sample the equipment not the weapon/shield")
	function drawPlayer(g, look, action, facing, step, x, y, gearOnly) {
		if (!rules) return false;
		const a = PLAYER[action].id, running = action === "run", sx = sexName(look);
		let ok = true;
		const piece = (p) => { if (gearOnly && HELD.has(p.pos)) return; const e = pieceSheet(look, p, a); if (e) ok = blit(g, e, facing, step, x, y, tintOf(p)) && ok; };
		for (const p of look.worn) if (behindBody(p, facing, running)) piece(p);
		ok = blit(g, sheet("entities", "sprites/body_" + sx + "/" + pad2(a)), facing, step, x, y, colours.skin[look.skin]) && ok;
		ok = blit(g, sheet("entities", "sprites/underwear_" + sx + "/" + pad2(a)), facing, step, x, y, colours.underwear[look.underwear]) && ok;
		ok = blit(g, sheet("entities", "sprites/hair_" + sx + "/" + pad2(look.hair_style * ACTION_COUNT + a)), facing, step, x, y, colours.hair[look.hair]) && ok;
		const over = look.worn.filter(p => !behindBody(p, facing, running)).sort((p, q) => rankOf(p, facing, running) - rankOf(q, facing, running));
		for (const p of over) piece(p);
		return ok;
	}
	function playerFrames(look, action) {
		const e = sheet("entities", "sprites/body_" + sexName(look) + "/" + pad2(PLAYER[action].id));
		return e.ready ? framesPerDirection(e) : 0;
	}
	// ---- creatures ----
	function drawCreature(g, name, action, facing, step, x, y) { return blit(g, sheet("entities", "sprites/entities/" + name + "/" + pad2(CREATURE[action].sheet)), facing, step, x, y, null); }
	function creatureFrames(name, action) {
		const e = sheet("entities", "sprites/entities/" + name + "/" + pad2(CREATURE[action].sheet));
		return e.ready ? framesPerDirection(e) : 0;
	}
	// the facing of a tile step (dx, dy each -1..1)
	function facingOf(dx, dy) {
		const table = { "0,-1": 0, "1,-1": 1, "1,0": 2, "1,1": 3, "0,1": 4, "-1,1": 5, "-1,0": 6, "-1,-1": 7 };
		const f = table[Math.sign(dx) + "," + Math.sign(dy)];
		return f === undefined ? 4 : f;
	}
	// preloads every sheet a look or creature uses
	function preload(look, creature) {
		for (const action of Object.keys(PLAYER)) if (look) { drawPlayer(document.createElement("canvas").getContext("2d"), look, action, 4, 0, 0, 0); }
		if (creature) for (const action of Object.keys(CREATURE)) creatureFrames(creature, action);
	}
	function pending() { let n = 0; for (const e of sheets.values()) if (!e.ready && !e.missing) n++; return n; }
	function missing() { return [...sheets.entries()].filter(([, e]) => e.missing).map(([k]) => k); }

	return { PLAYER, CREATURE, FOOTFALL_STEPS, EQUIP, DIRECTIONS, setRules, drawPlayer, playerFrames, drawCreature, creatureFrames, facingOf, preload, pending, missing };
})();
