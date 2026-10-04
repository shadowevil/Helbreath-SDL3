// Footprint editor page (HB-0321). One object at a time: the sprite at its pivot over the tile grid and two tile states,
// not walkable (filled) or walkable (not drawn) - what is on screen is what saves. An object never saved opens with the
// map-data proposal as its draft. Talks only to its own origin (serve.py's route table).
"use strict";

const ZOOM_LEVELS = [0.25, 0.5, 0.75, 1, 1.5, 2, 3, 4];
const DEFAULT_ZOOM_MAX = 4;               // "fit" never magnifies past this
const SPRITE_OPACITY = ["1", "0.5", "0"];  // the sprite select cycles full / half / hidden
const STAGE_PADDING_PX = 32;              // .stage padding, both sides, for "fit"
const WRITE_HEADER = "X-Footprint-Editor";
const CATEGORY_SHORT = { 1: "tree", 2: "bldg", 3: "prop", 4: "decal" };
const DONE_STATUSES = new Set(["reviewed", "walkover"]);

const $ = (id) => document.getElementById(id);
const css = getComputedStyle(document.documentElement);
const color = (name) => css.getPropertyValue(name).trim();

const state = {
	objects: [],
	byId: new Map(),
	filtered: [],
	categories: {},
	current: null,        // /api/object detail
	blocked: new Set(),   // "dx,dy"
	dirty: false,
	zoom: 1,
	sprite: null,
	hover: null,          // [dx, dy]
	paint: null,          // true = painting blocked, false = clearing, null = not dragging
	proposal: new Set(),
};

const key = (dx, dy) => dx + "," + dy;
const unkey = (k) => k.split(",").map(Number);

// ---------------------------------------------------------------------------------------------------- list

async function load_objects() {
	const response = await fetch("/api/objects");
	const data = await response.json();
	state.objects = data.objects;
	state.byId = new Map(data.objects.map((o) => [o.id, o]));
	state.categories = data.categories;
	$("source").textContent = "source: " + data.source + "  |  saves to " + data.authored_path;
	const select = $("category-filter");
	for (const [value, name] of Object.entries(data.categories)) {
		const option = document.createElement("option");
		option.value = value;
		option.textContent = name;
		select.appendChild(option);
	}
	render_progress();
	apply_filters();
}

function render_progress() {
	const parts = [];
	let done = 0;
	let total = 0;
	for (const [value, name] of Object.entries(state.categories)) {
		const rows = state.objects.filter((o) => String(o.category) === value && o.placements > 0);
		const reviewed = rows.filter((o) => DONE_STATUSES.has(o.status)).length;
		done += reviewed;
		total += rows.length;
		parts.push(name + " " + reviewed + "/" + rows.length);
	}
	$("progress").textContent = "saved (placed types): " + done + "/" + total + "   " + parts.join("   ");
}

function matches_search(o, query) {
	if (!query) {
		return true;
	}
	if (query.startsWith("d:")) {
		return String(o.display_id).startsWith(query.slice(2).trim());
	}
	return String(o.id).startsWith(query) || String(o.display_id) === query;
}

function apply_filters() {
	const query = $("search").value.trim().toLowerCase();
	const category = $("category-filter").value;
	const status = $("status-filter").value;
	const placed_only = $("placed-only").checked;
	state.filtered = state.objects.filter((o) => {
		if (category && String(o.category) !== category) {
			return false;
		}
		if ((status === "open" && DONE_STATUSES.has(o.status)) || (status === "done" && !DONE_STATUSES.has(o.status))) {
			return false;
		}
		if (placed_only && o.placements === 0) {
			return false;
		}
		return matches_search(o, query);
	});
	render_list();
}

function render_list() {
	const list = $("object-list");
	list.textContent = "";
	const fragment = document.createDocumentFragment();
	for (const o of state.filtered) {
		const item = document.createElement("li");
		item.dataset.id = o.id;
		const saved = DONE_STATUSES.has(o.status);
		const label = saved ? "saved" : o.status === "draft" ? "draft, not reviewed" : "not saved";
		item.className = (saved ? "saved" : o.status === "draft" ? "draft" : "") +
			(state.current && state.current.id === o.id ? " selected" : "");
		item.title = "catalog " + o.id + ", display " + o.display_id + ", " + label;
		const id = document.createElement("span");
		id.className = "id";
		id.textContent = "#" + o.id;
		const what = document.createElement("span");
		what.textContent = "d" + o.display_id + " " + (CATEGORY_SHORT[o.category] || "?");
		const count = document.createElement("span");
		count.className = "count";
		count.textContent = o.placements + "x";
		item.append(id, what, count);
		fragment.appendChild(item);
	}
	list.appendChild(fragment);
	$("list-count").textContent = state.filtered.length + " of " + state.objects.length + " types";
}

