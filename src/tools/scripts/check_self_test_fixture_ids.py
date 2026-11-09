"""check_self_test_fixture_ids.py - HB-0667: the self-test fixture id registry stays the only home of fixture ids.

Fails (exit 1) when
  - a world self-test source or header holds a 9xx'xxx-style literal outside a comment (a fixture id that
    bypassed src/server/world_runtime_self_test_ids.h), unless ALLOWED_NON_IDS names it with a reason,
  - the registry declares an id that is missing from its `all` array (the static_assert would not cover it),
  - two registry ids share a value (the static_assert catches this at build time; this reports it by name sooner).

    python check_self_test_fixture_ids.py [--root <worktree or repo root>]
"""

import argparse
import re
import sys
from pathlib import Path

LITERAL = re.compile(r"(?<![\w'.])9\d\d(?:'\d{3}|\d{3})(?![\w'])")
DECLARATION = re.compile(r"inline constexpr std::int64_t (\w+) = (\d+(?:'\d{3})*);")
REGISTRY_NAME = "world_runtime_self_test_ids.h"
BLOCK_COMMENT = re.compile(r"/\*.*?\*/", re.DOTALL)

# A 9xx'xxx number that is NOT a fixture id (a millisecond count, a quantity): "<file name>:<literal>" -> why.
ALLOWED_NON_IDS: dict[str, str] = {}


def code_lines(text: str) -> list[str]:
	"""The file's lines with /* */ blocks blanked (line count kept) and // comments cut."""
	blanked = BLOCK_COMMENT.sub(lambda match: re.sub(r"[^\n]", " ", match.group(0)), text)
	return [line.split("//")[0] for line in blanked.splitlines()]


def check(root: Path) -> list[str]:
	server = root / "src" / "server"
	problems: list[str] = []
	registry = (server / REGISTRY_NAME).read_text(encoding="utf-8")
	declared = {name: int(value.replace("'", "")) for name, value in DECLARATION.findall(registry)}
	listed = set(re.findall(r"^\t\t(\w+),$", registry, re.MULTILINE))
	for name in sorted(set(declared) - listed):
		problems.append(f"{REGISTRY_NAME}: {name} is declared but missing from `all`")
	for name in sorted(listed - set(declared)):
		problems.append(f"{REGISTRY_NAME}: `all` lists {name}, which is not declared")
	by_value: dict[int, list[str]] = {}
	for name, value in declared.items():
		by_value.setdefault(value, []).append(name)
	for value, names in sorted(by_value.items()):
		if len(names) > 1:
			problems.append(f"{REGISTRY_NAME}: {', '.join(names)} share the id {value}")
	sources = sorted([*server.glob("world_runtime_self_test*.cpp"), *server.glob("world_runtime_self_test*.h")])
	for source in sources:
		if source.name == REGISTRY_NAME:
			continue
		for number, line in enumerate(code_lines(source.read_text(encoding="utf-8")), 1):
			for found in LITERAL.findall(line):
				if f"{source.name}:{found}" not in ALLOWED_NON_IDS:
					problems.append(f"{source.name}:{number}: a fixture id literal outside the registry: {line.strip()[:90]}")
	return problems


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[3])
	problems = check(parser.parse_args().root)
	for problem in problems:
		print(problem)
	print("self-test fixture ids: " + ("FAIL" if problems else "ok"))
	return 1 if problems else 0


if __name__ == "__main__":
	sys.exit(main())
