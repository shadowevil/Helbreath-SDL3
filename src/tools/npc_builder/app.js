"use strict";

const USAGE_SKIN = "1", USAGE_HAIR = "2", USAGE_UNDERWEAR = "3", USAGE_ARMOR = "4", USAGE_WEAPON = "5", USAGE_ITEM = "6";
const BLEND_ADD = 0, BLEND_LUMINANCE = 1, OFFSET_MAX = 255, ADD_SWATCH_BASE = 128;
const DIRECTION_LABELS = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"];
const COMPASS_ORDER = [7, 0, 1, 6, -1, 2, 5, 4, 3];     // 3x3 grid, centre empty
const RENDER_DEBOUNCE_MS = 250;
const PICKER_LIMIT = 80;
const ANCHOR_RADIUS = 3;
const TINT_SAVE_DELAY_MS = 300, CHANNEL_MAX = 255, DEFAULT_TINT = [128, 128, 128];
const DEFAULT_CANVAS_W = 360, DEFAULT_CANVAS_H = 300, DOLL_MARGIN = 20;

const state = { meta: null, recipe: null, action: "stand", direction: 4, step: 0, sheet: null, frames: [], fpd: 1,
	doll: false, preview: false, selected: new Set(), editing: null, editingUsage: null, tintTimer: null, formSeq: 0, timer: null, renderTimer: null, renderToken: 0 };
const $ = (id) => document.getElementById(id);

async function api(path, body) {
	const options = body === undefined ? {} : { method: "POST", headers: { "Content-Type": "application/json" },
		body: JSON.stringify(body) };
	const response = await fetch(path, options);
	const data = await response.json();
	if (!response.ok) { throw new Error(data.error || response.statusText); }
	return data;
}

function say(text, isError) {
	$("status").textContent = text;
	$("status").classList.toggle("err", !!isError);
}

function el(tag, props, children) {
	const node = Object.assign(document.createElement(tag), props || {});
	(children || []).forEach((child) => node.append(child));
	return node;
}

function swatchRow(containerId, usage, key, allowNone) {
	const box = $(containerId);
	box.replaceChildren();
	(state.meta.palette[usage] || []).forEach((entry) => {
		const button = el("button", { title: "id " + entry.id, type: "button" });
		button.style.background = "rgb(" + entry.rgb.join(",") + ")";
		button.classList.toggle("on", state.recipe[key] === entry.id);
		button.onclick = () => { state.recipe[key] = entry.id; refreshForm(); schedule(); };
		box.append(button);
	});
}

function refreshForm() {
	const r = state.recipe;
	$("name").value = r.name;
	$("sex").value = r.sex;
	$("hair_style").value = String(r.hair_style);
	$("underwear").checked = r.underwear;
	swatchRow("skin-swatches", USAGE_SKIN, "skin");
	swatchRow("hair-swatches", USAGE_HAIR, "hair_color");
	swatchRow("underwear-swatches", USAGE_UNDERWEAR, "underwear_color");
	state.meta.creature_actions.forEach((action) => { $("map-" + action).value = r.actions[action]; });
	renderWorn();
}

function itemOf(displayId) {
	return state.meta.items.find((item) => item.display_id === displayId);
}

function iconOf(displayId) {
	return el("img", { className: "icon", src: "/api/icon/" + displayId + ".png", alt: "", loading: "lazy" });
}

// Mode 0 rows hold signed offsets: the swatch shows mid-grey shifted by them, so it reads as the colour the add makes.
function swatchRgb(mode, rgb) {
	return mode === BLEND_ADD ? rgb.map((c) => Math.min(CHANNEL_MAX, Math.max(0, ADD_SWATCH_BASE + c))) : rgb;
}

function signed(value) { return (value > 0 ? "+" : "") + value; }

function describeTint(mode, rgb) {
	return mode === BLEND_ADD ? "add/subtract " + rgb.map(signed).join(", ") : "recolour rgb " + rgb.join(", ");
}

// The palette a piece's colour id indexes: the item definition's (6, what the game resolves) unless the author picked
// one from the armour or weapon palette.
function usageOfPiece(piece) {
	return piece.color_usage || Number(USAGE_ITEM);
}