function scroll_selected_into_view() {
	const selected = $("object-list").querySelector("li.selected");
	if (selected) {
		selected.scrollIntoView({ block: "nearest" });
	}
}

// ---------------------------------------------------------------------------------------------------- object

function confirm_discard() {
	return !state.dirty || window.confirm("Discard the unsaved changes to #" + state.current.id + "?");
}

async function select_object(id) {
	if (state.current && state.current.id === id) {
		return;
	}
	if (!confirm_discard()) {
		return;
	}
	const response = await fetch("/api/object/" + id);
	if (!response.ok) {
		return;
	}
	const detail = await response.json();
	state.current = detail;
	state.proposal = new Set(detail.proposal.map(([dx, dy]) => key(dx, dy)));
	reset_edit();
	state.sprite = null;
	if (detail.art) {
		const image = new Image();
		image.onload = () => {
			state.sprite = image;
			draw();
		};
		image.src = "/api/sprite/" + detail.display_id + ".png";
	}
	history.replaceState(null, "", "#" + id);
	render_list();
	scroll_selected_into_view();
	render_facts();
	zoom_fit();
}

// the saved tiles, or the map-data draft for an object never saved
function reset_edit() {
	const authored = state.current.authored;
	state.blocked = authored ? new Set(authored.tiles.map(([dx, dy]) => key(dx, dy))) : new Set(state.proposal);
	set_dirty(false);
}

function is_saved() {
	return DONE_STATUSES.has(state.current.status);
}

function set_dirty(dirty) {
	state.dirty = dirty;
	const where = dirty ? "changed, not saved" : is_saved() ? "saved" :
		state.current.authored ? "draft, not reviewed - save (s) to accept" : "draft from the maps, not saved";
	$("result").textContent = state.blocked.size + " not-walkable tile(s) - " + where;
	$("result").className = "result " + (dirty || !is_saved() ? "pending" : "done");
	render_facts();
}

function render_facts() {
	const d = state.current;
	if (!d) {
		return;
	}
	const art = d.art;
	$("object-title").textContent = "#" + d.id + "  display " + d.display_id + "  " + d.category_name;
	const facts = [
		["catalog id", d.id],
		["display id", d.display_id],
		["category", d.category_name],
		["placed", d.placements + " time(s)"],
		["art", art ? art.w + " x " + art.h + " px, sheet " + String(d.sheet).padStart(2, "0") + " frame " + d.frame :
			"missing"],
	];
	const list = $("facts");
	list.textContent = "";
	for (const [name, value] of facts) {
		const dt = document.createElement("dt");
		dt.textContent = name;
		const dd = document.createElement("dd");
		dd.textContent = String(value);
		list.append(dt, dd);
	}
}

// ---------------------------------------------------------------------------------------------------- canvas

function tile_px() {
	return state.current.tile_pixels * state.zoom;
}

function window_size() {
	const [x0, y0, x1, y1] = state.current.window;
	return [x1 - x0 + 1, y1 - y0 + 1];
}

function set_zoom(zoom) {
	state.zoom = zoom;
	$("zoom-label").textContent = zoom + "x";
	draw();
}

function step_zoom(direction) {
	const index = ZOOM_LEVELS.indexOf(state.zoom);
	const next = Math.min(ZOOM_LEVELS.length - 1, Math.max(0, (index < 0 ? 3 : index) + direction));
	set_zoom(ZOOM_LEVELS[next]);
}

function zoom_fit() {
	if (!state.current) {
		return;
	}
	const stage = $("stage");
	const [cols, rows] = window_size();
	const tile = state.current.tile_pixels;
	const fit = Math.min((stage.clientWidth - STAGE_PADDING_PX) / (cols * tile),
		(stage.clientHeight - STAGE_PADDING_PX) / (rows * tile));
	let chosen = ZOOM_LEVELS[0];
	for (const level of ZOOM_LEVELS) {
		if (level <= fit && level <= DEFAULT_ZOOM_MAX) {
			chosen = level;
		}
	}
	set_zoom(chosen);
}

function tile_rect(dx, dy) {
	const [x0, y0] = state.current.window;
	const s = tile_px();
	return [(dx - x0) * s, (dy - y0) * s, s];
}

