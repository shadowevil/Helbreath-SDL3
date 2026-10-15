"""Writes the world config the demo ships: bin/server/worldserver.json without its "database" block (HB-0568).

    python demo/tools/ship_config.py <worldserver.json> <out>

The demo's database is the snapshot (world_host names the live schemas itself), so the dev MySQL host and credentials
never ship. The file is commented JSON written by the config writer: the block opens on a '"database": {' line, its
comment lines sit just above it, and it closes on the line where its braces balance. Fails when the block is missing.
"""

import re
import sys

BLOCK_OPEN = '"database": {'
COMMENT = "//"
# keys that may only live in the database block; none may survive into the shipped file
CREDENTIAL_KEYS = ("database", "host", "user", "password")


def main():
    with open(sys.argv[1], encoding="utf-8") as f:
        lines = f.read().split("\n")
    start = next((at for at, line in enumerate(lines) if line.strip() == BLOCK_OPEN), None)
    if start is None:
        print("ship_config: no database block in %s" % sys.argv[1], file=sys.stderr)
        return 1
    first = start
    while first > 0 and lines[first - 1].strip().startswith(COMMENT):
        first -= 1
    depth = 0
    end = start
    for end in range(start, len(lines)):
        code = lines[end].split(COMMENT, 1)[0]
        depth += code.count("{") - code.count("}")
        if depth == 0:
            break
    kept = lines[:first] + lines[end + 1:]
    for number, line in enumerate(kept, start=1):
        code = line.split(COMMENT, 1)[0]
        for key in CREDENTIAL_KEYS:
            if re.search(r'"%s"\s*:' % key, code):
                # the key and line only: the line itself may hold a credential
                print("ship_config: '%s' is still in the output (line %d)" % (key, number), file=sys.stderr)
                return 1
    with open(sys.argv[2], "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(kept))
    print("ship_config: dropped the database block (%d lines)" % (end + 1 - first))
    return 0


if __name__ == "__main__":
    sys.exit(main())