// The armour/weapon palette that fits a slot (weapons: right hand, two hand, bow).
function slotUsage(piece) {
	return state.meta.weapon_positions.includes(piece.equip_position) ? Number(USAGE_WEAPON) : Number(USAGE_ARMOR);
}

function fitsPalette(piece, usage) {
	return usage === Number(USAGE_ITEM) || slotUsage(piece) === usage;
}

function usageName(usage) {
	return { 4: "armour", 5: "weapon", 6: "item" }[usage] || String(usage);
}

function tintOptions(piece) {
	const out = [];
	[Number(USAGE_ITEM), slotUsage(piece)].forEach((usage) => {
		(state.meta.palette[String(usage)] || []).forEach((e) => out.push({ usage, id: e.id, rgb: e.rgb, mode: e.mode,
			label: usageName(usage) + " " + e.id }));
		state.meta.tint_drafts.filter((d) => d.usage === usage).forEach((d) => out.push({ usage, id: d.id, rgb: d.rgb,
			mode: d.blend_mode, label: usageName(usage) + " draft " + d.id + (d.label ? " " + d.label : "") }));
	});
	return out;
}

function optionOf(piece) {
	return tintOptions(piece).find((o) => o.usage === usageOfPiece(piece) && o.id === piece.color_id) || null;
}

function hex(rgb) {
	return "#" + rgb.map((c) => c.toString(16).padStart(2, "0")).join("");
}

function applyTint(colorId, usage) {
	const ticked = state.recipe.items.filter((_, index) => state.selected.has(index));
	if (!ticked.length) { say("tick the worn items to tint first", true); return; }
	const targets = ticked.filter((piece) => fitsPalette(piece, usage));
	if (!targets.length) { say("none of the ticked items use the " + usageName(usage) + " palette", true); return; }
	targets.forEach((piece) => { piece.color_id = colorId; piece.color_usage = usage; });
	renderWorn();
	schedule(0);
}

function renderWorn() {
	const list = $("worn");
	list.replaceChildren();
	state.recipe.items.forEach((piece, index) => {
		const info = itemOf(piece.display_id) || { name: "display " + piece.display_id };
		const colour = el("select", { className: "small", title: "item colour id (0 = none)" });
		colour.append(el("option", { value: "0", textContent: "no tint" }));
		tintOptions(piece).forEach((entry) => {
			colour.append(el("option", { value: entry.usage + ":" + entry.id, textContent: entry.label }));
		});
		colour.value = piece.color_id ? usageOfPiece(piece) + ":" + piece.color_id : "0";
		colour.onchange = () => {
			const [usage, id] = colour.value === "0" ? [Number(USAGE_ITEM), 0] : colour.value.split(":").map(Number);
			piece.color_id = id;
			piece.color_usage = usage;
			renderWorn();
			schedule();
		};
		const chip = el("span", { className: "chip", title: "current tint" });
		const chipOption = optionOf(piece);
		chip.style.background = chipOption ? "rgb(" + swatchRgb(chipOption.mode, chipOption.rgb).join(",") + ")" : "transparent";
		chip.title = chipOption ? "current tint: " + describeTint(chipOption.mode, chipOption.rgb) : "current tint";
		const pick = el("input", { type: "checkbox", title: "tick to tint with the tint panel", checked: state.selected.has(index) });
		pick.onchange = () => {
			if (pick.checked) { state.selected.add(index); } else { state.selected.delete(index); }
			if (state.preview) { schedule(); }
		};
		const position = el("select", { className: "small", title: "equip position" });
		Object.entries(state.meta.equip_positions).forEach(([id, name]) => {
			position.append(el("option", { value: id, textContent: name }));
		});
		position.value = String(piece.equip_position);
		position.onchange = () => { piece.equip_position = Number(position.value); schedule(); };
		const up = el("button", { className: "small", textContent: "^", title: "earlier in worn order" });
		up.onclick = () => { if (index > 0) { swap(index, index - 1); } };
		const remove = el("button", { className: "small", textContent: "x", title: "remove" });
		remove.onclick = () => { state.recipe.items.splice(index, 1); state.selected.clear(); renderWorn(); schedule(); };
		list.append(el("li", {}, [pick, iconOf(piece.display_id),
			el("span", { className: "name", textContent: "#" + piece.display_id + " " + info.name, title: info.model }),
			chip, colour, position, up, remove]));
	});
}