function stroke_tile(ctx, dx, dy, style, width, inset, dash) {
	const [x, y, s] = tile_rect(dx, dy);
	ctx.save();
	ctx.strokeStyle = style;
	ctx.lineWidth = width;
	ctx.setLineDash(dash || []);
	ctx.strokeRect(x + inset + width / 2, y + inset + width / 2, s - 2 * inset - width, s - 2 * inset - width);
	ctx.restore();
}

function draw() {
	const d = state.current;
	if (!d) {
		return;
	}
	const canvas = $("grid");
	const [cols, rows] = window_size();
	const s = tile_px();
	canvas.width = Math.round(cols * s);
	canvas.height = Math.round(rows * s);
	const ctx = canvas.getContext("2d");
	ctx.imageSmoothingEnabled = false;

	ctx.fillStyle = color("--tile-floor");
	ctx.fillRect(0, 0, canvas.width, canvas.height);

	const opacity = Number($("sprite-opacity").value);
	if (state.sprite && opacity > 0 && d.art) {
		const [ax, ay] = tile_rect(0, 0);
		ctx.globalAlpha = opacity;
		ctx.drawImage(state.sprite, ax + d.art.pivot_x * state.zoom, ay + d.art.pivot_y * state.zoom,
			d.art.w * state.zoom, d.art.h * state.zoom);
		ctx.globalAlpha = 1;
	}

	ctx.strokeStyle = color("--tile-grid");
	ctx.lineWidth = 1;
	ctx.beginPath();
	for (let c = 0; c <= cols; c++) {
		ctx.moveTo(Math.round(c * s) + 0.5, 0);
		ctx.lineTo(Math.round(c * s) + 0.5, canvas.height);
	}
	for (let r = 0; r <= rows; r++) {
		ctx.moveTo(0, Math.round(r * s) + 0.5);
		ctx.lineTo(canvas.width, Math.round(r * s) + 0.5);
	}
	ctx.stroke();

	const line = Math.max(1, Math.round(state.zoom * 1.5));
	for (const k of state.blocked) {
		const [dx, dy] = unkey(k);
		const [x, y] = tile_rect(dx, dy);
		ctx.fillStyle = color("--blocked");
		ctx.fillRect(x, y, s, s);
		stroke_tile(ctx, dx, dy, color("--blocked-edge"), line, 0);
	}
	stroke_tile(ctx, 0, 0, color("--anchor"), line * 2, 0);

	if (state.hover) {
		stroke_tile(ctx, state.hover[0], state.hover[1], "#ffffff", 1, 0);
	}
}

function tile_at(event) {
	const canvas = $("grid");
	const bounds = canvas.getBoundingClientRect();
	const s = tile_px() * (bounds.width / canvas.width);
	const [x0, y0, x1, y1] = state.current.window;
	const dx = Math.floor((event.clientX - bounds.left) / s) + x0;
	const dy = Math.floor((event.clientY - bounds.top) / s) + y0;
	return dx >= x0 && dx <= x1 && dy >= y0 && dy <= y1 ? [dx, dy] : null;
}

function render_hover() {
	const info = $("hover-info");
	if (!state.hover) {
		info.textContent = "hover a tile";
		return;
	}
	const k = key(...state.hover);
	const parts = ["tile " + k + (k === "0,0" ? " (placement tile)" : "")];
	parts.push(state.blocked.has(k) ? "NOT walkable" : "walkable");
	info.textContent = parts.join("  |  ");
}

function paint_tile(tile) {
	const k = key(...tile);
	if (state.paint === state.blocked.has(k)) {
		return;
	}
	if (state.paint) {
		state.blocked.add(k);
	} else {
		state.blocked.delete(k);
	}
	edited();
	render_hover();
}

function edited() {
	set_dirty(true);
	draw();
}

// ---------------------------------------------------------------------------------------------------- actions

async function save() {
	const d = state.current;
	if (!d) {
		return;
	}
	const tiles = [...state.blocked].map(unkey);
	$("save-state").textContent = "saving...";
	const response = await fetch("/api/footprint/" + d.id, {
		method: "POST",
		headers: { "Content-Type": "application/json", [WRITE_HEADER]: "1" },
		body: JSON.stringify({ tiles: tiles, reviewed: true }),
	});
	const result = await response.json();
	if (!response.ok) {
		$("save-state").textContent = "save failed: " + result.error;
		return;
	}
	const row = state.byId.get(d.id);
	row.status = result.status;
	d.authored = result.authored;
	d.status = result.status;
	set_dirty(false);
	$("save-state").textContent = "saved #" + d.id;
	render_progress();
	render_list();
}

