"use strict";

const USAGE_SKIN = "1", USAGE_HAIR = "2", USAGE_UNDERWEAR = "3", USAGE_ITEM = "6";
const DIRECTION_LABELS = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"];
const COMPASS_ORDER = [7, 0, 1, 6, -1, 2, 5, 4, 3];     // 3x3 grid, centre empty
const RENDER_DEBOUNCE_MS = 250;
const PICKER_LIMIT = 80;
const ANCHOR_RADIUS = 3;
const DEFAULT_CANVAS_W = 360, DEFAULT_CANVAS_H = 300, DOLL_MARGIN = 20;

const state = { meta: null, recipe: null, action: "stand", direction: 4, step: 0, sheet: null, frames: [], fpd: 1,
	doll: false, timer: null, renderTimer: null, renderToken: 0 };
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

function renderWorn() {
	const list = $("worn");
	list.replaceChildren();
	state.recipe.items.forEach((piece, index) => {
		const info = itemOf(piece.display_id) || { name: "display " + piece.display_id };
		const colour = el("select", { className: "small", title: "item colour id (0 = none)" });
		colour.append(el("option", { value: "0", textContent: "no tint" }));
		(state.meta.palette[USAGE_ITEM] || []).forEach((entry) => {
			colour.append(el("option", { value: String(entry.id), textContent: "tint " + entry.id }));
		});
		colour.value = String(piece.color_id);
		colour.onchange = () => { piece.color_id = Number(colour.value); schedule(); };
		const position = el("select", { className: "small", title: "equip position" });
		Object.entries(state.meta.equip_positions).forEach(([id, name]) => {
			position.append(el("option", { value: id, textContent: name }));
		});
		position.value = String(piece.equip_position);
		position.onchange = () => { piece.equip_position = Number(position.value); schedule(); };
		const up = el("button", { className: "small", textContent: "^", title: "earlier in worn order" });
		up.onclick = () => { if (index > 0) { swap(index, index - 1); } };
		const remove = el("button", { className: "small", textContent: "x", title: "remove" });
		remove.onclick = () => { state.recipe.items.splice(index, 1); renderWorn(); schedule(); };
		list.append(el("li", {}, [iconOf(piece.display_id),
			el("span", { className: "name", textContent: "#" + piece.display_id + " " + info.name, title: info.model }),
			colour, position, up, remove]));
	});
}

function swap(a, b) {
	const items = state.recipe.items;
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
	const result = await api("/api/doll", { recipe: state.recipe });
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
		const result = await api("/api/render", { recipe: state.recipe, creature_action: state.action });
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
