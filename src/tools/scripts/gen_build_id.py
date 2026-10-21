"""gen_build_id.py - derives the Build ID for this build and writes it into a generated header.

Implements .claude/docs/versioning/build_id.md. The Build ID identifies the SOURCE STATE a
build was produced from; it is never a hand-incremented counter and is never written into
tracked source. This script runs as a pre-compile step of shared.vcxproj and emits
build/generated/build_id_generated.h, which build/ already keeps out of Git.

    python gen_build_id.py --environment DEV  --configuration Debug   --output <path>
    python gen_build_id.py --environment TEST --configuration Release --output <path> --fresh-source

Derivation:
  clean source state -> first 8 hex characters of HEAD, read as a uint32, split High/Low
  dirty DEV tree     -> SHA-256 over HEAD plus every relevant modified/untracked file's
                        content hash, first 8 hex characters, split the same way

"Relevant" is deliberately narrower than "the whole working tree": only the trees that
actually produce the binaries and the assets they ship count toward the source state, so
editing a design doc or leaving scratch files under working/ does not churn the Build ID.
The TEST/PROD clean-tree requirement is separate and covers the WHOLE tree, as the standard
demands.

Environment rules (they must never leak into one another):
  DEV  - may build from a dirty working tree; any configuration.
  TEST - whole tree must be clean; release configuration; source freshly obtained from Git.
  PROD - same as TEST, and the exact approved release commit must be checked out.
TEST and PROD are defined but not stood up in this repo yet - see
.claude/docs/versioning/implementation.md.

Exit code 1 (message on stderr) when a gate fails or git cannot be read.
"""

import argparse
import functools
import hashlib
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]

# Trees whose state can change the produced binaries or the assets shipped beside them.
RELEVANT_PREFIXES = ("src/", "stage/", "external/")
RELEVANT_FILES = ("helbreath.slnx",)

CHANNEL_IDS = {"DEV": 0, "TEST": 1, "PROD": 2}

# git status -z field layout: two status letters, a space, then the path
STATUS_FIELD_MIN_LENGTH = 4
STATUS_LENGTH = 2
PATH_OFFSET = 3
HEX_PREFIX_LENGTH = 8
HALF_RANGE = 65536
LINE_SEPARATOR = "\r\n"

HEADER_TEMPLATE = """// GENERATED FILE - do not edit and do not commit.
//
// Written by src/tools/scripts/gen_build_id.py before every compile and consumed only by
// shared/util/version.cpp. It lives under build/, which is gitignored and fully regenerable,
// because .claude/docs/versioning/build_id.md forbids writing a generated Build ID into tracked
// source.

#pragma once

namespace hb::shared::generated
{{

// 0 = DEV, 1 = TEST, 2 = PROD.
inline constexpr int channel_id = {channel_id};
inline constexpr char channel_label[] = "{environment}";

// Build ID halves, each 0-65535.
inline constexpr unsigned int build_id_high = {high};
inline constexpr unsigned int build_id_low = {low};

// True when the id was derived from HEAD alone, false when it fingerprints a dirty DEV tree.
inline constexpr bool source_clean = {clean};

// The commit the build started from - authoritative, unlike the 8-hex Build ID prefix.
inline constexpr char commit_sha[] = "{head_sha}";

}} // namespace hb::shared::generated
"""


class BuildIdError(Exception):
	pass


def run_git(*args) -> bytes:
	result = subprocess.run(["git", "-C", str(REPO_ROOT), *args], capture_output=True)
	if result.returncode != 0:
		raise BuildIdError(f"git {args[0]} failed: {result.stderr.decode('utf-8', 'replace').strip()}")
	return result.stdout


def get_head_sha() -> str:
	sha = run_git("rev-parse", "HEAD").decode("ascii").strip().lower()
	if not sha:
		raise BuildIdError("git rev-parse HEAD failed - a Build ID cannot be derived without a commit.")
	return sha


def get_working_tree_entries() -> list:
	"""Parses `git status --porcelain=v1 -z`. NUL separation leaves paths unquoted and unescaped, so a
	path with a space or a non-ASCII byte still round-trips. Returns (status, path, origin) tuples."""
	raw = run_git("-c", "core.quotepath=false", "status", "--porcelain=v1", "-z", "--untracked-files=all")
	fields = [f for f in raw.decode("utf-8", "replace").split("\0") if len(f) >= STATUS_FIELD_MIN_LENGTH]
	entries = []
	i = 0
	while i < len(fields):
		status = fields[i][:STATUS_LENGTH]
		path = fields[i][PATH_OFFSET:]
		origin = ""
		# a rename or copy carries its source path in the following field; both halves are part
		# of the state, so both are fingerprinted
		if status[0] in ("R", "C"):
			i += 1
			if i < len(fields):
				origin = fields[i]
		entries.append((status, path, origin))
		i += 1
	return entries