function clear_tiles() {
	if (!state.current) {
		return;
	}
	state.blocked = new Set();
	edited();
}

function undo_changes() {
	if (!state.current) {
		return;
	}
	reset_edit();
	draw();
	render_hover();
}

function step_selection(direction, predicate) {
	if (!state.filtered.length) {
		return;
	}
	const index = state.current ? state.filtered.findIndex((o) => o.id === state.current.id) : -1;
	for (let i = 1; i <= state.filtered.length; i++) {
		const next = state.filtered[(index + direction * i + state.filtered.length * i) % state.filtered.length];
		if (!predicate || predicate(next)) {
			select_object(next.id);
			return;
		}
	}
}

// ---------------------------------------------------------------------------------------------------- wiring

function wire() {
	$("search").addEventListener("input", apply_filters);
	$("category-filter").addEventListener("change", apply_filters);
	$("status-filter").addEventListener("change", apply_filters);
	$("placed-only").addEventListener("change", apply_filters);
	$("object-list").addEventListener("click", (event) => {
		const item = event.target.closest("li");
		if (item) {
			select_object(Number(item.dataset.id));
		}
	});
	$("zoom-in").addEventListener("click", () => step_zoom(1));
	$("zoom-out").addEventListener("click", () => step_zoom(-1));
	$("zoom-fit").addEventListener("click", zoom_fit);
	$("sprite-opacity").addEventListener("change", draw);
	$("clear").addEventListener("click", clear_tiles);
	$("undo").addEventListener("click", undo_changes);
	$("save").addEventListener("click", save);

	const canvas = $("grid");
	canvas.addEventListener("mousedown", (event) => {
		if (!state.current || event.button !== 0) {
			return;
		}
		// a click or drag paints blocked; with Shift held it paints walkable (never a toggle)
		const tile = tile_at(event);
		if (tile) {
			state.paint = !event.shiftKey;
			paint_tile(tile);
		}
		event.preventDefault();
	});
	canvas.addEventListener("mousemove", (event) => {
		if (!state.current) {
			return;
		}
		const tile = tile_at(event);
		const changed = String(tile) !== String(state.hover);
		state.hover = tile;
		if (tile && state.paint !== null) {
			paint_tile(tile);
		}
		if (changed) {
			draw();
			render_hover();
		}
	});
	canvas.addEventListener("mouseleave", () => {
		state.hover = null;
		draw();
		render_hover();
	});
	window.addEventListener("mouseup", () => {
		state.paint = null;
	});
	window.addEventListener("beforeunload", (event) => {
		if (state.dirty) {
			event.preventDefault();
			event.returnValue = "";
		}
	});

	const cycle_sprite = () => {
		const select = $("sprite-opacity");
		select.value = SPRITE_OPACITY[(SPRITE_OPACITY.indexOf(select.value) + 1) % SPRITE_OPACITY.length];
		draw();
	};
	const keys = {
		"j": () => step_selection(1), "ArrowDown": () => step_selection(1),
		"k": () => step_selection(-1), "ArrowUp": () => step_selection(-1),
		"n": () => step_selection(1, (o) => !DONE_STATUSES.has(o.status)),
		"c": clear_tiles, "z": undo_changes, "s": save, "f": zoom_fit, "v": cycle_sprite,
		"+": () => step_zoom(1), "=": () => step_zoom(1), "-": () => step_zoom(-1),
	};
	document.addEventListener("keydown", (event) => {
		const typing = event.target instanceof Element && event.target.matches("input[type=search], select");
		if (typing || event.altKey || event.metaKey) {
			return;
		}
		if (event.ctrlKey && event.key === "s") {
			event.preventDefault();
			save();
			return;
		}
		if (event.ctrlKey) {
			return;
		}
		const action = keys[event.key];
		if (action) {
			event.preventDefault();
			action();
		}
	});
	window.addEventListener("resize", () => draw());
}

// optional view preset in the query: ?sprite=0.5
function apply_view_params() {
	const params = new URLSearchParams(location.search);
	if (SPRITE_OPACITY.includes(params.get("sprite"))) {
		$("sprite-opacity").value = params.get("sprite");
	}
}

async function start() {
	wire();
	apply_view_params();
	await load_objects();
	const requested = Number(location.hash.slice(1));
	if (requested && state.byId.has(requested)) {
		await select_object(requested);
	} else if (state.filtered.length) {
		await select_object(state.filtered[0].id);
	}
}

start();
