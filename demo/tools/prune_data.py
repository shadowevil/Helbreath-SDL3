"""Prunes the client's content-naming data files to what the demo holds (HB-0568: leak nothing it does not need).

    python demo/tools/prune_data.py <snapshot.json> <demo_config.json> <in dir> <out dir> <rules.json>

A reference walk from the trimmed snapshot: the active maps and the creatures it keeps. Reads the client's data files
(extracted by package.ps1 into <in dir>, named as their entry's file name) and writes the pruned ones to <out dir>:

    map_environments.json  indoor_maps / night_maps: the active maps only
    music.json             each track's maps: the active maps only
    entity_registry.json   the display ids the kept creatures draw with
    monster_sounds.json    the kept creatures' rows
    npc_portraits.json     the kept creatures' portraits
    sounds.json            a monster sound no kept creature binds is dropped, with its file

<rules.json> maps each archive to the trim_archive rules package.ps1 adds: "=<entry>=<file>" puts a pruned file back,
"-<entry>" drops a monster sound's file. Prints what it removed. The pruned files lose their comments.
"""

import json
import os
import sys

DATA_PREFIX = "data/"
SOUND_PREFIX = "sounds/"
PORTRAIT_ART = "sprites/npc_portraits/"
# a dropped creature's registry row keeps its display id under a neutral stub name
UNNAMED = "unused_%d"
# the archive each pruned file lives in (package.ps1 extracts them from there)
FILE_ARCHIVE = {"map_environments.json": "tiles.hba", "music.json": "sounds.hba",
                "entity_registry.json": "entities.hba", "monster_sounds.json": "sounds.hba",
                "npc_portraits.json": "general.hba", "sounds.json": "sounds.hba"}
# monster_sounds.json fields that are not sound ids
MONSTER_SOUND_KEYS = ("move", "attack", "damage", "dying")


def read_commented(path):
    """The client's data files allow // and /* */ comments (nlohmann ignore_comments): stripped outside strings."""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    out = []
    at = 0
    in_string = False
    while at < len(text):
        char = text[at]
        if in_string:
            out.append(char)
            if char == "\\":
                out.append(text[at + 1])
                at += 1
            elif char == '"':
                in_string = False
        elif char == '"':
            in_string = True
            out.append(char)
        elif text.startswith("//", at):
            end = text.find("\n", at)
            at = len(text) if end < 0 else end
            continue
        elif text.startswith("/*", at):
            at = text.index("*/", at) + 2
            continue
        else:
            out.append(char)
        at += 1
    return json.loads("".join(out))


def strings_in(node):
    """Every string in a parsed document, keys and values, at any depth."""
    if isinstance(node, str):
        return {node}
    found = set()
    if isinstance(node, dict):
        for key, value in node.items():
            found.add(key)
            found |= strings_in(value)
    elif isinstance(node, list):
        for value in node:
            found |= strings_in(value)
    return found


def write(out_dir, name, document):
    with open(os.path.join(out_dir, name), "w", encoding="utf-8", newline="\n") as f:
        json.dump(document, f, indent=2)


def table(snapshot, name):
    found = next(t for t in snapshot["schemas"]["world"]["tables"] if t["name"] == name)
    columns = [c["name"] for c in found["columns"]]
    return [dict(zip(columns, row)) for row in found["rows"]]


def sound_ids(row):
    ids = []
    for key in MONSTER_SOUND_KEYS:
        value = row.get(key)
        if isinstance(value, str):
            ids.append(value)
        elif isinstance(value, list):
            ids.extend(v for v in value if isinstance(v, str))
    return ids