def is_relevant(path: str) -> bool:
	return path.startswith(RELEVANT_PREFIXES) or path in RELEVANT_FILES


def get_content_hash(path: str) -> str:
	full = REPO_ROOT / path
	# a deletion has no content to hash; the status letter already distinguishes it
	if not full.is_file():
		return "absent"
	digest = hashlib.sha256()
	with open(full, "rb") as handle:
		for block in iter(lambda: handle.read(1 << 20), b""):
			digest.update(block)
	return digest.hexdigest()


def split_build_id(hex_prefix: str) -> tuple:
	"""8 hex characters -> uint32 -> two 16-bit halves, each 0-65535. Reversible for a clean build:
	(High * 65536) + Low back to hex is the commit prefix `git show` accepts."""
	value = int(hex_prefix, 16)
	return value // HALF_RANGE, value % HALF_RANGE


def derive_header(environment, configuration, fresh_source) -> tuple:
	"""(header text, one-line summary). Raises BuildIdError when a gate fails."""
	head_sha = get_head_sha()
	entries = get_working_tree_entries()
	relevant = [e for e in entries if is_relevant(e[1]) or (e[2] and is_relevant(e[2]))]

	# --- environment gates ---
	if environment != "DEV":
		if not fresh_source:
			raise BuildIdError(f"{environment} builds must come from source freshly obtained from Git, never from a developer "
				f"working directory. Re-run with --fresh-source once that is true "
				f"(.claude/docs/versioning/environment_{environment.lower()}.md).")
		if entries:
			raise BuildIdError(f"{environment} builds require a clean working tree; {len(entries)} change(s) present. Build stopped.")
		if configuration != "Release":
			raise BuildIdError(f"{environment} builds must use the release/publish build configuration, not '{configuration}'. Build stopped.")

	# --- build id ---
	clean = not relevant
	if clean:
		prefix = head_sha[:HEX_PREFIX_LENGTH]
	else:
		# Deterministic fingerprint of HEAD plus the working state: the same state always produces
		# the same lines in the same order, so reverting a change restores the previous Build ID.
		lines = [f"head {head_sha}"]
		for status, path, origin in sorted(relevant, key=functools.cmp_to_key(compare_paths)):
			lines.append(f"{status} {path} {origin} {get_content_hash(path)}")
		prefix = hashlib.sha256("\n".join(lines).encode("utf-8")).hexdigest()[:HEX_PREFIX_LENGTH]

	high, low = split_build_id(prefix)
	header = HEADER_TEMPLATE.format(channel_id=CHANNEL_IDS[environment], environment=environment, high=high, low=low,
		clean="true" if clean else "false", head_sha=head_sha).rstrip("\n").replace("\n", LINE_SEPARATOR)
	summary = f"build id: {environment}.{high}+{low} ({'clean' if clean else 'dirty'} source state, head {head_sha[:HEX_PREFIX_LENGTH]})"
	return header, summary


def compare_paths(left, right) -> int:
	"""Entry order for the fingerprint: PowerShell's Sort-Object -CaseSensitive on the path (culture-aware)."""
	return culture_compare(left[1], right[1])


def culture_compare(left: str, right: str) -> int:
	"""Culture-aware, case-sensitive string compare, as the old PowerShell Sort-Object -CaseSensitive did, so the
	ids of dirty trees stay the same. Uses the Windows CompareStringEx for the invariant-ish user locale; falls
	back to a plain ordinal compare where it is unavailable."""
	try:
		import ctypes
		compare = ctypes.windll.kernel32.CompareStringEx
		# flags 0 = case-sensitive, culture rules; the result is 1 / 2 / 3 for less / equal / greater
		result = compare(None, 0, left, len(left), right, len(right), None, None, 0)
		if result:
			return result - 2
	except (AttributeError, OSError, ImportError):
		pass
	return (left > right) - (left < right)


def main() -> int:
	parser = argparse.ArgumentParser(description="Derive the Build ID and write the generated header.")
	parser.add_argument("--environment", choices=sorted(CHANNEL_IDS), default="DEV")
	parser.add_argument("--configuration", default="Debug")
	parser.add_argument("--output", required=True)
	parser.add_argument("--fresh-source", action="store_true",
		help="assert the source was freshly obtained from Git (required for TEST/PROD)")
	args = parser.parse_args()

	try:
		header, summary = derive_header(args.environment, args.configuration, args.fresh_source)
	except BuildIdError as error:
		print(f"gen_build_id: {error}", file=sys.stderr)
		return 1

	output = Path(args.output)
	output.parent.mkdir(parents=True, exist_ok=True)
	# Rewrite only on a real change: an unchanged source state must not force a recompile and relink.
	existing = output.read_bytes().decode("utf-8") if output.is_file() else ""
	if existing != header:
		output.write_bytes(header.encode("utf-8"))
	print(summary)
	return 0


if __name__ == "__main__":
	sys.exit(main())