function swap(a, b) {
	const items = state.recipe.items;
	state.selected.clear();
	[items[a], items[b]] = [items[b], items[a]];
	renderWorn();
	schedule();
}

function renderPicker() {
	const query = $("item-search").value.trim().toLowerCase();
	const list = $("picker");
	list.replaceChildren();
	const matches = state.meta.items.filter((item) => !query || String(item.display_id) === query ||
		(item.name + " " + item.model + " " + item.display_id).toLowerCase().includes(query));
	matches.slice(0, PICKER_LIMIT).forEach((item) => {
		const label = "#" + item.display_id + " " + item.name + " [" + item.model + ", " + item.position_name +
			(item.guessed ? "?" : "") + "]";
		const row = el("li", {}, [iconOf(item.display_id), el("span", { className: "name", textContent: label, title: label })]);
		row.onclick = () => {
			state.recipe.items.push({ display_id: item.display_id, color_id: item.default_color_id,
				equip_position: item.position });
			renderWorn();
			schedule();
		};
		list.append(row);
	});
	if (matches.length > PICKER_LIMIT) {
		list.append(el("li", { textContent: (matches.length - PICKER_LIMIT) + " more - narrow the search" }));
	}
}

function buildStaticForm() {
	for (let style = 0; style < state.meta.hair_style_count; style += 1) {
		$("hair_style").append(el("option", { value: String(style), textContent: "style " + style }));
	}
	const tabs = $("action-tabs");
	state.meta.creature_actions.forEach((action) => {
		const button = el("button", { textContent: action, type: "button" });
		button.dataset.action = action;
		button.onclick = () => { state.action = action; state.doll = false; markTabs(); schedule(0); };
		tabs.append(button);
		const select = el("select", { id: "map-" + action });
		state.meta.action_choices[action].forEach((choice) => select.append(el("option", { value: choice, textContent: choice })));
		select.onchange = () => { state.recipe.actions[action] = select.value; schedule(); };
		$("action-map").append(el("label", { textContent: action }, [select]));
	});
	COMPASS_ORDER.forEach((direction) => {
		if (direction < 0) { $("compass").append(el("span")); return; }
		const button = el("button", { textContent: DIRECTION_LABELS[direction], type: "button" });
		button.dataset.direction = direction;
		button.onclick = () => { state.direction = direction; markCompass(); };
		$("compass").append(button);
	});
	$("name").oninput = () => { state.recipe.name = $("name").value; };
	$("sex").onchange = () => { state.recipe.sex = $("sex").value; schedule(); };
	$("hair_style").onchange = () => { state.recipe.hair_style = Number($("hair_style").value); schedule(); };
	$("underwear").onchange = () => { state.recipe.underwear = $("underwear").checked; schedule(); };
	$("item-search").oninput = renderPicker;
	$("play").onchange = restartTimer;
	$("speed").oninput = restartTimer;
	$("save").onclick = saveRecipe;
	$("bake").onclick = bakeRecipe;
	$("load").onchange = loadRecipe;
}

// The unsaved NEW DRAFT colour previews on the ticked worn items only; nothing is stored or given an id.
function renderBody(body) {
	body.recipe = state.recipe;
	if (state.preview && state.editing === null && state.selected.size) {
		body.preview = { rgb: readTintForm(), blend_mode: formMode(), indices: Array.from(state.selected) };
	}
	return body;
}

function endPreview() {
	if (state.preview) { state.preview = false; schedule(0); }
	$("tint-clear").hidden = true;
}

// ---- tint editor (drafts are tool-owned; Export writes a request for the SQL agent, never the database)
function formMode() { return Number($("tint-mode").value); }

