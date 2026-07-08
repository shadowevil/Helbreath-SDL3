# Item view review tool: a local web app for hand-verifying every item's atlas
# views (ground / inventory / equip), rendered as a faithful replica of the game's
# character test screen: the twelve animated action cells (9 fps, all layer
# compositing and tints), the panel doll with the equip overlay at its slot anchor,
# and the ground/pack views below - plus editing controls to correct the values.
#
#   python item_review_tool.py        starts http://127.0.0.1:8077 and opens it
#
# Reads  : the per-item view rows from docs/analysis/item_views_raw.json (items.json itself is now
#          the deduped display map, not per-item), plus the client assets the game draws:
#          assets/client/lang.json, assets/client/sprites/*.pak (body/underwear/hair/
#          equip_doll, item_atlases, items/<model>), the appearance tint tables from
#          projects/client/appearance_colors.h - paks extracted on demand via
#          paktool into a build cache.
# Writes : projects/tools/assetc/items_overrides.json (durable record of every hand correction;
#                                        generate_item_recipes.ps1 re-applies it, so regeneration
#                                        never loses your edits)
#          docs/analysis/item_views_raw.json (the same correction mirrored to the per-item sidecar
#                                        for immediate effect on reload)
#          build/itemreview/review_state.json (per-item verified checkmarks)

import json
import re
import http.server
import subprocess
import sys
import webbrowser
from pathlib import Path

repo = Path(__file__).resolve().parents[3]
paktool = repo / "build" / "bin" / "x64" / "debug" / "paktool.exe"
# items.json is now the deduped DISPLAY map; the per-item rows this tool reviews and corrects live
# in the raw sidecar. Corrections persist in items_overrides.json (durable) and mirror back to the
# raw for immediate effect; the generator rebuilds items.json from the item table + overrides.
raw_path = repo / "docs" / "analysis" / "item_views_raw.json"
lang_path = repo / "assets" / "client" / "data" / "lang.json"
colors_header = repo / "projects" / "client" / "appearance_colors.h"
overrides_path = repo / "projects" / "tools" / "assetc" / "items_overrides.json"
state_path = repo / "build" / "itemreview" / "review_state.json"
extract_dir = repo / "build" / "itemreview" / "atlas_browser"
port = 8077


def ensure_extracted(pak_path, name):
	# transparent cache of an assets pak, refreshed whenever the pak is newer
	manifest = extract_dir / name / "manifest.json"
	if manifest.exists() and manifest.stat().st_mtime >= pak_path.stat().st_mtime:
		return
	extract_dir.mkdir(parents=True, exist_ok=True)
	result = subprocess.run([str(paktool), "extract", str(pak_path), "-o", str(extract_dir)],
	                        capture_output=True, text=True)
	if result.returncode != 0:
		raise RuntimeError("paktool extract failed: " + result.stderr)


def find_pak(name):
	for candidate in [repo / "assets" / "client" / "sprites" / f"{name}.pak",
	                  repo / "assets" / "client" / "sprites" / "items" / f"{name}.pak"]:
		if candidate.exists():
			return candidate
	return None


def load_json(path, fallback):
	if path.exists():
		return json.loads(path.read_text(encoding="utf-8-sig"))
	return fallback


def parse_appearance_colors():
	# pull the tint tables out of the client header so the tool always matches the game
	text = colors_header.read_text(encoding="utf-8")
	tables = {}
	for name in ["skin_tints", "underwear_tints_male", "underwear_tints_female", "hair_tints"]:
		match = re.search(name + r"[^{]*\{(.*?)\};", text, re.DOTALL)
		triplets = re.findall(r"\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)", match.group(1))
		tables[name] = [[int(r), int(g), int(b)] for r, g, b in triplets]
	return tables


def lang_strings():
	doc = load_json(lang_path, {})
	return {key: value.get("enUS", key) for key, value in doc.items() if isinstance(value, dict)}


