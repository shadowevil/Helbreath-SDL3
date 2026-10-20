"""Shared constants for the frame namer: paths, ports, manifest layout and the name rule."""

import os
import re

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
STAGE_DATA = os.path.join(REPO, "stage", "client", "data")
ASSET_IDS_HEADER = os.path.join(REPO, "src", "client", "asset_ids.h")
BACKUP_SCRIPT = os.path.join(REPO, "src", "tools", "scripts", "backup.ps1")
WORK_DIR = os.path.join(REPO, "working", ".claude-working", "frame_namer")   # scratch, never the system temp
CACHE_DIR = os.path.join(WORK_DIR, "cache")
OUT_DIR = os.path.join(WORK_DIR, "out")
DRAFT_DIR = os.path.join(WORK_DIR, "drafts")

HBACLI_ENV = "HBACLI"
HBACLI_DEFAULT = os.path.abspath(os.path.join(REPO, "..", "hba-lib", "build", "bin", "x64", "release", "hbacli.exe"))
WORKBENCH_SETTINGS_ENV = "HBA_WORKBENCH_SETTINGS"
WORKBENCH_SETTINGS_DEFAULT = os.path.abspath(os.path.join(REPO, "..", "hba-workshop", "src", "Hba.Workbench",
	"bin", "publish", "settings.json"))

DEFAULT_PORT = 18540             # 18520/18521 are the Forge, 18530 is the Schemata ticket viewer
DEFAULT_ARCHIVE = "general.hba"
BYTES_PER_PIXEL = 4              # hbacli extracts a spritesheet as raw 8-bit RGBA
HTTP_TIMEOUT_SECONDS = 4         # a Workbench that does not answer is "unknown", never "closed"
MCP_PROTOCOL_VERSION = "2025-03-26"

MANIFEST_DIR = "data/frames"
SHEET_PREFIX = "sprites/"
SHEET_PATTERN = re.compile(r"\Asprites/[a-z0-9_/]+\Z")   # every sheet path that reaches hbacli or a file name
PNG_ZLIB_LEVEL = 6               # speed over size: sheets are cached and served on loopback
NAME_PATTERN = re.compile(r"\A[a-z][a-z0-9_]*\Z")

# order-label presets offered when a range is defined; the first is the 9-slice order asset_ids.h uses
ORDER_PRESETS = {
	"nine_slice": ["tl", "t", "tr", "l", "c", "r", "bl", "b", "br"],
	"three_slice": ["l", "c", "r"],
	"states": ["normal", "hover", "pressed", "disabled"],
}


def manifest_entry(sheet):
	"""'sprites/ui_widgets/00' -> 'data/frames/ui_widgets_00.json' (one manifest per sheet, user 2026-10-20)."""
	if not sheet.startswith(SHEET_PREFIX):
		raise ValueError("not a sprites/ sheet: " + sheet)
	return "{}/{}.json".format(MANIFEST_DIR, sheet[len(SHEET_PREFIX):].replace("/", "_"))
