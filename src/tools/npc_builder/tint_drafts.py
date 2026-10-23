"""Draft item tints: tool-owned state, never written to the game database.

Drafts live in working/npc_builds/_tints/drafts.json. A draft takes the next free id after the live
appearance_colors palette for its usage (and after earlier drafts). export() writes proposal.json and
proposal.txt for the PM to hand to the SQL agent as a migration; nothing here touches hb_world or stage/.
"""

import json
import os
import tempfile

import npc_config as cfg

DRAFTS_FILE = "drafts.json"
PROPOSAL_JSON = "proposal.json"
PROPOSAL_TEXT = "proposal.txt"
MAX_LABEL = 40
MIN_DRAFT_ID = 1                 # real ids start at 1; the render preview uses a negative sentinel
CORRUPT_SUFFIX = ".corrupt"
VERIFIED_SOURCE = "hb_world"
UNVERIFIED_NOTE = ("UNVERIFIED: the palette came from migrations, not the live hb_world, so these ids may collide "
	"with rows already in the database. Refresh the palette from hb_world and re-export before using.")
STATUS_DRAFT, STATUS_LANDED, STATUS_CONFLICT = "draft", "in_game", "conflict"


def clean_mode(value):
	if value not in (cfg.BLEND_ADD, cfg.BLEND_LUMINANCE) or isinstance(value, bool):
		raise ValueError("blend_mode: {} (add/subtract) or {} (luminance recolour)".format(cfg.BLEND_ADD, cfg.BLEND_LUMINANCE))
	return int(value)


def clean_rgb(value, mode=cfg.BLEND_LUMINANCE):
	"""Mode 1: a 0-255 colour. Mode 0: three signed offsets, -255..255."""
	low = -cfg.OFFSET_MAX if mode == cfg.BLEND_ADD else 0
	high = cfg.OFFSET_MAX if mode == cfg.BLEND_ADD else cfg.CHANNEL_MAX
	if (not isinstance(value, (list, tuple)) or len(value) != 3 or
			any(not isinstance(c, int) or isinstance(c, bool) or not low <= c <= high for c in value)):
		raise ValueError("rgb: three integers in {}..{}".format(low, high))
	return [int(c) for c in value]


def clean_label(value):
	"""No control characters (newlines would break proposal.txt lines)."""
	return "".join(c for c in str(value) if c.isprintable())[:MAX_LABEL]


def clean_id(value):
	if not isinstance(value, int) or isinstance(value, bool) or value < MIN_DRAFT_ID:
		raise ValueError("id: an integer draft id of {} or more".format(MIN_DRAFT_ID))
	return value


def write_atomic(path, text):
	"""Temp file in the same directory, then os.replace: a crash never leaves a half-written file."""
	directory = os.path.dirname(path)
	os.makedirs(directory, exist_ok=True)
	handle, temp = tempfile.mkstemp(dir=directory, suffix=".tmp")
	try:
		with os.fdopen(handle, "w", encoding="utf-8", newline="\n") as stream:
			stream.write(text)
		os.replace(temp, path)
	except BaseException:
		if os.path.exists(temp):
			os.remove(temp)
		raise


def clean_usage(value):
	if value not in cfg.AUTHORABLE_USAGES or isinstance(value, bool):
		raise ValueError("usage: one of {} (armour, weapon, item) can be authored".format(cfg.AUTHORABLE_USAGES))
	return int(value)


