"""server_config.py - reads a server json (worldserver.json / loginserver.json) the way the servers do.

Import it (no side effects on import):

    import server_config
    config = server_config.get_server_config("bin/server/worldserver.json")   # None when the file is missing
    config["database"]["host"]

or run it to prove itself:

    python src/tools/scripts/server_config.py --self-test

WHY IT EXISTS (HB-0262). The server json files carry // and /* */ comments, which the servers accept and
a plain json.loads refuses. And the effective config is two files: <name>.json, then the untracked
<name>.local.json laid over it key by key. Every script that reads a server json goes through
get_server_config so both hold everywhere.

It only READS. A script must never rewrite a server json through json.dumps: that drops the comments.
Replaces the retired server_config.ps1; dev_servers.py and the other scripts use this one.
"""

import argparse
import json
import shutil
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]


def remove_json_comments(text: str) -> str:
	"""The text with // and /* */ comments removed. A comment marker inside a "string" is left alone."""
	out = []
	length = len(text)
	in_string = False
	i = 0
	while i < length:
		char = text[i]
		following = text[i + 1] if i + 1 < length else "\0"
		if in_string:
			out.append(char)
			if char == "\\" and i + 1 < length:
				# an escaped character, a quote included, stays part of the string
				out.append(following)
				i += 2
				continue
			if char == '"':
				in_string = False
			i += 1
			continue
		if char == '"':
			in_string = True
			out.append(char)
			i += 1
			continue
		if char == "/" and following == "/":
			while i < length and text[i] != "\n":
				i += 1
			continue
		if char == "/" and following == "*":
			i += 2
			while i + 1 < length and not (text[i] == "*" and text[i + 1] == "/"):
				i += 1
			i += 2
			continue
		out.append(char)
		i += 1
	return "".join(out)


def read_jsonc(path) -> object:
	"""One json file that may carry comments (and a BOM), parsed. Raises ValueError naming the file."""
	text = Path(path).read_text(encoding="utf-8-sig")
	try:
		stripped = remove_json_comments(text)
		return json.loads(stripped) if stripped.strip() else None
	except ValueError as error:
		raise ValueError(f"cannot parse {path}: {error}") from error


def merge_json(base: dict, patch: dict) -> None:
	"""Lays patch over base in place: objects merge key by key, anything else replaces."""
	for key, value in patch.items():
		if isinstance(base.get(key), dict) and isinstance(value, dict):
			merge_json(base[key], value)
		else:
			base[key] = value


def local_override_path(path) -> Path:
	"""worldserver.json -> worldserver.local.json, beside it."""
	path = Path(path)
	return path.with_name(f"{path.stem}.local{path.suffix}")


def get_server_config(path):
	"""The server json at path with its .local.json override laid over it; None when path is missing."""
	path = Path(path)
	if not path.exists():
		return None
	config = read_jsonc(path)
	local = local_override_path(path)
	if local.exists():
		override = read_jsonc(local)
		if isinstance(override, dict) and isinstance(config, dict):
			merge_json(config, override)
	return config


def self_test() -> int:
	failures = 0

	def check(condition: bool, what: str) -> None:
		nonlocal failures
		if condition:
			print(f"ok: {what}")
		else:
			print(f"FAIL: {what}")
			failures += 1

	scratch = REPO_ROOT / ".claude" / "scratch" / "server_config_selftest"
	scratch.mkdir(parents=True, exist_ok=True)
	base = scratch / "probe.json"
	local = local_override_path(base)
	try:
		base.write_text('// a header comment\n{\n  // the database\n  "database": { "host": "127.0.0.1", /* inline */ "port": 3306, '
			'"user": "root", "password": "p//w/*x*/" },\n  "note": "a \\"quoted\\" // not a comment",\n  "port": 12201\n}\n', encoding="utf-8")
		if local.exists():
			local.unlink()
		alone = get_server_config(base)
		check(alone["database"]["port"] == 3306 and alone["port"] == 12201, "comments are read past")
		check(alone["database"]["password"] == "p//w/*x*/" and alone["note"] == 'a "quoted" // not a comment',
			"a comment marker inside a string is kept")
		local.write_text('{ // mine\n  "database": { "port": 3307 }, "extra": true }', encoding="utf-8")
		layered = get_server_config(base)
		check(layered["database"]["port"] == 3307 and layered["database"]["host"] == "127.0.0.1"
			and layered["extra"] is True and layered["port"] == 12201, "the local override lies over the base, key by key")
		check(get_server_config(scratch / "absent.json") is None, "a missing file is None")
		local.write_text('{ "database": { ', encoding="utf-8")
		refused = False
		try:
			get_server_config(base)
		except ValueError as error:
			refused = "probe.local.json" in str(error)
		check(refused, "a syntax error raises and names the file")
	finally:
		shutil.rmtree(scratch, ignore_errors=True)
	if failures:
		print(f"FAIL: server_config.py self-test, {failures} failure(s)")
		return 1
	print("PASS: server_config.py self-test")
	return 0


def main() -> int:
	parser = argparse.ArgumentParser(description="Read a server json the way the servers do (comments + .local.json override).")
	parser.add_argument("--self-test", action="store_true", help="prove the reader and exit")
	parser.add_argument("path", nargs="?", help="print the effective config of this server json")
	args = parser.parse_args()
	if args.self_test:
		return self_test()
	if args.path:
		config = get_server_config(args.path)
		if config is None:
			print(f"missing: {args.path}", file=sys.stderr)
			return 1
		print(json.dumps(config, indent=2))
		return 0
	parser.print_help()
	return 0


if __name__ == "__main__":
	sys.exit(main())
