"""Game data the builder needs: the display registry, item equip positions and names, and the colour palette.

- display registry: data/items.json inside items.hba (what client/item_catalog.cpp loads).
- equip_position, color_id, names, palette: the hb_world database (read-only SELECT through Invoke-HbMysql),
  cached to working/npc_builds/_cache/db_catalog.json so the editor works with the database down.
  The palette falls back to the INSERTs in stage/server/db/world/data/*.sql when neither is available.
"""

import glob
import io
import json
import os
import re
import subprocess

import numpy as np
from PIL import Image

import npc_config as cfg

DB_CACHE = os.path.join(cfg.CACHE_DIR, "db_catalog.json")
QUERY_FILE = os.path.join(cfg.CACHE_DIR, "db_query.ps1")
POWERSHELL = "powershell"
ITEM_QUERY = ("SELECT i.display_id, i.equip_position, i.color_id, i.item_name, COALESCE(l.text, '') "
	"FROM items i LEFT JOIN localization l ON l.`key` = CONCAT('item.', i.item_name, '.name') "
	"AND l.locale = 'enUS' ORDER BY i.id")
PALETTE_QUERY = "SELECT `usage`, id, red, green, blue FROM appearance_colors ORDER BY `usage`, id"
SQL_PALETTE_ROW = re.compile(r"\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\)")
SQL_PALETTE_INSERT = re.compile(r"INSERT INTO `appearance_colors`[^;]*;", re.S)
DB_TIMEOUT_SECONDS = 60


def query_db(sql):
	"""Run one SELECT on hb_world; returns tab-split rows."""
	os.makedirs(cfg.CACHE_DIR, exist_ok=True)
	script = ("[Console]::OutputEncoding = [System.Text.Encoding]::UTF8\n. '{}'\n"
		"Invoke-HbMysql -Query @'\n{}\n'@ -Schema 'hb_world'\n").format(cfg.DB_SCRIPT, sql)
	with open(QUERY_FILE, "w", encoding="utf-8") as handle:
		handle.write(script)
	result = subprocess.run([POWERSHELL, "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
		QUERY_FILE], capture_output=True, timeout=DB_TIMEOUT_SECONDS)
	if result.returncode != 0:
		raise RuntimeError(result.stderr.decode("utf-8", "replace").strip()[:300])
	text = result.stdout.decode("utf-8", "replace")
	return [line.split("\t") for line in text.splitlines() if line.strip()]


def palette_from_sql():
	"""Fallback: every appearance_colors INSERT row in the world migrations, in file order (later wins)."""
	rows = {}
	for path in sorted(glob.glob(os.path.join(cfg.REPO, "stage", "server", "db", "world", "data", "*.sql"))):
		with open(path, "r", encoding="utf-8", errors="replace") as handle:
			text = handle.read()
		for block in SQL_PALETTE_INSERT.findall(text):
			for usage, color_id, red, green, blue in SQL_PALETTE_ROW.findall(block):
				rows[(int(usage), int(color_id))] = [int(red), int(green), int(blue)]
	return [[u, i, *rgb] for (u, i), rgb in sorted(rows.items())]


def load_db_catalog(refresh=False):
	"""{"source", "palette": [[usage,id,r,g,b]], "items": [[display_id,equip_position,color_id,key,name]]}."""
	if not refresh and os.path.isfile(DB_CACHE):
		with open(DB_CACHE, "r", encoding="utf-8") as handle:
			return json.load(handle)
	try:
		items = [[int(r[0]), int(r[1]), int(r[2]), r[3], r[4] if len(r) > 4 else ""] for r in query_db(ITEM_QUERY)]
		palette = [[int(v) for v in r] for r in query_db(PALETTE_QUERY)]
		catalog = {"source": "hb_world", "palette": palette, "items": items}
		os.makedirs(cfg.CACHE_DIR, exist_ok=True)
		with open(DB_CACHE, "w", encoding="utf-8") as handle:
			json.dump(catalog, handle)
		return catalog
	except Exception as error:
		cfg.log_line("database unavailable ({}); palette from migrations, no item positions".format(error))
		if os.path.isfile(DB_CACHE):
			with open(DB_CACHE, "r", encoding="utf-8") as handle:
				return json.load(handle)
		return {"source": "migrations", "palette": palette_from_sql(), "items": []}