function readTintForm() {
	const low = formMode() === BLEND_ADD ? -OFFSET_MAX : 0;
	return [$("tint-r"), $("tint-g"), $("tint-b")].map((box) => Math.min(CHANNEL_MAX, Math.max(low, Math.round(Number(box.value) || 0))));
}

function writeTintForm(rgb) {
	[["tint-r", "tint-rs"], ["tint-g", "tint-gs"], ["tint-b", "tint-bs"]].forEach(([box, slider], i) => {
		$(box).value = String(rgb[i]);
		$(slider).value = String(rgb[i]);
	});
	const add = formMode() === BLEND_ADD;
	$("tint-color").value = hex(swatchRgb(formMode(), rgb));
	$("tint-color").disabled = add;      // an offset has no colour of its own: the box shows the shifted mid-grey
	$("tint-color").title = add ? "the result of the offsets on mid-grey (use the sliders)" : "pick a colour";
}

// Switching mode swaps the channel ranges: signed offsets (0 = no change) or a 0-255 colour.
function applyModeToForm() {
	const add = formMode() === BLEND_ADD;
	[["tint-r", "tint-rs"], ["tint-g", "tint-gs"], ["tint-b", "tint-bs"]].forEach(([box, slider]) => {
		$(box).min = $(slider).min = String(add ? -OFFSET_MAX : 0);
		$(box).max = $(slider).max = String(CHANNEL_MAX);
	});
	$("tint-mode-hint").textContent = add
		? "Add/subtract: each channel is added to the art (-255..255), alpha kept. This is the 1999 item colour."
		: "Luminance recolour: the art is recoloured to this colour, keeping its shading.";
}

function renderTints() {
	const live = $("live-tints");
	live.replaceChildren();
	[[USAGE_ARMOR, true], [USAGE_WEAPON, true], [USAGE_ITEM, true]].forEach(([usage, applies]) => {
		const rows = state.meta.palette[usage] || [];
		if (!rows.length) { return; }
		live.append(el("div", { className: "hint", textContent: usageName(usage) + (Number(usage) === Number(USAGE_ITEM) ? " (item definition colours: what the game uses today)" : "") }));
		const strip = el("div", { className: "swatches" });
		rows.forEach((entry) => {
			const button = el("button", { title: usageName(usage) + " " + entry.id + "  " + describeTint(entry.mode, entry.rgb), type: "button" });
			button.style.background = "rgb(" + swatchRgb(entry.mode, entry.rgb).join(",") + ")";
			if (applies) { button.onclick = () => applyTint(entry.id, Number(usage)); } else { button.disabled = true; }
			strip.append(button);
		});
		live.append(strip);
	});
	const list = $("drafts");
	list.replaceChildren();
	state.meta.tint_drafts.forEach((draft) => {
		const chip = el("span", { className: "chip", title: describeTint(draft.blend_mode, draft.rgb) });
		chip.style.background = "rgb(" + swatchRgb(draft.blend_mode, draft.rgb).join(",") + ")";
		const text = usageName(draft.usage) + " draft " + draft.id + (draft.label ? " " + draft.label : "") + "  " + describeTint(draft.blend_mode, draft.rgb);
		const tag = el("span", { className: "tag" + (draft.status === "conflict" ? " conflict" : ""),
			textContent: draft.status === "in_game" ? "in game" : draft.status === "conflict" ? "id taken in game" : "not in game" });
		const apply = el("button", { className: "small", textContent: "tint", title: "tint the ticked worn items" });
		apply.onclick = () => applyTint(draft.id, draft.usage);
		const edit = el("button", { className: "small", textContent: "edit" });
		edit.onclick = () => { endPreview(); clearTimeout(state.tintTimer); state.editing = draft.id; state.editingUsage = draft.usage; syncTintEditor(); };
		const remove = el("button", { className: "small", textContent: "x", title: "delete draft" });
		remove.onclick = () => deleteDraft(draft);
		const row = el("li", {}, [chip, el("span", { className: "name", textContent: text, title: text }), tag, apply, edit, remove]);
		row.classList.toggle("editing", state.editing === draft.id && state.editingUsage === draft.usage);
		list.append(row);
	});
}