page = r"""<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<title>Helbreath item view review</title>
<style>
body { margin: 0; font: 13px/1.4 Tahoma, sans-serif; background: #2b2b2b; color: #ddd; display: flex; height: 100vh; }
#list { width: 310px; overflow-y: scroll; background: #222; border-right: 1px solid #444; flex-shrink: 0; }
#list .row { padding: 3px 8px; cursor: pointer; display: flex; gap: 6px; align-items: center; }
#list .row:hover { background: #333; }
#list .row.sel { background: #3a4a6b; }
#list .row.done { color: #8c8; }
#list .id { color: #888; width: 34px; text-align: right; }
#search { width: calc(100% - 18px); margin: 6px; padding: 4px; background: #111; color: #ddd; border: 1px solid #555; }
#main { flex: 1; overflow-y: auto; padding: 10px 16px; }
#screen { image-rendering: pixelated; border: 1px solid #555; display: block; }
.editors { display: flex; gap: 14px; flex-wrap: wrap; margin-top: 10px; }
.view { background: #333; border: 1px solid #555; padding: 6px 10px; border-radius: 4px; }
.view h3 { margin: 0 0 4px 0; font-size: 12px; color: #ffd27f; }
.controls { display: flex; gap: 4px; align-items: center; }
.controls input { width: 52px; background: #111; color: #ddd; border: 1px solid #555; padding: 3px; }
.controls select { background: #111; color: #ddd; border: 1px solid #555; padding: 3px; max-width: 220px; }
button { background: #44507a; color: #ddd; border: 1px solid #667; padding: 3px 10px; cursor: pointer; border-radius: 3px; }
button:hover { background: #566399; }
button.warn { background: #7a4444; }
#picker { position: fixed; inset: 40px; background: #1d1d1d; border: 2px solid #777; overflow-y: scroll; padding: 12px; display: none; z-index: 5; }
#picker .cell { display: inline-block; margin: 3px; padding: 3px; border: 1px solid #444; cursor: pointer; text-align: center; vertical-align: top; }
#picker .cell:hover { border-color: #ffd27f; background: #333; }
#picker .cell.cur { border-color: #8c8; background: #2c3c2c; }
#picker .cell div { font-size: 10px; color: #999; }
#picker canvas { background: #7c7c7c; image-rendering: pixelated; }
#bar { position: fixed; right: 16px; top: 10px; display: flex; gap: 8px; align-items: center; z-index: 6; }
#status { color: #8c8; }
.modified { color: #f7b; }
#title { margin: 0 0 8px 0; }
#title .gender { font-size: 12px; color: #9bd; }
</style>
</head>
<body>
<div id="list"><input id="search" placeholder="filter: name, id, model..."><div id="rows"></div></div>
<div id="main">
  <h2 id="title"></h2>
  <canvas id="screen" width="640" height="480"></canvas>
  <div class="editors" id="editors"></div>
</div>
<div id="picker"></div>
<div id="bar">
  <span id="status"></span>
  <button onclick="markVerified()">verified [V]</button>
  <button onclick="save()">save changes [Ctrl+S]</button>
</div>
<script>
window.onerror = function (message, source, line, column) {
  document.title = "JSERR " + message + " @" + line + ":" + column;
};
</script>
<script>
// ---- faithful constants from character_test_screen.cpp ------------------------
const GRID_COLUMNS = 4, CELL_W = 125, CELL_H = 138, GRID_TOP = 16;
const ANCHOR_Y = 96, LABEL_Y = 104, ANIMATION_FPS = 9.0, DIRECTIONS = 8;
const DOLL_CENTER_X = 570;
const BG = "rgb(124,124,124)";
const LABEL_COLOR = "rgb(36,36,40)", LABEL_SHADOW = "rgb(208,208,208)";
const STATUS_COLOR = "rgb(24,24,28)";
const ANCHORS = [ // equip position -> doll-relative anchor, from the original dialog
  [171,290,171,290],[72,135,72,139],[171,290,171,290],[171,290,171,290],
  [171,290,171,290],[171,290,171,290],[35,120,35,120],[90,170,84,175],
  [57,186,60,191],[57,186,60,191],[32,193,32,193],[98,182,98,182],[41,137,45,143]];

let data = null, sheets = [], sel = -1, state = {}, overrides = {}, dirty = false;
let colors = null, lang = {};
let female = false, skin = 0, underwearColor = 0, hairStyle = 0, hairColor = 0;
let direction = 4, equipState = 1, startTime = performance.now();

// ---- pak sheet loading and tint caching ---------------------------------------
const pakCache = {}, tintCache = {};
function getPak(name) {
  if (!pakCache[name]) {
    pakCache[name] = {frames: null, images: {}, missing: false};
    fetch("/pak/" + name).then(r => r.ok ? r.json() : null).then(frames => {
      if (frames) pakCache[name].frames = frames; else pakCache[name].missing = true;
    });
  }
  return pakCache[name];
}
function getSheet(name, sprite) {
  const pak = getPak(name);
  if (!pak.images[sprite]) {
    const image = new Image();
    image.src = `/pak/${name}/${sprite}`;
    pak.images[sprite] = image;
  }
  const image = pak.images[sprite];
  return image.complete && image.naturalWidth > 0 ? image : null;
}
function getTinted(name, sprite, tint) {
  if (!tint || (tint[0] === 255 && tint[1] === 255 && tint[2] === 255)) return getSheet(name, sprite);
  const key = `${name}|${sprite}|${tint}`;
  if (tintCache[key]) return tintCache[key];
  const sheet = getSheet(name, sprite);
  if (!sheet) return null;
  const off = document.createElement("canvas");
  off.width = sheet.naturalWidth; off.height = sheet.naturalHeight;
  const ctx = off.getContext("2d");
  ctx.drawImage(sheet, 0, 0);
  ctx.globalCompositeOperation = "multiply";
  ctx.fillStyle = `rgb(${tint[0]},${tint[1]},${tint[2]})`;
  ctx.fillRect(0, 0, off.width, off.height);
  ctx.globalCompositeOperation = "destination-in";
  ctx.drawImage(sheet, 0, 0);
  tintCache[key] = off;
  return off;
}

// sprite::draw_tinted semantics: destination = position + frame pivot
function drawSprite(ctx, pakName, sprite, frame, x, y, tint) {
  const pak = getPak(pakName);
  if (!pak.frames || !pak.frames[sprite]) return;
  const rect = pak.frames[sprite][frame];
  if (!rect || rect.width < 1) return;
  const source = getTinted(pakName, sprite, tint);
  if (!source) return;
  ctx.drawImage(source, rect.x, rect.y, rect.width, rect.height,
                x + rect.pivot_x, y + rect.pivot_y, rect.width, rect.height);
}

function drawShadowedText(ctx, text, x, y, color, shadow) {
  ctx.font = "11px Tahoma";
  ctx.textBaseline = "top";
  ctx.fillStyle = shadow;
  for (const [dx, dy] of [[0, 1], [1, 1], [1, 0]]) ctx.fillText(text, x + dx, y + dy);
  ctx.fillStyle = color;
  ctx.fillText(text, x, y);
}

// ---- the test screen replica ---------------------------------------------------
const ACTION_IDS = ["stand_peace","stand_combat","walk_peace","walk_combat","run",
  "attack_peace","attack_combat","bow_attack","spell_charge","pickup","hit","dying"];

function renderScreen() {
  const canvas = document.getElementById("screen");
  const ctx = canvas.getContext("2d");
  ctx.imageSmoothingEnabled = false;
  ctx.fillStyle = BG;
  ctx.fillRect(0, 0, 640, 480);
  if (!data || sel < 0) { requestAnimationFrame(renderScreen); return; }

  const it = data.items[sel];
  const sex = female ? "female" : "male";
  const bodyPak = "body_" + sex, underwearPak = "underwear_" + sex;
  const hairPak = "hair_" + sex, dollPak = "equip_doll_" + sex;
  const elapsed = (performance.now() - startTime) / 1000;
  const skinTint = colors.skin_tints[skin];
  const underwearTint = colors[female ? "underwear_tints_female" : "underwear_tints_male"][underwearColor];
  const hairTint = colors.hair_tints[hairColor];
  const body = getPak(bodyPak);

  for (let action = 0; action < 12 && body.frames; action++) {
    const column = action % GRID_COLUMNS, row = Math.floor(action / GRID_COLUMNS);
    const anchorX = column * CELL_W + CELL_W / 2;
    const anchorY = GRID_TOP + row * CELL_H + ANCHOR_Y;
    const total = body.frames[action] ? body.frames[action].length : 0;
    if (!total) continue;
    const perDirection = Math.floor(total / DIRECTIONS);
    const step = Math.floor(elapsed * ANIMATION_FPS) % perDirection;
    const frame = direction * perDirection + step;

    drawSprite(ctx, bodyPak, action, frame, anchorX, anchorY, skinTint);
    drawSprite(ctx, underwearPak, action, frame, anchorX, anchorY, underwearTint);
    drawSprite(ctx, hairPak, hairStyle * 12 + action, frame, anchorX, anchorY, hairTint);
    if (equipState !== 0 && it.model) {
      const itemPak = getPak(it.model);
      const itemSprite = action + (female ? 12 : 0);
      if (itemPak.frames && itemPak.frames[itemSprite] &&
          itemPak.frames[itemSprite].length >= DIRECTIONS) {
        drawSprite(ctx, it.model, itemSprite, frame, anchorX, anchorY, null);
      }
    }
    const label = lang["test.action_" + ACTION_IDS[action]] || ACTION_IDS[action];
    ctx.font = "11px Tahoma";
    drawShadowedText(ctx, label, anchorX - ctx.measureText(label).width / 2,
                     GRID_TOP + row * CELL_H + LABEL_Y, LABEL_COLOR, LABEL_SHADOW);
  }

  // panel doll, vertically centered at the right edge
  const doll = getPak(dollPak);
  if (doll.frames && doll.frames[0] && doll.frames[0][0]) {
    const bodyFrame = doll.frames[0][0];
    const dollLeft = DOLL_CENTER_X - Math.floor(bodyFrame.width / 2);
    const dollTop = Math.floor((480 - bodyFrame.height) / 2);
    const baseX = dollLeft - bodyFrame.pivot_x, baseY = dollTop - bodyFrame.pivot_y;
    drawSprite(ctx, dollPak, 0, 0, baseX, baseY, skinTint);
    drawSprite(ctx, dollPak, 1, 0, baseX, baseY, underwearTint);
    drawSprite(ctx, dollPak, 2, hairStyle, baseX, baseY, hairTint);

    const equipFrame = it[female ? "equip_frame_female" : "equip_frame_male"];
    if (equipState !== 0 && equipFrame !== null && equipFrame !== undefined) {
      const pos = (it.equip_pos >= 1 && it.equip_pos <= 12) ? it.equip_pos : 0;
      const anchor = ANCHORS[pos];
      const dx = (female ? anchor[2] : anchor[0]) - 171;
      const dy = (female ? anchor[3] : anchor[1]) - 290;
      drawAtlas(ctx, 2, equipFrame, baseX + dx, baseY + dy, false);
    }
    const dollLabel = lang["test.doll"] || "panel doll";
    ctx.font = "11px Tahoma";
    drawShadowedText(ctx, dollLabel, DOLL_CENTER_X - ctx.measureText(dollLabel).width / 2,
                     dollTop + bodyFrame.height + 8, LABEL_COLOR, LABEL_SHADOW);

    const viewY = dollTop + bodyFrame.height + 26;
    drawAtlas(ctx, 0, it.ground_frame, DOLL_CENTER_X - 34, viewY, true);
    drawAtlas(ctx, 1, it.pack_frame, DOLL_CENTER_X + 14, viewY, true);
  }

  const status = `${lang[female ? "test.female" : "test.male"]}   ${lang["test.skin"]} ${skin}   ` +
    `${lang["test.underwear"]} ${underwearColor}   ${lang["test.hair_style"]} ${hairStyle}   ` +
    `${lang["test.hair_color"]} ${hairColor}   ${lang["test.direction"]} ${direction}   ` +
    `${lang["test.equip"]} ${equipState}`;
  drawShadowedText(ctx, status, 8, 444, STATUS_COLOR, LABEL_SHADOW);
  drawShadowedText(ctx, lang["test.help"] || "", 8, 462, STATUS_COLOR, LABEL_SHADOW);
  requestAnimationFrame(renderScreen);
}

function drawAtlas(ctx, sprite, frame, x, y, cancelPivot) {
  if (frame === null || frame === undefined || frame < 0) return;
  const rect = (data.manifest[sprite] || [])[frame];
  if (!rect || rect.width < 1 || !sheets[sprite]) return;
  const px = cancelPivot ? x : x + rect.pivot_x;
  const py = cancelPivot ? y : y + rect.pivot_y;
  ctx.drawImage(sheets[sprite], rect.x, rect.y, rect.width, rect.height, px, py, rect.width, rect.height);
}

// ---- list, selection, editing --------------------------------------------------
const viewDefs = [
  {key: "ground_frame", sprite: 0, label: "ground (drop)"},
  {key: "pack_frame", sprite: 1, label: "inventory (pack)"},
  {key: "equip_frame_male", sprite: 2, label: "equip overlay (male)"},
  {key: "equip_frame_female", sprite: 2, label: "equip overlay (female)"},
];

async function boot() {
  try {
    data = await (await fetch("/data")).json();
    state = data.state; overrides = data.overrides;
    colors = data.colors; lang = data.lang;
    for (let i = 0; i < 3; i++) {
      sheets[i] = new Image();
      sheets[i].src = "/sheet/" + i;
      await sheets[i].decode();
    }
    renderList();
    selectItem(0);
    document.getElementById("search").addEventListener("input", renderList);
    document.addEventListener("keydown", onKey);
    requestAnimationFrame(renderScreen);
  } catch (error) {
    document.getElementById("rows").textContent = "boot failed: " + (error.stack || error);
  }
}

function rowsFiltered() {
  const q = document.getElementById("search").value.toLowerCase();
  return data.items.map((it, i) => ({it, i})).filter(({it}) =>
    !q || it.name.toLowerCase().includes(q) || String(it.id) === q ||
    (it.model || "").toLowerCase().includes(q));
}

function renderList() {
  const rows = rowsFiltered();
  document.getElementById("rows").innerHTML = rows.map(({it, i}) =>
    `<div class="row ${i === sel ? "sel" : ""} ${state[it.id] ? "done" : ""}" onclick="selectItem(${i})">` +
    `<span class="id">${it.id}</span><span>${state[it.id] ? "[ok] " : ""}${it.name}</span></div>`).join("");
  updateStatus();
}

function updateStatus() {
  const done = data.items.filter(it => state[it.id]).length;
  document.getElementById("status").innerHTML =
    `${done}/${data.items.length} verified` + (dirty ? ' &middot; <span class="modified">unsaved edits</span>' : "");
}

function selectItem(i) {
  sel = i;
  const it = data.items[i];
  const genderName = ["unisex", "male only", "female only"][it.gender] || "?";
  if (it.gender === 1) female = false;
  if (it.gender === 2) female = true;
  document.getElementById("title").innerHTML =
    `${it.id} &mdash; ${it.name} <span class="gender">(${genderName}` +
    `${it.model ? ", model " + it.model : ""}, equip position ${it.equip_pos}, color ${it.color})` +
    (overrides[it.id] ? ' <span class="modified">has hand corrections</span>' : "") + `</span>`;
  document.getElementById("editors").innerHTML = viewDefs.map((v, vi) => `
    <div class="view"><h3>${v.label}</h3>
      <div class="controls">
        <button onclick="step(${vi},-1)">&lt;</button>
        <input id="in${vi}" value="${it[v.key] ?? ""}" onchange="setFrame(${vi}, this.value)">
        <button onclick="step(${vi},1)">&gt;</button>
        <button onclick="openPicker(${vi})">pick...</button>
        <button class="warn" onclick="setFrame(${vi}, '')">none</button>
      </div>
    </div>`).join("") + `
    <div class="view"><h3>worn-art pack (model)</h3>
      <div class="controls">
        <select id="modelsel" onchange="setModel(this.value)">
          <option value="">(none)</option>
          ${data.models.map(m => `<option value="${m}" ${m === it.model ? "selected" : ""}>${m}</option>`).join("")}
        </select>
      </div>
    </div>`;
  renderList();
}

function setFrame(vi, value) {
  const it = data.items[sel];
  const v = viewDefs[vi];
  const parsed = value === "" || value === null ? null : Math.max(0, Math.min(data.manifest[v.sprite].length - 1, parseInt(value)));
  it[v.key] = Number.isNaN(parsed) ? null : parsed;
  if (!overrides[it.id]) overrides[it.id] = {};
  overrides[it.id][v.key] = it[v.key];
  dirty = true;
  document.getElementById("in" + vi).value = it[v.key] ?? "";
  updateStatus();
}

function step(vi, delta) {
  const current = data.items[sel][viewDefs[vi].key];
  setFrame(vi, current === null || current === undefined ? 0 : current + delta);
}

function setModel(value) {
  const it = data.items[sel];
  it.model = value === "" ? null : value;
  if (!overrides[it.id]) overrides[it.id] = {};
  overrides[it.id].model = it.model;
  dirty = true;
  updateStatus();
}

let pickerView = -1;
function openPicker(vi) {
  pickerView = vi;
  const v = viewDefs[vi];
  const current = data.items[sel][v.key];
  const picker = document.getElementById("picker");
  picker.innerHTML = `<h3>${v.label}: click a frame (Esc closes)</h3>` +
    data.manifest[v.sprite].map((r, f) =>
      `<div class="cell ${f === current ? "cur" : ""}" onclick="pickFrame(${f})">` +
      `<canvas id="pk${f}" width="64" height="64"></canvas><div>${f}</div></div>`).join("");
  picker.style.display = "block";
  data.manifest[v.sprite].forEach((r, f) => {
    const canvas = document.getElementById("pk" + f);
    const ctx = canvas.getContext("2d");
    ctx.imageSmoothingEnabled = false;
    if (r.width < 1) return;
    const s = Math.min(2, 64 / r.width, 64 / r.height);
    ctx.drawImage(sheets[v.sprite], r.x, r.y, r.width, r.height,
      (64 - r.width * s) / 2, (64 - r.height * s) / 2, r.width * s, r.height * s);
  });
  const cur = picker.querySelector(".cell.cur");
  if (cur) cur.scrollIntoView({block: "center"});
}

function pickFrame(f) {
  document.getElementById("picker").style.display = "none";
  setFrame(pickerView, f);
}

function markVerified() {
  const it = data.items[sel];
  state[it.id] = !state[it.id];
  fetch("/state", {method: "POST", body: JSON.stringify(state)});
  const rows = rowsFiltered();
  const pos = rows.findIndex(r => r.i === sel);
  if (state[it.id] && pos >= 0 && pos + 1 < rows.length) selectItem(rows[pos + 1].i);
  else renderList();
}

async function save() {
  const response = await fetch("/save", {method: "POST",
    body: JSON.stringify({items: data.items, overrides: overrides})});
  if (response.ok) { dirty = false; updateStatus(); }
  else alert("save failed: " + await response.text());
}

// game-faithful keys (U/H/C/S/G/W, left-right rotate) plus tool keys
// (up/down list, V verified, Ctrl+S save)
function onKey(event) {
  if (event.target.tagName === "INPUT") return;
  const key = event.key.toLowerCase();
  if (event.ctrlKey && key === "s") { save(); event.preventDefault(); return; }
  if (event.key === "Escape") document.getElementById("picker").style.display = "none";
  else if (key === "v") markVerified();
  else if (key === "u") underwearColor = (underwearColor + 1) % colors.underwear_tints_male.length;
  else if (key === "h") hairStyle = (hairStyle + 1) % 8;
  else if (key === "c") hairColor = (hairColor + 1) % colors.hair_tints.length;
  else if (key === "s") skin = (skin + 1) % colors.skin_tints.length;
  else if (key === "g") female = !female;
  else if (key === "w") equipState = (equipState + 1) % 2;
  else if (event.key === "ArrowLeft") direction = (direction + 7) % 8;
  else if (event.key === "ArrowRight") direction = (direction + 1) % 8;
  else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
    const rows = rowsFiltered();
    const pos = rows.findIndex(r => r.i === sel);
    const next = pos + (event.key === "ArrowDown" ? 1 : -1);
    if (next >= 0 && next < rows.length) selectItem(rows[next].i);
    event.preventDefault();
  }
}
boot();
</script>
</body>
</html>
"""


