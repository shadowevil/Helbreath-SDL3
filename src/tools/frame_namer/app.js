"use strict";
// Frame namer page. Updates from the archive are patched in place (three-way merge, keyed DOM updates); the page is
// never reloaded and an edit in progress is never replaced.

const POLL_MS = 3000;
const DRAFT_MS = 600;
const VALIDATE_MS = 300;
const PATCHED_NOTE_MS = 6000;
const THUMB_PX = 72;
const MAX_SCALE = 4;
const NAME_RE = /^[a-z][a-z0-9_]*$/;
const $ = (id) => document.getElementById(id);

const S = {
	archive: null, presets: {}, sheets: [], sheet: null, view: null, base: empty(), work: empty(),
	seeded: new Set(), conflicts: new Set(), selected: new Set(), anchor: null, image: null,
	stamp: null, manifestHash: null, problems: { errors: [], warnings: [] }, cells: [], suggestions: [],
	saving: false, validateTimer: 0, draftTimer: 0, pendingConfirm: false,
};

function empty() { return { frames: {}, ranges: {} }; }
function clone(m) { return JSON.parse(JSON.stringify({ frames: m.frames || {}, ranges: m.ranges || {} })); }
function el(tag, className, text) {
	const node = document.createElement(tag);
	if (className) node.className = className;
	if (text !== undefined) node.textContent = text;
	return node;
}

async function api(path, body) {
	const options = body === undefined ? {} : { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) };
	const response = await fetch(path, options);
	const data = await response.json();
	if (!response.ok) { const error = new Error(data.message || data.error); error.data = data; throw error; }
	return data;
}

function setStatus(text, kind) {
	const node = $("status");
	node.textContent = text;
	node.className = "status " + (kind || "");
}

// ---- manifest helpers -------------------------------------------------------------------------------------------

function normalizedJson(m) {
	const frames = Object.keys(m.frames).sort().map((n) => [n, m.frames[n]]);
	const ranges = Object.keys(m.ranges).sort().map((n) => [n, m.ranges[n]]);
	return JSON.stringify([frames, ranges]);
}
function isDirty() { return normalizedJson(S.work) !== normalizedJson(S.base); }
function frameCount() { return S.view ? S.view.meta.frame_count : 0; }

function flatten(m) {
	const out = {};
	for (const n of Object.keys(m.frames)) out["f:" + n] = JSON.stringify(m.frames[n]);
	for (const n of Object.keys(m.ranges)) out["r:" + n] = JSON.stringify(m.ranges[n]);
	return out;
}
function unflatten(flat) {
	const m = empty();
	for (const key of Object.keys(flat)) {
		if (flat[key] === undefined) continue;
		(key[0] === "f" ? m.frames : m.ranges)[key.slice(2)] = JSON.parse(flat[key]);
	}
	return m;
}

// Three-way merge: keep what the user changed, take what only the archive changed, flag both-changed keys.
function merge(base, work, incoming) {
	const b = flatten(base), w = flatten(work), n = flatten(incoming);
	const out = {}, conflicts = [];
	for (const key of new Set([...Object.keys(b), ...Object.keys(w), ...Object.keys(n)])) {
		if (w[key] === b[key]) out[key] = n[key];
		else if (n[key] === b[key] || n[key] === w[key]) out[key] = w[key];
		else { out[key] = w[key]; conflicts.push(key); }
	}
	return { manifest: unflatten(out), conflicts };
}

function namesAt(index) { return Object.keys(S.work.frames).filter((n) => S.work.frames[n] === index); }
function rangesAt(index) {
	const hits = [];
	for (const name of Object.keys(S.work.ranges)) {
		const r = S.work.ranges[name];
		if (index >= r.start && index < r.start + r.count) {
			const label = r.order && r.order[index - r.start] ? r.order[index - r.start] : String(index - r.start);
			hits.push({ name, label });
		}
	}
	return hits;
}

// ---- sheet list -------------------------------------------------------------------------------------------------