function editedDraft() {
	return state.meta.tint_drafts.find((d) => d.id === state.editing && d.usage === state.editingUsage) || null;
}

function syncTintEditor(keepForm) {
	const draft = editedDraft();
	if (!draft) { state.editing = null; state.editingUsage = null; }
	$("tint-editor-title").textContent = draft ? "Edit draft " + draft.id : "New draft";
	$("tint-add").textContent = draft ? "Save draft " + draft.id : "Add draft";
	$("tint-new").hidden = !draft;
	$("tint-usage").disabled = !!draft;      // a draft's usage (and so its id space) is fixed once created
	if (draft && !keepForm) {
		$("tint-mode").value = String(draft.blend_mode);
		$("tint-usage").value = String(draft.usage);
		applyModeToForm();
		writeTintForm(draft.rgb);
		$("tint-label").value = draft.label;
	}
	$("tint-warning").hidden = state.meta.catalog_source === "hb_world";
	renderTints();
}

async function tintCall(path, body) {
	const seq = state.formSeq;
	const result = await api(path, body);
	state.meta.tint_drafts = result.tint_drafts;
	renderWorn();
	syncTintEditor(seq !== state.formSeq);      // fields typed since the request went out win over the reply
	schedule(0);
	return result;
}

async function addOrSaveDraft() {
	try {
		const rgb = readTintForm(), label = $("tint-label").value, blend_mode = formMode(), usage = Number($("tint-usage").value);
		if (state.editing === null) {
			state.preview = false;
			$("tint-clear").hidden = true;
			const before = new Set(state.meta.tint_drafts.map((d) => d.usage + ":" + d.id));
			await tintCall("/api/tint/create", { rgb, label, blend_mode, usage });
			const made = state.meta.tint_drafts.find((d) => !before.has(d.usage + ":" + d.id));
			state.editing = made.id;
			state.editingUsage = made.usage;
			state.selected.forEach((index) => {
				const piece = state.recipe.items[index];
				if (fitsPalette(piece, made.usage)) { piece.color_id = made.id; piece.color_usage = made.usage; }
			});
			renderWorn();
			syncTintEditor();
			schedule(0);
			say("draft " + made.id + " created");
		} else {
			clearTimeout(state.tintTimer);
			await tintCall("/api/tint/update", { id: state.editing, usage: state.editingUsage, rgb, label, blend_mode });
			say("draft " + state.editing + " saved");
		}
	} catch (error) { say(error.message, true); }
}

async function deleteDraft(draft) {
	try {
		clearTimeout(state.tintTimer);
		state.recipe.items.forEach((piece) => { if (piece.color_id === draft.id && usageOfPiece(piece) === draft.usage) { piece.color_id = 0; } });
		if (state.editing === draft.id && state.editingUsage === draft.usage) { state.editing = null; state.editingUsage = null; }
		await tintCall("/api/tint/delete", { id: draft.id, usage: draft.usage });
		say("draft " + draft.id + " deleted");
	} catch (error) { say(error.message, true); }
}

// colour edits on a draft being edited save and re-render live
function tintFormChanged(rgb) {
	state.formSeq += 1;
	writeTintForm(rgb);
	if (state.editing === null) {
		state.preview = true;
		$("tint-clear").hidden = false;
		schedule();
		return;
	}
	const id = state.editing, usage = state.editingUsage;      // the draft being edited when armed, not whichever is open when it fires
	const label = $("tint-label").value, blend_mode = formMode();
	clearTimeout(state.tintTimer);
	state.tintTimer = setTimeout(() => {
		tintCall("/api/tint/update", { id, usage, rgb, label, blend_mode }).catch((e) => say(e.message, true));
	}, TINT_SAVE_DELAY_MS);
}

async function exportTints() {
	try {
		const result = await api("/api/tint/export", {});
		$("tint-report").textContent = result.summary + "\nWritten to " + result.dir;
		say("proposal written");
	} catch (error) { say(error.message, true); }
}

function defaultForm() { return formMode() === BLEND_ADD ? [0, 0, 0] : DEFAULT_TINT; }