# Models with no item row in hb_world get a position guessed from the model name (first keyword hit wins).
POSITION_KEYWORDS = (
	(cfg.EP_BACK, ("cape", "mantle")),
	(cfg.EP_LEFT_HAND, ("shield",)),
	(cfg.EP_BOW, ("bow",)),
	(cfg.EP_HEAD, ("helm", "cap", "hat", "hood", "crown", "temple")),
	(cfg.EP_FEET, ("boots", "shoes", "sandal")),
	(cfg.EP_PANTS, ("legging", "hose", "trouser", "pants", "skirt")),
	(cfg.EP_UNDER_ARMOR, ("hauberk", "bodice", "chemise", "shirt", "tunic")),
	(cfg.EP_BODY, ("armor", "mail", "plate", "robe", "vest", "jacket", "cuirass")),
	(cfg.EP_TWO_HAND, ("staff", "greatsword", "giantsword", "claymore", "halberd", "spear")),
	(cfg.EP_RIGHT_HAND, ("sword", "axe", "hammer", "wand", "dagger", "dirk", "mace", "rapier", "blade", "scimitar",
		"katana", "flail", "club", "knife", "gradius")),
)


def guess_position(model):
	lowered = model.lower()
	for position, words in POSITION_KEYWORDS:
		if any(word in lowered for word in words):
			return position
	return cfg.EP_NONE


def humanize(key):
	return key.replace("_", " ").title()


class catalog:
	def __init__(self, store, refresh_db=False):
		self.store = store
		db = load_db_catalog(refresh_db)
		self.source = db["source"]
		self.palette = {}
		for usage, color_id, red, green, blue in db["palette"]:
			self.palette.setdefault(usage, {})[color_id] = (red, green, blue)
		self.item_info = {}
		for display_id, position, color_id, key, name in db["items"]:
			entry = self.item_info.setdefault(display_id, {"names": [], "position": 0, "color_id": 0})
			label = name or humanize(key)
			if label not in entry["names"]:
				entry["names"].append(label)
			if entry["position"] == 0 and position != 0:
				entry["position"] = position
				entry["color_id"] = color_id
		document = json.loads(store.read_text(cfg.ITEMS_HBA, cfg.ITEMS_JSON_ENTRY))
		self.displays = {d["display_id"]: d for d in document["displays"]}
		self.inventory = None

	def color_of(self, usage, color_id):
		"""client/appearance_colors.cpp color_of: an unknown id settles on the usage's first row; none = white."""
		rows = self.palette.get(usage, {})
		if color_id in rows:
			return rows[color_id]
		if rows:
			return rows[min(rows)]
		return (cfg.CHANNEL_MAX,) * 3

	def model_of(self, display_id):
		display = self.displays.get(display_id)
		return (display or {}).get("model") or ""

	def equip_position_of(self, display_id):
		"""The item row's position, else a guess from the model name (see describe_items 'guessed')."""
		return self.item_info.get(display_id, {}).get("position", 0) or guess_position(self.model_of(display_id))

	def describe_items(self):
		"""One row per display with a model: the picker list."""
		rows = []
		for display_id in sorted(self.displays):
			model = self.model_of(display_id)
			if not model:
				continue
			info = self.item_info.get(display_id, {})
			position = info.get("position", 0)
			guessed = position == 0
			position = position or guess_position(model)
			rows.append({"display_id": display_id, "model": model, "name": " / ".join(info.get("names", [])) or model,
				"position": position, "guessed": guessed,
				"position_name": cfg.EQUIP_POSITION_NAMES.get(position, "?"),
				"default_color_id": info.get("color_id", 0)})
		return rows

	def palette_json(self):
		return {str(u): [{"id": i, "rgb": list(rgb)} for i, rgb in sorted(rows.items())]
			for u, rows in self.palette.items()}

	def icon_png(self, display_id):
		"""The display's inventory icon as PNG bytes, or None (cropped verbatim, no resampling)."""
		if self.inventory is None:
			self.inventory = False
			for name in cfg.INVENTORY_SHEET_NAMES:
				sheet = self.store.sheet(cfg.ITEMS_HBA, cfg.ITEM_ATLAS_GROUP + name)
				if sheet is not None:
					self.inventory = sheet
					break
		display = self.displays.get(display_id)
		if not self.inventory or not display:
			return None
		for key in ("male", "female"):
			view = display.get(key) or {}
			frame = view.get("inventory_frame", view.get("pack_frame"))
			if isinstance(frame, int) and 0 <= frame < len(self.inventory.frames):
				buffer = io.BytesIO()
				Image.fromarray(np.ascontiguousarray(self.inventory.frame_image(frame)), "RGBA").save(buffer, "PNG")
				return buffer.getvalue()
		return None