async function loadArchives() {
	const data = await api("/api/archives");
	S.presets = data.presets;
	const select = $("archive");
	select.textContent = "";
	for (const a of data.archives) {
		const option = el("option", "", a.name);
		option.value = a.name;
		select.appendChild(option);
	}
	S.archive = data.archives.some((a) => a.name === data.default) ? data.default : data.archives[0].name;
	select.value = S.archive;
}

async function loadSheets() {
	const data = await api("/api/sheets?archive=" + encodeURIComponent(S.archive));
	S.sheets = data.sheets;
	S.stamp = data.stamp;
	renderSheets();
}

function renderSheets() {
	const nav = $("sheets");
	const existing = new Map([...nav.children].map((c) => [c.dataset.entry, c]));
	for (const item of S.sheets) {
		let row = existing.get(item.entry);
		if (!row) {
			row = el("button", "sheet_row");
			row.type = "button";
			row.dataset.entry = item.entry;
			row.appendChild(el("span", "name"));
			row.appendChild(el("span", "tag"));
			row.addEventListener("click", () => openSheet(item.entry));
			nav.appendChild(row);
		}
		existing.delete(item.entry);
		row.firstChild.textContent = item.entry.replace("sprites/", "");
		const tags = [];
		if (item.has_manifest) tags.push("saved");
		if (item.has_draft) tags.push("draft");
		if (item.seed_count) tags.push(item.seed_count + " seed");
		row.lastChild.textContent = tags.join(" ");
		row.classList.toggle("current", item.entry === S.sheet);
	}
	for (const stale of existing.values()) stale.remove();
}

// ---- opening a sheet --------------------------------------------------------------------------------------------

function loadImage(url) {
	return new Promise((resolve, reject) => {
		const image = new Image();
		image.onload = () => resolve(image);
		image.onerror = () => reject(new Error("sheet image failed to load"));
		image.src = url;
	});
}

async function flushDraft() {
	if (!S.draftTimer) return;
	clearTimeout(S.draftTimer);
	S.draftTimer = 0;
	await saveDraft();       // the pending edit of the sheet being left is written before S.sheet changes
}

async function openSheet(entry) {
	await flushDraft();
	setStatus("Loading " + entry + " ...");
	const view = await api("/api/sheet?archive=" + encodeURIComponent(S.archive) + "&sheet=" + encodeURIComponent(entry));
	S.image = await loadImage("/sheet.png?archive=" + encodeURIComponent(S.archive) + "&sheet=" + encodeURIComponent(entry) + "&v=" + encodeURIComponent(view.stamp));
	S.sheet = entry;
	S.view = view;
	S.stamp = view.stamp;
	S.manifestHash = view.manifest_hash;
	S.base = clone(view.saved || empty());
	S.work = view.draft ? clone(view.draft.manifest) : clone(S.base);
	S.seeded = new Set(view.draft ? view.draft.seeded : []);
	S.conflicts = new Set();
	S.selected = new Set();
	S.anchor = null;
	S.suggestions = [];
	$("sheet_title").textContent = entry;
	$("sheet_info").textContent = view.meta.frame_count + " frames, " + view.meta.width + "x" + view.meta.height + " -> " + view.manifest_entry;
	$("seed_button").disabled = false;
	buildGrid();
	renderSheets();
	touch();
	renderSelection();
	setStatus(view.saved ? "Loaded saved manifest" : (view.draft ? "Restored your unsaved draft" : "No manifest yet"), "");
}

function buildGrid() {
	const grid = $("grid");
	grid.textContent = "";
	S.cells = [];
	for (let i = 0; i < frameCount(); i++) {
		const cell = el("div", "cell");
		cell.dataset.index = i;
		const art = el("div", "art");
		const canvas = document.createElement("canvas");
		art.appendChild(canvas);
		cell.appendChild(art);
		cell.appendChild(el("span", "idx", String(i)));
		cell.appendChild(el("div", "label"));
		cell.addEventListener("click", (event) => selectFrame(i, event));
		grid.appendChild(cell);
		S.cells.push({ cell, canvas, label: cell.lastChild });
	}
	redrawCanvases();
}