function buildTintForm() {
	$("tint-mode").value = String(BLEND_ADD);      // drafts default to the add/subtract path
	$("tint-usage").value = USAGE_ARMOR;
	applyModeToForm();
	writeTintForm(defaultForm());
	$("tint-mode").onchange = () => { applyModeToForm(); tintFormChanged(defaultForm()); };
	$("tint-color").oninput = () => {
		const value = $("tint-color").value;
		tintFormChanged([1, 3, 5].map((at) => parseInt(value.slice(at, at + 2), 16)));
	};
	[["tint-r", "tint-rs"], ["tint-g", "tint-gs"], ["tint-b", "tint-bs"]].forEach(([box, slider]) => {
		$(box).oninput = () => tintFormChanged(readTintForm());
		$(slider).oninput = () => { $(box).value = $(slider).value; tintFormChanged(readTintForm()); };
	});
	$("tint-label").onchange = () => { if (state.editing !== null) { tintFormChanged(readTintForm()); } };
	$("tint-add").onclick = addOrSaveDraft;
	$("tint-clear").onclick = () => { writeTintForm(defaultForm()); endPreview(); };
	$("tint-new").onclick = () => { clearTimeout(state.tintTimer); state.editing = null; state.editingUsage = null; syncTintEditor(); };
	$("tint-export").onclick = exportTints;
}

function markTabs() {
	document.querySelectorAll("#action-tabs button").forEach((b) => b.classList.toggle("on", !state.doll && b.dataset.action === state.action));
	$("doll-tab").classList.toggle("on", state.doll);
	$("doll-save").hidden = !state.doll;
	$("compass").style.visibility = state.doll ? "hidden" : "visible";
}

function markCompass() {
	document.querySelectorAll("#compass button").forEach((b) => b.classList.toggle("on", Number(b.dataset.direction) === state.direction));
}

function schedule(delay) {
	clearTimeout(state.renderTimer);
	state.renderTimer = setTimeout(renderPreview, delay === undefined ? RENDER_DEBOUNCE_MS : delay);
}

async function renderDoll(token) {
	const result = await api("/api/doll", renderBody({}));
	if (token !== state.renderToken) { return; }
	const image = new Image();
	image.onload = () => {
		state.sheet = image;
		state.frames = [{ x: 0, y: 0, w: result.info.width, h: result.info.height, pivot_x: result.info.pivot_x, pivot_y: result.info.pivot_y }];
		state.fpd = 1;
		state.step = 0;
		state.dollImage = result.image;
		$("notes").textContent = result.notes.join(" | ");
		say("doll " + result.info.width + "x" + result.info.height);
		restartTimer();
	};
	image.src = result.image;
}

async function renderPreview() {
	const token = ++state.renderToken;
	if (state.doll) {
		try { await renderDoll(token); } catch (error) { say(error.message, true); }
		return;
	}
	say("composing " + state.action + "...");
	try {
		const result = await api("/api/render", renderBody({ creature_action: state.action }));
		if (token !== state.renderToken) { return; }
		const image = new Image();
		image.onload = () => {
			state.sheet = image;
			state.frames = result.frames;
			state.fpd = result.info.frames_per_direction;
			state.step = 0;
			$("notes").textContent = result.notes.join(" | ");
			say(state.action + " <- " + result.info.player_action + ", " + state.fpd + " frames/dir");
			restartTimer();
		};
		image.src = result.image;
	} catch (error) {
		say(error.message, true);
	}
}

function restartTimer() {
	clearInterval(state.timer);
	if ($("play").checked) {
		state.timer = setInterval(() => { state.step = (state.step + 1) % state.fpd; draw(); }, Number($("speed").value));
	}
	draw();
}

