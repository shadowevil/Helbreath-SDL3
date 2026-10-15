"""Trims demo/content/snapshot.json to what the demo's maps reference (HB-0568: leak nothing it does not need).

Run by bake_snapshot.ps1 after it writes the snapshot; a reference walk over hb_world's foreign keys, never a hand list:

    python demo/tools/trim_snapshot.py <snapshot.json> <demo_config.json> <scripts dir>

Seeds: the active maps rows, and the WHOLE item catalogue (the user ships every item). From a seed every row it
references is kept (down-closure). A row of a table that references a kept row is kept too, with its own
down-closure, unless that closure would bring in a map that is not active (another map's spawns, teleports, rules).
Tables whose foreign keys never connect them to the maps or the item catalogue (configuration and lookups such as
roles and the chat command catalogue) stay whole. Spells reach the demo only through a door: every spell when the demo character knows them all (demo_config.json
"known_spells": "all"), the spell a kept item's cast_on_self effect casts, the spells a kept creature's entity script casts, and a kept spell shop's list.
Prints what it removed.
"""

import json
import os
import re
import sys

SCOPE_TABLE = "maps"
WHOLE_CATALOGUES = ("items",)
# Tables the server's code reaches by a name or a code, not through a row: the aspect forest damage.h contracts, and the
# statuses scripts and the cure apply by internal_name (poison). They stay whole, kept but never a door to referrers.
CODE_REACHED = ("aspects", "status_effects")
# Entity rows a walk may bring in only through the tables that place or summon them: a creature comes with a spawn on
# a kept map or a kept spell that summons it, never because it shares a dialogue node with a kept NPC.
PULLED_ONLY_BY = {"creatures": {"creature_spawns", "map_random_spawn_members", "spell_outcomes"}}
# Rows that belong to one parent and ride only with it: a spell outcome is its set's, a spell's aspect is the spell's.
# A summon outcome naming a kept creature must not bring in the summon spell, nor a kept spell its shop or every spell.
ANCHORED_ONLY_BY = {"spell_outcomes": {"spell_outcome_sets"}, "spell_aspects": {"spells"},
                    "spell_shop_spells": {"spell_shops"}, "shop_items": {"shops"}, "shop_item_costs": {"shop_items"}}
# Localization keys are '<namespace>.<entity>.<field>' (shared/game/localization.h): the namespaces naming a row of a
# trimmed table, and the column the entity is. A key whose row was trimmed goes with it.
LOCALIZATION_TABLE = "localization"
LOCALIZED_BY = {"spell": [("spells", "spell_name")], "creature": [("creatures", "internal_name")],
                "map": [("maps", "internal_name")], "mastery": [("masteries", "internal_name")],
                "dialogue": [("npc_talk_nodes", "internal_name"), ("npc_talk_choices", "internal_name"),
                             ("npc_greetings", "internal_name")]}
# The demo is for players (HB-0568): no role above player (shared/game/chat_command_parse.h player_role_level) and no
# command gated above it ships - their rows, parameters and text go, so nothing names a staff role or command.
PLAYER_ROLE_LEVEL = 0
SPELLS_TABLE = "spells"
# demo_config.json known_spells: "all" gives the demo character every spell (world_host.h every_spell, the C++ owner)
EVERY_SPELL = "all"
# An item effect of kind cast_on_self (shared/game/item.h item_effect, 10) casts spell value_min: a recall scroll.
ITEM_EFFECTS_TABLE = "item_effects"
CAST_ON_SELF_KIND = 10
CREATURES_TABLE = "creatures"
ENTITY_SCRIPT = "entity_%s.json"
# an entity script's settings name the spells it casts as "spell_id": <n>
SCRIPT_SPELL = re.compile(r'"spell_id"\s*:\s*(\d+)')


def script_spells(scripts_dir, creature_name):
    """The spell ids a creature's entity script casts; none when it has no script."""
    path = os.path.join(scripts_dir, ENTITY_SCRIPT % creature_name)
    if not os.path.isfile(path):
        return set()
    with open(path, encoding="utf-8") as f:
        return {int(found) for found in SCRIPT_SPELL.findall(f.read())}


def load_tables(schema):
    tables = {}
    for table in schema["tables"]:
        columns = [c["name"] for c in table["columns"]]
        rows = table["rows"] if isinstance(table["rows"], list) else []
        keys = [c for c in table["primary_key"]]
        tables[table["name"]] = {"table": table, "columns": columns, "rows": rows, "pk": keys,
                                 "fks": table.get("foreign_keys", [])}
    return tables


def row_key(info, row, columns):
    return tuple(row[info["columns"].index(c)] for c in columns)