function redrawCanvases() {
	S.cells.forEach((c, i) => {
		const rect = S.view.meta.frames[i];
		const scale = Math.min(MAX_SCALE, THUMB_PX / Math.max(rect.w, rect.h, 1));
		c.canvas.width = Math.max(1, Math.round(rect.w * scale));
		c.canvas.height = Math.max(1, Math.round(rect.h * scale));
		const context = c.canvas.getContext("2d");
		context.imageSmoothingEnabled = false;
		context.clearRect(0, 0, c.canvas.width, c.canvas.height);
		context.drawImage(S.image, rect.x, rect.y, rect.w, rect.h, 0, 0, c.canvas.width, c.canvas.height);
	});
}

function updateCells() {
	S.cells.forEach((c, i) => {
		const names = namesAt(i), ranges = rangesAt(i);
		const parts = names.concat(ranges.map((r) => r.name + ":" + r.label));
		c.label.textContent = parts.join(" ");
		c.label.className = "label" + (names.some((n) => S.seeded.has(n)) ? " seeded" : (names.length === 0 && ranges.length ? " range" : ""));
		c.cell.classList.toggle("named", names.length > 0);
		c.cell.classList.toggle("in_range", ranges.length > 0);
		c.cell.classList.toggle("selected", S.selected.has(i));
	});
}

// ---- selection and the side panel -------------------------------------------------------------------------------

function selectFrame(index, event) {
	if (event.shiftKey && S.anchor !== null) {
		S.selected = new Set();
		for (let i = Math.min(S.anchor, index); i <= Math.max(S.anchor, index); i++) S.selected.add(i);
	} else if (event.ctrlKey || event.metaKey) {
		if (S.selected.has(index)) S.selected.delete(index); else S.selected.add(index);
		S.anchor = index;
	} else {
		S.selected = new Set([index]);
		S.anchor = index;
	}
	updateCells();
	renderSelection();
}

function contiguousSelection() {
	const list = [...S.selected].sort((a, b) => a - b);
	if (list.length < 1) return null;
	return list.every((v, i) => v === list[0] + i) ? { start: list[0], count: list.length } : null;
}

function renderSelection() {
	const box = $("selection");
	box.textContent = "";
	const list = [...S.selected].sort((a, b) => a - b);
	if (!list.length) { box.appendChild(el("p", "muted", "Click a frame to name it. Shift-click extends, Ctrl-click toggles.")); return; }
	const span = contiguousSelection();
	box.appendChild(el("strong", "", list.length === 1 ? "Frame " + list[0] : (span ? "Frames " + span.start + "-" + (span.start + span.count - 1) + " (" + span.count + ")" : list.length + " frames (not contiguous)")));
	if (list.length === 1) {
		const row = el("div", "row");
		const input = document.createElement("input");
		input.placeholder = "frame name (snake_case)";
		const add = el("button", "", "Name frame");
		add.type = "button";
		const commit = () => { if (addFrameName(list[0], input.value.trim())) input.value = ""; };
		add.addEventListener("click", commit);
		input.addEventListener("keydown", (e) => { if (e.key === "Enter") commit(); });
		row.append(input, add);
		box.appendChild(row);
		setTimeout(() => input.focus(), 0);
	}
	if (span && span.count >= 2) {
		box.appendChild(el("div", "muted", "Define a named range over this selection"));
		const name = document.createElement("input");
		name.placeholder = "range name (snake_case)";
		const preset = document.createElement("select");
		preset.appendChild(new Option("no order labels", ""));
		for (const key of Object.keys(S.presets)) preset.appendChild(new Option(key + " (" + S.presets[key].join(",") + ")", key));
		preset.appendChild(new Option("custom ...", "custom"));
		for (const key of Object.keys(S.presets)) if (S.presets[key].length === span.count) preset.value = key;
		const custom = document.createElement("input");
		custom.placeholder = "labels, comma separated";
		custom.hidden = true;
		preset.addEventListener("change", () => { custom.hidden = preset.value !== "custom"; });
		const add = el("button", "", "Define range");
		add.type = "button";
		add.addEventListener("click", () => {
			let order = null;
			if (preset.value === "custom") order = custom.value.split(",").map((s) => s.trim()).filter(Boolean);
			else if (preset.value) order = S.presets[preset.value].slice();
			if (addRange(name.value.trim(), span.start, span.count, order)) name.value = "";
		});
		const r1 = el("div", "row"); r1.appendChild(name);
		const r2 = el("div", "row"); r2.append(preset, custom);
		const r3 = el("div", "row"); r3.appendChild(add);
		box.append(r1, r2, r3);
	}
}

