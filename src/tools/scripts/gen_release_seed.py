"""Writes the release seed that pairs a Release client with its servers.

HB-0573. A Release server admits a client only when its Build ID AND this seed both match. The
seed changes only on a full Release build: build_release.py runs --mode roll once, before it builds
the client and both servers. shared.vcxproj runs --mode ensure on every Release build, so any other
Release build reuses the current seed. Debug builds never read the header (version.cpp returns 0
under DEF_CLAUDE_TESTING).

    python gen_release_seed.py --mode ensure --output <path>   write only when the file is missing
    python gen_release_seed.py --mode roll   --output <path>   always write a new seed

The output lives under build/, which is gitignored: a seed never reaches tracked source. It is
stored in plain form in the binary, so this keeps builds in step; it is not anti-tamper.
"""

import argparse
import pathlib
import secrets
import sys

# 0 means "Debug, no seed" on the wire, so a drawn 0 is redrawn.
SEED_BITS = 64

HEADER_TEMPLATE = """// GENERATED FILE - do not edit and do not commit.
//
// Written by src/tools/scripts/gen_release_seed.py (HB-0573) and consumed only by
// shared/util/version.cpp in Release builds. It lives under build/, which is gitignored.

#pragma once

#include <cstdint>

namespace hb::shared::generated
{{

// Pairs a Release client with the servers of the same full build; never 0.
inline constexpr std::uint64_t release_seed = 0x{seed:016x}ULL;

}} // namespace hb::shared::generated
"""


def draw_seed() -> int:
	seed = 0
	while seed == 0:
		seed = secrets.randbits(SEED_BITS)
	return seed


def main() -> int:
	parser = argparse.ArgumentParser(description="Write the HB-0573 release seed header.")
	parser.add_argument("--mode", choices=("ensure", "roll"), default="ensure")
	parser.add_argument("--output", required=True, type=pathlib.Path)
	args = parser.parse_args()

	if args.mode == "ensure" and args.output.is_file():
		print("release seed: kept (ensure)")
		return 0

	args.output.parent.mkdir(parents=True, exist_ok=True)
	args.output.write_text(HEADER_TEMPLATE.format(seed=draw_seed()), encoding="utf-8", newline="\n")
	# The seed itself is never printed: a log line must not leak it.
	print(f"release seed: written ({args.mode})")
	return 0


if __name__ == "__main__":
	sys.exit(main())