def main():
    path = sys.argv[1]
    with open(sys.argv[2], encoding="utf-8") as f:
        every_spell = json.load(f).get("known_spells") == EVERY_SPELL
    scripts_dir = sys.argv[3]
    with open(path, encoding="utf-8") as f:
        snapshot = json.load(f)
    tables = load_tables(snapshot["schemas"]["world"])
    referenced = {fk["table"] for info in tables.values() for fk in info["fks"]}

    # index: (table, referenced column tuple) -> {value tuple: [row index]}
    index = {}

    def lookup(table, columns, values):
        key = (table, tuple(columns))
        if key not in index:
            info = tables[table]
            built = {}
            for at, row in enumerate(info["rows"]):
                built.setdefault(row_key(info, row, columns), []).append(at)
            index[key] = built
        return index[key].get(tuple(values), [])

    kept = {name: set() for name in tables}
    reason = {}  # (table, row) -> the row whose inclusion brought it in, for --why

    def references(name, at):
        """(target table, target row index) for every non-null foreign key of a row."""
        info = tables[name]
        row = info["rows"][at]
        for fk in info["fks"]:
            values = [row[info["columns"].index(c)] for c in fk["columns"]]
            if any(v is None for v in values):
                continue
            for target in lookup(fk["table"], fk["referenced"], values):
                yield fk["table"], target

    def closure(name, at):
        """Every row (name, index) a row pulls in; None when it would bring in a map that is not kept."""
        pending = [(name, at)]
        seen = set()
        while pending:
            item = pending.pop()
            if item in seen or item[1] in kept[item[0]]:
                continue
            if item[0] == SCOPE_TABLE and item != (name, at):
                return None
            if item[0] in PULLED_ONLY_BY and item != (name, at) and name not in PULLED_ONLY_BY[item[0]]:
                return None
            seen.add(item)
            pending.extend(references(*item))
        return seen

    def keep(rows):
        for table, at in rows:
            kept[table].add(at)

    maps = tables[SCOPE_TABLE]
    active_at = maps["columns"].index("active")
    # rows reached from the active maps; only these (and the catalogue's own tables) may bring in referrers, so a row
    # kept merely because an item names it (an aspect, a status) never drags in another map's shop or a spell list
    scoped = {name: set() for name in tables}
    for at, row in enumerate(maps["rows"]):
        if row[active_at]:
            kept[SCOPE_TABLE].add(at)
            scoped[SCOPE_TABLE].add(at)
    for name in (*WHOLE_CATALOGUES, *CODE_REACHED):
        for at in range(len(tables[name]["rows"])):
            pulled = closure(name, at)
            if pulled is not None:
                keep(pulled)
            kept[name].add(at)

    # The item catalogue's own tables: items, and a table whose every key leads into the catalogue or to a table only
    # it references (item_sets -> item_set_definitions). Their rows ride with the items; any other table's row is not
    # pulled in merely for naming an item (another map's shop listing, a use rule, a spell's reagent).
    referrers = {}
    for name, info in tables.items():
        for fk in info["fks"]:
            referrers.setdefault(fk["table"], set()).add(name)
    catalogue = set(WHOLE_CATALOGUES)
    grew = True
    while grew:
        grew = False
        for name, info in tables.items():
            if name in catalogue or not info["fks"]:
                continue
            if all(fk["table"] in catalogue or (referrers.get(fk["table"]) == {name} and
                                                all(inner["table"] in catalogue
                                                    for inner in tables[fk["table"]]["fks"]))
                   for fk in info["fks"]):
                catalogue.add(name)
                catalogue.update(fk["table"] for fk in info["fks"])
                grew = True

    spells = tables[SPELLS_TABLE]
    creatures = tables[CREATURES_TABLE]
    creature_name_at = creatures["columns"].index("internal_name")

    def open_spell_doors():
        """Keeps (scoped) the spells the doors name; True when one was new."""
        wanted = {row[0] for row in spells["rows"]} if every_spell else set()
        effects = tables[ITEM_EFFECTS_TABLE]
        kind_at, spell_at = effects["columns"].index("kind"), effects["columns"].index("value_min")
        # every item ships, and item_effects has no key to items, so it ships whole: every effect row is a door
        wanted |= {row[spell_at] for row in effects["rows"] if row[kind_at] == CAST_ON_SELF_KIND}
        for at in kept[CREATURES_TABLE]:
            wanted |= script_spells(scripts_dir, creatures["rows"][at][creature_name_at])
        grew_any = False
        for at, row in enumerate(spells["rows"]):
            if row[0] in wanted and at not in scoped[SPELLS_TABLE]:
                pulled = closure(SPELLS_TABLE, at) or set()
                keep(pulled)
                kept[SPELLS_TABLE].add(at)
                scoped[SPELLS_TABLE].add(at)
                for table, target in pulled:
                    scoped[table].add(target)
                    reason.setdefault((table, target), (SPELLS_TABLE, at))
                grew_any = True
        return grew_any

    changed = True
    while changed:
        changed = open_spell_doors()
        for name, info in tables.items():
            if not info["fks"]:
                continue
            for at in range(len(info["rows"])):
                if at in kept[name]:
                    continue
                refs = list(references(name, at))
                # a row whose every reference is already kept adds nothing new (a kept mastery's rank bonus)
                anchors = ANCHORED_ONLY_BY.get(name)
                anchored = any((target in scoped[table] and (anchors is None or table in anchors)) or
                               (name in catalogue and target in kept[table])
                               for table, target in refs)
                adds_nothing = bool(refs) and all(target in kept[table] for table, target in refs)
                if not anchored and not adds_nothing:
                    continue
                pulled = closure(name, at)
                if pulled is None:
                    continue
                keep(pulled)
                if name not in catalogue:
                    for table, target in pulled:
                        scoped[table].add(target)
                for table, target in pulled:
                    reason.setdefault((table, target), (name, at))
                changed = True

    # the tables connected (either way) to the maps or the item catalogue; the rest stay whole
    links = {name: set() for name in tables}
    for name, info in tables.items():
        for fk in info["fks"]:
            links[name].add(fk["table"])
            links[fk["table"]].add(name)
    content = set()
    pending = [SCOPE_TABLE, *WHOLE_CATALOGUES]
    while pending:
        name = pending.pop()
        if name in content:
            continue
        content.add(name)
        pending.extend(links[name])

    if len(sys.argv) > 5 and sys.argv[4] == "--why":
        for (table, at), (by, by_at) in sorted(reason.items()):
            if table == sys.argv[5]:
                print("why %s[%d]: brought by %s %s" % (table, at, by, tables[by]["rows"][by_at][:4]))
        return 0

    # localization rows of entities that were trimmed
    present = {}
    for namespace, sources in LOCALIZED_BY.items():
        names = present.setdefault(namespace, set())
        for table, column in sources:
            info = tables[table]
            at_column = info["columns"].index(column)
            names.update(info["rows"][at][at_column] for at in kept[table])
    # staff roles and commands: every row above a player's level, and the text keyed to them
    staff_keys = []
    roles = tables["roles"]
    level_at, role_key_at = roles["columns"].index("role_level"), roles["columns"].index("name_key")
    kept["roles"] = {at for at, row in enumerate(roles["rows"]) if row[level_at] <= PLAYER_ROLE_LEVEL}
    staff_keys += [row[role_key_at] for row in roles["rows"] if row[level_at] > PLAYER_ROLE_LEVEL]
    commands = tables["chat_commands"]
    level_at, invoker_at = commands["columns"].index("role_level"), commands["columns"].index("invoker")
    kept["chat_commands"] = {at for at, row in enumerate(commands["rows"]) if row[level_at] <= PLAYER_ROLE_LEVEL}
    staff_ids = {row[0] for row in commands["rows"] if row[level_at] > PLAYER_ROLE_LEVEL}
    staff_keys += ["chatcmd.%s." % row[invoker_at] for row in commands["rows"] if row[level_at] > PLAYER_ROLE_LEVEL]
    parameters = tables["chat_command_parameters"]
    command_at, level_at = parameters["columns"].index("command_id"), parameters["columns"].index("role_level")
    kept["chat_command_parameters"] = {at for at, row in enumerate(parameters["rows"])
                                       if row[command_at] not in staff_ids and row[level_at] <= PLAYER_ROLE_LEVEL}
    content.update(("roles", "chat_commands", "chat_command_parameters"))

    localization = tables[LOCALIZATION_TABLE]
    key_at = localization["columns"].index("key")
    for at, row in enumerate(localization["rows"]):
        key = row[key_at]
        first, last = key.find("."), key.rfind(".")
        namespace = key[:first]
        if any(key == staff or (staff.endswith(".") and key.startswith(staff)) for staff in staff_keys):
            continue
        if namespace not in present or key[first + 1:last] in present[namespace]:
            kept[LOCALIZATION_TABLE].add(at)
    content.add(LOCALIZATION_TABLE)

    report = []
    for name, info in tables.items():
        if name not in content:
            continue
        before = len(info["rows"])
        info["table"]["rows"] = [row for at, row in enumerate(info["rows"]) if at in kept[name]]
        after = len(info["table"]["rows"])
        if after != before:
            report.append((name, before, after))
    for schema in snapshot["schemas"].values():
        for table in schema["tables"]:
            table.pop("foreign_keys", None)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(snapshot, f, separators=(",", ":"))
    print("trim_snapshot: %d table(s) trimmed" % len(report))
    for name, before, after in sorted(report):
        print("  %-34s %6d -> %6d" % (name, before, after))
    return 0


if __name__ == "__main__":
    sys.exit(main())