function nameTaken(name) { return name in S.work.frames || name in S.work.ranges; }

function addFrameName(index, name) {
	if (!name) return false;
	if (nameTaken(name)) { setStatus("'" + name + "' is already used on this sheet", "bad"); return false; }
	S.work.frames[name] = index;
	touch();
	return true;
}

function addRange(name, start, count, order) {
	if (!name) return false;
	if (nameTaken(name)) { setStatus("'" + name + "' is already used on this sheet", "bad"); return false; }
	const body = { start, count };
	if (order && order.length) body.order = order;
	S.work.ranges[name] = body;
	touch();
	return true;
}

// ---- names list (keyed so a patch never rebuilds a row being edited) ---------------------------------------------

function renderNames() {
	const box = $("names");
	const existing = new Map([...box.children].map((c) => [c.dataset.key, c]));
	const keys = [];
	for (const n of Object.keys(S.work.frames).sort((a, b) => S.work.frames[a] - S.work.frames[b] || a.localeCompare(b))) keys.push("f:" + n);
	for (const n of Object.keys(S.work.ranges).sort((a, b) => S.work.ranges[a].start - S.work.ranges[b].start)) keys.push("r:" + n);
	let previous = null;
	for (const key of keys) {
		const name = key.slice(2), isFrame = key[0] === "f";
		let row = existing.get(key);
		if (!row) {
			row = el("div", "name_row");
			row.dataset.key = key;
			const input = document.createElement("input");
			input.value = name;
			input.addEventListener("change", () => renameKey(key, input));
			const value = document.createElement("input");
			value.type = "number";
			const remove = el("button", "small", "x");
			remove.type = "button";
			remove.title = "Remove";
			remove.addEventListener("click", () => removeKey(key));
			const kind = el("div", "kind");
			row.append(input, value, remove, kind);
			if (isFrame) {
				value.addEventListener("change", () => { S.work.frames[name] = parseInt(value.value, 10); touch(); });
			} else {
				value.disabled = true;
			}
			box.insertBefore(row, previous ? previous.nextSibling : box.firstChild);
		}
		existing.delete(key);
		const [input, value, , kind] = row.children;
		if (document.activeElement !== input) input.value = name;
		input.classList.toggle("bad", !NAME_RE.test(name));
		if (isFrame) { if (document.activeElement !== value) value.value = S.work.frames[name]; }
		else { value.value = S.work.ranges[name].start; }
		const notes = [];
		if (!isFrame) notes.push("range of " + S.work.ranges[name].count + (S.work.ranges[name].order ? " [" + S.work.ranges[name].order.join(",") + "]" : ""));
		if (S.seeded.has(name)) notes.push("seeded, not reviewed");
		if (S.conflicts.has(key)) notes.push("archive changed this too; your edit was kept");
		kind.textContent = notes.join(" - ");
		row.classList.toggle("conflict", S.conflicts.has(key));
		row.onclick = (event) => { if (event.target === row) focusKey(key); };
		if (previous && previous.nextSibling !== row) box.insertBefore(row, previous.nextSibling);
		previous = row;
	}
	for (const stale of existing.values()) stale.remove();
}

function focusKey(key) {
	const name = key.slice(2);
	const index = key[0] === "f" ? S.work.frames[name] : S.work.ranges[name].start;
	S.selected = new Set([index]);
	S.anchor = index;
	updateCells();
	renderSelection();
	S.cells[index].cell.scrollIntoView({ block: "nearest" });
}