class handler(http.server.BaseHTTPRequestHandler):
	def log_message(self, fmt, *args):
		pass

	def send_payload(self, payload, content_type):
		self.send_response(200)
		self.send_header("Content-Type", content_type)
		self.send_header("Content-Length", str(len(payload)))
		self.end_headers()
		self.wfile.write(payload)

	def do_GET(self):
		if self.path == "/":
			self.send_payload(page.encode("utf-8"), "text/html; charset=utf-8")
			return
		if self.path == "/data":
			manifest = load_json(extract_dir / "item_atlases" / "manifest.json", {})
			frames = [sprite["frames"] for sprite in manifest.get("sprites", [])]
			models = sorted(p.stem for p in (repo / "assets" / "sprites" / "items").glob("*.pak"))
			payload = {
				"items": load_json(raw_path, {}).get("items", []),
				"manifest": frames,
				"state": load_json(state_path, {}),
				"overrides": load_json(overrides_path, {}).get("overrides", {}),
				"colors": parse_appearance_colors(),
				"lang": lang_strings(),
				"models": models,
			}
			self.send_payload(json.dumps(payload).encode("utf-8"), "application/json")
			return
		if self.path.startswith("/sheet/"):
			index = int(self.path.rsplit("/", 1)[1])
			sheet = extract_dir / "item_atlases" / f"item_atlases_{index:03}.png"
			self.send_payload(sheet.read_bytes(), "image/png")
			return
		if self.path.startswith("/pak/"):
			# any assets pak, served like the game reads it: manifest json (frame
			# rects per sprite) or a single sheet image
			parts = self.path.split("/")
			name = Path(parts[2]).name
			pak_path = find_pak(name)
			if pak_path is None:
				self.send_response(404)
				self.end_headers()
				return
			ensure_extracted(pak_path, name)
			if len(parts) == 3:
				manifest = load_json(extract_dir / name / "manifest.json", {})
				frames = [sprite["frames"] for sprite in manifest.get("sprites", [])]
				self.send_payload(json.dumps(frames).encode("utf-8"), "application/json")
			else:
				sheet = extract_dir / name / f"{name}_{int(parts[3]):03}.png"
				self.send_payload(sheet.read_bytes(), "image/png")
			return
		self.send_response(404)
		self.end_headers()

	def do_POST(self):
		body = self.rfile.read(int(self.headers["Content-Length"]))
		if self.path == "/state":
			state_path.parent.mkdir(parents=True, exist_ok=True)
			state_path.write_text(json.dumps(json.loads(body), indent=1), encoding="utf-8")
			self.send_payload(b"ok", "text/plain")
			return
		if self.path == "/save":
			incoming = json.loads(body)
			current = load_json(raw_path, {})
			current["items"] = incoming["items"]
			raw_path.write_text(json.dumps(current, indent=2), encoding="utf-8")
			overrides_doc = {
				"notes": "hand corrections from item_review_tool.py, applied on top of "
				         "generated values by generate_item_recipes.ps1 - do not delete",
				"overrides": incoming["overrides"],
			}
			overrides_path.write_text(json.dumps(overrides_doc, indent=2), encoding="utf-8")
			self.send_payload(b"ok", "text/plain")
			return
		self.send_response(404)
		self.end_headers()


def main():
	ensure_extracted(repo / "assets" / "sprites" / "item_atlases.pak", "item_atlases")
	address = ("127.0.0.1", port)
	server = http.server.ThreadingHTTPServer(address, handler)
	url = f"http://127.0.0.1:{port}/"
	print(f"item review tool: {url}  (Ctrl+C stops)")
	if "--no-browser" not in sys.argv:
		webbrowser.open(url)
	try:
		server.serve_forever()
	except KeyboardInterrupt:
		print("stopped")


if __name__ == "__main__":
	main()