def main():
    snapshot_path, config_path, in_dir, out_dir, rules_path = sys.argv[1:6]
    with open(snapshot_path, encoding="utf-8") as f:
        snapshot = json.load(f)
    with open(config_path, encoding="utf-8") as f:
        active_maps = set(json.load(f)["active_maps"])
    creatures = table(snapshot, "creatures")
    kept_names = {c["internal_name"] for c in creatures}
    kept_displays = {c["display_id"] for c in creatures}
    rules = {}
    report = []

    def put(name, document):
        write(out_dir, name, document)
        rules.setdefault(FILE_ARCHIVE[name], []).append(
            "=%s%s=%s" % (DATA_PREFIX, name, os.path.abspath(os.path.join(out_dir, name))))

    environments = read_commented(os.path.join(in_dir, "map_environments.json"))
    for key in ("indoor_maps", "night_maps"):
        before = environments.get(key, [])
        environments[key] = [m for m in before if m in active_maps]
        report.append("map_environments %s: %d -> %d" % (key, len(before), len(environments[key])))
    put("map_environments.json", environments)

    music = read_commented(os.path.join(in_dir, "music.json"))
    named = 0
    for track in music.get("tracks", []):
        before = track.get("maps", [])
        track["maps"] = [m for m in before if m in active_maps]
        named += len(before) - len(track["maps"])
    report.append("music: %d other-map name(s) removed" % named)
    put("music.json", music)

    registry = read_commented(os.path.join(in_dir, "entity_registry.json"))
    # display ids must stay contiguous (entity_registry.cpp): a dropped creature's row keeps its id under a stub name, and
    # the rows past the last kept id go
    before = len(registry["entities"])
    last_kept = max(kept_displays)
    registry["entities"] = [e if e["display_id"] in kept_displays else {"display_id": e["display_id"],
                                                                         "internal_name": UNNAMED % e["display_id"]}
                            for e in registry["entities"] if e["display_id"] <= last_kept]
    registry["entity_count"] = len(registry["entities"])
    report.append("entity_registry: %d named -> %d named, %d rows" % (before, len(kept_displays),
                                                                       registry["entity_count"]))
    put("entity_registry.json", registry)

    monsters = read_commented(os.path.join(in_dir, "monster_sounds.json"))
    before = monsters["creatures"]
    monsters["creatures"] = [c for c in before if c["creature"] in kept_names]
    kept_sounds = {s for c in monsters["creatures"] for s in sound_ids(c)}
    gone_sounds = {s for c in before if c["creature"] not in kept_names for s in sound_ids(c)} - kept_sounds
    report.append("monster_sounds: %d -> %d" % (len(before), len(monsters["creatures"])))
    put("monster_sounds.json", monsters)

    portraits = read_commented(os.path.join(in_dir, "npc_portraits.json"))
    before = len(portraits["portraits"])
    portraits["portraits"] = {k: v for k, v in portraits["portraits"].items() if k in kept_names}
    report.append("npc_portraits: %d -> %d" % (before, len(portraits["portraits"])))
    put("npc_portraits.json", portraits)
    if not portraits["portraits"]:
        # no kept creature has a face: the portrait art goes too (a slot is a sheet index, so only all or none)
        rules["general.hba"].append("-" + PORTRAIT_ART)

    # a sound id another binding (spells, events, characters) still names is kept: only monster-only ids go
    others = set()
    for name in os.listdir(in_dir):
        if name.endswith(".json") and name not in ("monster_sounds.json", "sounds.json"):
            others.update(strings_in(read_commented(os.path.join(in_dir, name))))
    gone_sounds -= others
    sounds = read_commented(os.path.join(in_dir, "sounds.json"))
    before = len(sounds["sounds"])
    dropped = [s for s in sounds["sounds"] if s["id"] in gone_sounds]
    sounds["sounds"] = [s for s in sounds["sounds"] if s["id"] not in gone_sounds]
    rules.setdefault("sounds.hba", []).extend("-%s%s" % (SOUND_PREFIX, s["path"]) for s in dropped)
    report.append("sounds: %d -> %d (monster-only sound files dropped)" % (before, len(sounds["sounds"])))
    put("sounds.json", sounds)

    with open(rules_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(rules, f, indent=2)
    print("prune_data: " + "; ".join(report))
    return 0


if __name__ == "__main__":
    sys.exit(main())