function renameKey(key, input) {
	const old = key.slice(2), next = input.value.trim();
	const bucket = key[0] === "f" ? S.work.frames : S.work.ranges;
	if (!next || next === old) { input.value = old; return; }
	if (nameTaken(next)) { setStatus("'" + next + "' is already used on this sheet", "bad"); input.value = old; return; }
	bucket[next] = bucket[old];
	delete bucket[old];
	if (S.seeded.delete(old)) { /* a rename is a review */ }
	touch();
}

function removeKey(key) {
	const name = key.slice(2);
	delete (key[0] === "f" ? S.work.frames : S.work.ranges)[name];
	S.seeded.delete(name);
	touch();
}

// ---- seeding ----------------------------------------------------------------------------------------------------

async function seedSheet() {
	const data = await api("/api/seed", { sheet: S.sheet });
	const count = frameCount();
	let added = 0, skipped = 0;
	const taken = new Set(Object.values(S.work.frames));
	for (const name of Object.keys(data.frames)) {
		const index = data.frames[name];
		if (index >= count || nameTaken(name) || taken.has(index)) { skipped++; continue; }
		S.work.frames[name] = index;
		S.seeded.add(name);
		taken.add(index);
		added++;
	}
	S.suggestions = data.suggested_ranges;
	setStatus("Seeded " + added + " names (" + skipped + " skipped: index already named, name taken, or out of range)", added ? "good" : "warn");
	touch();
}

function renderSuggestions() {
	const box = $("suggestions");
	box.textContent = "";
	const open = S.suggestions.filter((s) => !(s.name in S.work.ranges));
	if (!open.length) return;
	box.appendChild(el("h3", "", "Suggested ranges"));
	for (const s of open) {
		const row = el("div", "suggest");
		row.appendChild(el("div", "", s.name + ": " + s.start + ".." + (s.start + s.count - 1) + " [" + s.order.join(",") + "]"));
		const accept = el("button", "small", "Use as range (drops its seeded frame names)");
		accept.type = "button";
		accept.addEventListener("click", () => {
			for (const name of Object.keys(S.work.frames)) {
				const i = S.work.frames[name];
				if (i >= s.start && i < s.start + s.count && S.seeded.has(name)) { delete S.work.frames[name]; S.seeded.delete(name); }
			}
			addRange(s.name, s.start, s.count, s.order);
		});
		row.appendChild(accept);
		box.appendChild(row);
	}
}

// ---- change plumbing --------------------------------------------------------------------------------------------

function touch() {
	updateCells();
	renderNames();
	renderSuggestions();
	updateButtons();
	clearTimeout(S.validateTimer);
	S.validateTimer = setTimeout(validateNow, VALIDATE_MS);
	clearTimeout(S.draftTimer);
	S.draftTimer = setTimeout(() => { S.draftTimer = 0; saveDraft(); }, DRAFT_MS);
}

async function validateNow() {
	if (!S.sheet) return;
	try {
		S.problems = await api("/api/validate", { archive: S.archive, sheet: S.sheet, manifest: S.work });
	} catch (error) {
		S.problems = { errors: ["validation failed: " + error.message], warnings: [] };
	}
	const box = $("problems");
	box.textContent = "";
	for (const e of S.problems.errors) box.appendChild(el("div", "error", e));
	for (const w of S.problems.warnings) box.appendChild(el("div", "warning", w));
	updateButtons();
}

async function saveDraft() {
	if (!S.sheet) return;
	try {
		await api("/api/draft", { archive: S.archive, sheet: S.sheet, draft: isDirty() ? { manifest: S.work, seeded: [...S.seeded] } : null });
	} catch (error) { /* the draft is a convenience; the page state is the truth */ }
}

function updateButtons() {
	const unsaved = isDirty();
	$("save_button").disabled = S.saving || !S.sheet || S.problems.errors.length > 0 || !unsaved;
	$("save_button").textContent = unsaved ? "Save to archive" : "Saved";
}