class tint_drafts:
	def __init__(self, catalog, directory=None):
		self.catalog = catalog
		self.directory = directory or cfg.TINT_DIR
		self.path = os.path.join(self.directory, DRAFTS_FILE)
		self.drafts = []
		self.load()

	def load(self):
		self.drafts = []
		if os.path.isfile(self.path):
			try:
				with open(self.path, "r", encoding="utf-8") as handle:
					for entry in json.load(handle).get("drafts", []):
						mode = clean_mode(entry.get("blend_mode", cfg.BLEND_LUMINANCE))      # pre-0078 drafts are recolours
						self.drafts.append({"usage": clean_usage(entry["usage"]), "id": clean_id(entry["id"]),
							"blend_mode": mode, "rgb": clean_rgb(entry["rgb"], mode),
							"label": clean_label(entry.get("label", ""))})
			except (ValueError, KeyError, TypeError, AttributeError, OSError) as error:
				self.drafts = []
				kept = DRAFTS_FILE + CORRUPT_SUFFIX
				try:
					os.replace(self.path, self.path + CORRUPT_SUFFIX)
				except OSError:
					kept = "(could not be moved aside)"
				cfg.log_line("tint drafts: {} unreadable ({}); kept as {}, starting empty".format(
					self.path, error, kept))
		self.publish()

	def save(self):
		write_atomic(self.path, json.dumps({"drafts": self.drafts}, indent="\t"))
		self.publish()

	def publish(self):
		"""Let catalog.color_of resolve draft ids (previews and bakes use the same maths as live ids)."""
		self.catalog.drafts.clear()      # in place: other holders keep seeing the same dict
		self.catalog.draft_modes.clear()
		for draft in self.drafts:
			self.catalog.drafts.setdefault(draft["usage"], {})[draft["id"]] = tuple(draft["rgb"])
			self.catalog.draft_modes.setdefault(draft["usage"], {})[draft["id"]] = draft["blend_mode"]

	def next_id(self, usage):
		taken = list(self.catalog.palette.get(usage, {})) + [d["id"] for d in self.drafts if d["usage"] == usage]
		return max(taken, default=0) + 1

	def find(self, draft_id, usage=cfg.USAGE_ARMOR):
		clean_id(draft_id)
		return next((d for d in self.drafts if d["usage"] == usage and d["id"] == draft_id), None)

	def create(self, rgb, label="", usage=cfg.USAGE_ARMOR, blend_mode=cfg.BLEND_ADD):
		mode = clean_mode(blend_mode)
		draft = {"usage": clean_usage(usage), "id": 0, "blend_mode": mode, "rgb": clean_rgb(rgb, mode),
			"label": clean_label(label)}
		draft["id"] = self.next_id(draft["usage"])
		self.drafts.append(draft)
		self.save()
		return draft

	def update(self, draft_id, rgb, label=None, usage=cfg.USAGE_ARMOR, blend_mode=None):
		draft = self.find(draft_id, usage)
		if draft is None:
			raise ValueError("no draft with id {}".format(draft_id))
		mode = draft["blend_mode"] if blend_mode is None else clean_mode(blend_mode)
		draft["rgb"] = clean_rgb(rgb, mode)
		draft["blend_mode"] = mode
		if label is not None:
			draft["label"] = clean_label(label)
		self.save()
		return draft

	def delete(self, draft_id, usage=cfg.USAGE_ARMOR):
		draft = self.find(draft_id, usage)
		if draft is None:
			raise ValueError("no draft with id {}".format(draft_id))
		self.drafts.remove(draft)
		self.save()

	def status_of(self, draft):
		live = self.catalog.palette.get(draft["usage"], {}).get(draft["id"])
		if live is None:
			return STATUS_DRAFT
		same = list(live) == draft["rgb"] and self.catalog.modes[draft["usage"]][draft["id"]] == draft["blend_mode"]
		return STATUS_LANDED if same else STATUS_CONFLICT

	def listing(self):
		return [dict(d, status=self.status_of(d)) for d in self.drafts]

	def pending(self):
		return [d for d in self.drafts if self.status_of(d) != STATUS_LANDED]

	def export(self):
		"""Write the request for the SQL agent; returns the document. The database is never touched."""
		rows = [{"usage": d["usage"], "id": d["id"], "blend_mode": d["blend_mode"], "red": d["rgb"][0], "green": d["rgb"][1], "blue": d["rgb"][2],
			"label": d["label"], "status": self.status_of(d)} for d in self.pending()]
		verified = self.catalog.source == VERIFIED_SOURCE
		document = {"verified": verified, "table": "hb_world.appearance_colors", "columns": ["usage", "id", "blend_mode", "red", "green", "blue"],
			"note": "Proposed new rows. Ids are the next free after the live palette; the SQL agent writes the migration.",
			"rows": rows}
		lines = ["Proposed appearance_colors rows (table hb_world.appearance_colors; usage 4 armour, 5 weapon, 6 item; "
			"blend_mode 0 = signed add/subtract offsets, 1 = luminance recolour)", "Hand to the SQL agent as a migration; this tool never writes the database.", ""]
		if not verified:
			lines[2:2] = [UNVERIFIED_NOTE]
			document["warning"] = UNVERIFIED_NOTE
		for row in rows:
			lines.append("usage {}  id {}  mode {}  rgb ({}, {}, {})  {}  {}{}".format(
				row["usage"], row["id"], row["blend_mode"], row["red"], row["green"], row["blue"],
				"offsets" if row["blend_mode"] == cfg.BLEND_ADD else "#{:02x}{:02x}{:02x}".format(
					row["red"], row["green"], row["blue"]), row["label"] or "-", "  [CONFLICT: id exists with another colour]" if row["status"] == STATUS_CONFLICT else ""))
		if not rows:
			lines.append("(no pending drafts)")
		text = "\n".join(lines) + "\n"
		write_atomic(os.path.join(self.directory, PROPOSAL_JSON), json.dumps(document, indent="\t"))
		write_atomic(os.path.join(self.directory, PROPOSAL_TEXT), text)
		return {"document": document, "summary": text, "dir": self.directory}