function draw() {
	const canvas = $("stage");
	if (state.doll && state.frames[0]) {
		const doll = state.frames[0];
		const scale = Number($("zoom").value);
		canvas.width = Math.max(DEFAULT_CANVAS_W, doll.w * scale + DOLL_MARGIN);
		canvas.height = Math.max(DEFAULT_CANVAS_H, doll.h * scale + DOLL_MARGIN);
	} else if (canvas.width !== DEFAULT_CANVAS_W || canvas.height !== DEFAULT_CANVAS_H) {
		canvas.width = DEFAULT_CANVAS_W;
		canvas.height = DEFAULT_CANVAS_H;
	}
	const context = canvas.getContext("2d");
	context.imageSmoothingEnabled = false;
	context.clearRect(0, 0, canvas.width, canvas.height);
	if (!state.sheet) { return; }
	const zoom = Number($("zoom").value);
	// the doll is a single frame; directions apply only to the animated sheets
	const index = state.doll ? 0 : state.direction * state.fpd + state.step;
	const frame = state.frames[index];
	if (!frame) { return; }
	const anchorX = state.doll ? Math.floor((canvas.width - frame.w * zoom) / 2) - frame.pivot_x * zoom : Math.floor(canvas.width / 2);
	const anchorY = state.doll ? Math.floor((canvas.height - frame.h * zoom) / 2) - frame.pivot_y * zoom : Math.floor(canvas.height * 0.72);
	context.drawImage(state.sheet, frame.x, frame.y, frame.w, frame.h, anchorX + frame.pivot_x * zoom,
		anchorY + frame.pivot_y * zoom, frame.w * zoom, frame.h * zoom);
	if ($("guides").checked && !state.doll) {
		context.fillStyle = "#ff3b3b";
		context.fillRect(anchorX - ANCHOR_RADIUS, anchorY - 1, ANCHOR_RADIUS * 2 + 1, 3);
		context.fillRect(anchorX - 1, anchorY - ANCHOR_RADIUS, 3, ANCHOR_RADIUS * 2 + 1);
	}
	$("frame-info").textContent = "frame " + index + "  " + frame.w + "x" + frame.h +
		"  pivot " + frame.pivot_x + "," + frame.pivot_y;
}

async function saveRecipe() {
	try {
		const result = await api("/api/recipe", { recipe: state.recipe });
		state.recipe = result.recipe;
		say("saved recipe " + result.saved);
		refreshLoadList();
	} catch (error) { say(error.message, true); }
}

async function loadRecipe() {
	const name = $("load").value;
	if (!name) { return; }
	try {
		state.recipe = await api("/api/recipe/" + name);
		refreshForm();
		schedule(0);
		say("loaded " + name);
	} catch (error) { say(error.message, true); }
}

async function refreshLoadList() {
	state.meta = await api("/api/meta");
	const select = $("load");
	select.replaceChildren(el("option", { value: "", textContent: "Load..." }));
	state.meta.recipes.forEach((name) => select.append(el("option", { value: name, textContent: name })));
}

async function bakeRecipe() {
	say("baking...");
	$("bake-report").textContent = "";
	try {
		const report = await api("/api/bake", { recipe: state.recipe });
		const cost = report.cost;
		$("bake-report").textContent = "Baked to " + report.out_dir + "\n" +
			report.actions.map((a) => a.creature_action + " <- " + a.player_action + ": " + a.frames_per_direction + "/dir").join("\n") +
			"\nbake cost: " + cost.seconds + " s, " + cost.archive_sheets_read + " archive sheets read, " + cost.frames_out +
			" frames, " + (cost.png_bytes_out / 1024).toFixed(0) + " KB PNG" +
			(report.notes.length ? "\nnotes: " + report.notes.join("; ") : "");
		say("baked " + state.recipe.name);
	} catch (error) { say(error.message, true); }
}

async function start() {
	try {
		state.meta = await api("/api/meta");
		state.recipe = state.meta.default_recipe;
		buildStaticForm();
		buildTintForm();
		renderTints();
		await refreshLoadList();
		refreshForm();
		renderPicker();
		markTabs();
		markCompass();
		schedule(0);
	} catch (error) { say(error.message, true); }
}

$("doll-tab").onclick = () => { state.doll = true; markTabs(); schedule(0); };
$("doll-save").onclick = () => {
	if (!state.dollImage) { return; }
	const link = el("a", { href: state.dollImage, download: state.recipe.name + "_doll.png" });
	link.click();
};
$("zoom").oninput = draw;
$("guides").onchange = draw;
start();