$("review_all").addEventListener("click", () => { S.seeded.clear(); touch(); });
$("seed_button").addEventListener("click", () => seedSheet().catch((e) => setStatus(e.message, "bad")));
$("save_button").addEventListener("click", () => save(false));
$("confirm_no").addEventListener("click", () => { $("confirm").hidden = true; });
$("confirm_yes").addEventListener("click", () => { $("confirm").hidden = true; save(true); });
$("archive").addEventListener("change", async () => {
	await flushDraft();
	S.archive = $("archive").value;
	S.sheet = null; S.view = null; S.work = empty(); S.base = empty();
	$("grid").textContent = ""; $("sheet_title").textContent = "Pick a sheet"; $("sheet_info").textContent = "";
	$("names").textContent = "";
	await loadSheets();
});

// ---- save -------------------------------------------------------------------------------------------------------

async function save(confirmClosed) {
	S.saving = true;
	updateButtons();
	setStatus("Saving ...");
	try {
		const result = await api("/api/save", { archive: S.archive, sheet: S.sheet, manifest: S.work,
			stamp: S.stamp, manifest_hash: S.manifestHash, confirm_closed: confirmClosed });
		S.base = clone(S.work);
		S.stamp = result.stamp;
		S.manifestHash = result.manifest_hash;
		S.conflicts.clear();
		S.seeded.clear();
		setStatus("Saved " + result.saved + " (" + result.bytes + " bytes), re-read and verified. " + result.guard, "good");
		await loadSheets();
		touch();
	} catch (error) {
		const data = error.data || {};
		if (data.error === "confirm_required") {
			$("confirm_text").textContent = data.message;
			$("confirm").hidden = false;
			setStatus("Waiting for your confirmation", "warn");
		} else if (data.error === "stale") {
			setStatus(data.message, "warn");
			await refresh();
		} else {
			setStatus(error.message + (data.detail && data.detail.errors ? " " + data.detail.errors.join("; ") : ""), "bad");
		}
	} finally {
		S.saving = false;
		updateButtons();
	}
}

// ---- live patching ----------------------------------------------------------------------------------------------

async function refresh() {
	await loadSheets();
	if (!S.sheet) return;
	const view = await api("/api/sheet?archive=" + encodeURIComponent(S.archive) + "&sheet=" + encodeURIComponent(S.sheet));
	const incoming = clone(view.saved || empty());
	const result = merge(S.base, S.work, incoming);
	S.work = result.manifest;
	for (const key of result.conflicts) S.conflicts.add(key);
	S.base = incoming;
	const sheetChanged = view.meta.frame_count !== frameCount() || S.view.stamp !== view.stamp;
	S.view = view;
	S.stamp = view.stamp;
	S.manifestHash = view.manifest_hash;
	if (sheetChanged) {
		S.image = await loadImage("/sheet.png?archive=" + encodeURIComponent(S.archive) + "&sheet=" + encodeURIComponent(S.sheet) + "&v=" + encodeURIComponent(view.stamp));
		if (S.cells.length !== view.meta.frame_count) {
			S.selected = new Set([...S.selected].filter((i) => i < view.meta.frame_count));
			buildGrid();
		} else {
			redrawCanvases();
		}
	}
	touch();
	const note = $("patched");
	note.hidden = false;
	note.textContent = "Archive changed - patched in place" + (result.conflicts.length ? "; " + result.conflicts.length + " edit(s) kept over the archive's" : "; your edits are kept");
	setTimeout(() => { note.hidden = true; }, PATCHED_NOTE_MS);
}

async function poll() {
	if (S.archive && !S.saving) {
		try {
			const data = await api("/api/version?archive=" + encodeURIComponent(S.archive));
			if (data.stamp !== S.stamp) await refresh();
		} catch (error) { setStatus("Server not answering: " + error.message, "warn"); }
	}
	setTimeout(poll, POLL_MS);
}

(async function start() {
	try {
		await loadArchives();
		await loadSheets();
		setStatus("Ready", "");
	} catch (error) { setStatus(error.message, "bad"); }
	setTimeout(poll, POLL_MS);
})();
