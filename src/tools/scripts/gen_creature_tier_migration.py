"""gen_creature_tier_migration.py - creature hit ratio, dodge, experience and gold from a threat score (HB-0778, HB-0875).

The method and the user's rulings are in .claude/design/plans/creature_tiering.md. In short:

    threat = sqrt(hp_max x (average melee + average of the strongest damaging spell in the creature's script))
    dodge  = log curve through the slime, liche and abaddon anchors (DODGE_ANCHORS)
    hit    = log curve from the slime to abaddon (HIT_ANCHORS)
    exp    = experience_min / max scaled so experience_min / threat = EXP_PER_THREAT x the creature's reward target

    python src/tools/scripts/gen_creature_tier_migration.py                      (print the table, read-only)
    python src/tools/scripts/gen_creature_tier_migration.py --out stage/server/db/world/data/NNNN_creature_tiers.sql
    python src/tools/scripts/gen_creature_tier_migration.py --gold                 (the gold table, read-only)
    python src/tools/scripts/gen_creature_tier_migration.py --gold-out stage/server/db/world/data/NNNN_creature_gold.sql

    gold   = GOLD_BASE range x (threat / its threat) ^ k, k fitted so GOLD_TOP's gold_drop_max lands on its target

It reads hb_world (read-only) and the creature scripts (src/server/scripts/entity/*/entity_*.h, the spells a
creature casts and its boss flag). Threat reads only HP and damage, and the reward rate is a fixed setting, so a
re-run after the migration lands proposes the same values (experience_max within 1, from rounding): tweak a setting
below and re-run to make the next file.
"""

import argparse
import math
import os
import pathlib
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import db_schemas  # noqa: E402

REPO = pathlib.Path(__file__).resolve().parents[3]
SCRIPTS = REPO / "src" / "server" / "scripts" / "entity"
SPELL_REFS = SCRIPTS / "attack_modules" / "creature_spells.h"
WORLD_SCHEMA = "hb_world"
RELEASE = "0.4.5-alpha"

# ---- settings (user rulings, 2026-10-29) ----
# Only wild creatures are tiered: NPCs (interactable / invulnerable), faction structures and guards, dummies and crops
# keep their values.
EXCLUDED_SUFFIXES = ("_aresden", "_elvine")
EXCLUDED_NAMES = {"dummy", "attack_dummy", "training_dummy", "crops", "guard_neutral", "mana_stone"}
# The curve anchors are creatures, so their own stats move the curve: (creature, value).
DODGE_ANCHORS = (("slime", 20), ("liche", 110), ("abaddon", 212))  # slime 50% at mastery 0, 75% at 10 (base 20)
HIT_ANCHORS = (("slime", 30), ("abaddon", 1600))
# Authored stat changes applied before scoring.
HP_MAX_OVERRIDES = {"liche": 2250}  # "We can even increase it's health"
# Experience per point of threat that counts as a fair 1.0 (the median of the 2026-10-29 data, fixed so a re-run
# does not drift).
EXP_PER_THREAT = 1.009
REWARD_NORMAL = 1.0
REWARD_HIGHER_MID = 1.125  # threat in the top fifth of the slime -> liche curve and above
REWARD_BOSS = 1.25         # a boss_mode script, or EXTRA_BOSSES
HIGHER_MID_FRACTION = 0.8
EXTRA_BOSSES = {"abaddon"}  # no script yet; the end-game boss
DAMAGE_OUTCOME_KIND = 1     # spell_outcomes.kind: damage
# Gold per drop (HB-0875, user rulings 2026-11-04/05): gold = slime range x (threat / slime threat) ^ k, with k fitted
# so the top anchor's gold_drop_max lands on its target ("~400-1600" for abaddon).
GOLD_BASE = ("slime", 1, 4)
GOLD_TOP = ("abaddon", 1600)


def query(sql):
	return [line.split("\t") for line in db_schemas.invoke_mysql(sql, schema=WORLD_SCHEMA)]


def script_facts():
	"""creature internal_name -> (spell names, boss) from the entity scripts."""
	facts = {}
	for header in sorted(SCRIPTS.glob("*/entity_*.h")):
		text = header.read_text(encoding="utf-8")
		found = re.search(r'creature_ref\s+creature\s*=\s*\{\s*\.id\s*=\s*\d+\s*,\s*\.internal_name\s*=\s*"(\w+)"', text)
		if not found:
			print(f"warning: {header.name} names no creature_ref; its spells and boss flag are not read", file=sys.stderr)
			continue
		code = re.sub(r"//[^\n]*", "", text)  # a commented-out spell or flag does not count
		facts[found.group(1)] = (re.findall(r"creature_spells::(\w+)", code), re.search(r"boss_mode\s*=\s*true", code) is not None)
	return facts


def spell_averages():
	"""creature_spells name -> average damage per hit (its damage outcome's base range; creatures never scale)."""
	ids = {m.group(1): int(m.group(2)) for m in
	       re.finditer(r"spell_ref (\w+) = \{\.id = (\d+)", SPELL_REFS.read_text(encoding="utf-8"))}
	damage = {}
	for spell_id, low, high in query("SELECT s.id, o.magnitude_min, o.magnitude_max FROM spells s JOIN spell_outcomes o "
	                                 f"ON o.set_id = s.outcome_set_id WHERE o.kind = {DAMAGE_OUTCOME_KIND}"):
		# a spell may hold several damage outcomes: the strongest one counts
		damage[int(spell_id)] = max(damage.get(int(spell_id), 0), (int(low) + int(high)) / 2)
	return {name: damage.get(spell_id, 0) for name, spell_id in ids.items()}


def along(value, low, high):
	return math.log(value / low) / math.log(high / low)


def on_curve(threat, anchors, threat_of):
	"""Log interpolation between the two anchors around this threat (the outer pair beyond either end)."""
	points = [(threat_of[name], value) for name, value in anchors]
	for (t0, v0), (t1, v1) in zip(points, points[1:]):
		if threat <= t1 or (t1, v1) == points[-1]:
			return round(v0 * (v1 / v0) ** along(threat, t0, t1))
	raise AssertionError("unreachable")


def build():
	facts = script_facts()
	spells = spell_averages()
	creatures = []
	for row in query("SELECT id, internal_name, hp_min, hp_max, damage_min, damage_max, hit_ratio, dodge_min, dodge_max, "
	                 "experience_min, experience_max, invulnerable, interactable FROM creatures ORDER BY id"):
		cid, name = int(row[0]), row[1]
		hp_min, hp_max, dmg_min, dmg_max, hit, dodge_min, dodge_max, exp_min, exp_max, invulnerable, interactable = (
			int(value) for value in row[2:])
		if (invulnerable or interactable or name in EXCLUDED_NAMES or name.endswith(EXCLUDED_SUFFIXES)
		        or exp_min <= 0 or dmg_max <= 0):
			continue
		new_hp_max = HP_MAX_OVERRIDES.get(name, hp_max)
		new_hp_min = round(hp_min * new_hp_max / hp_max)
		script_spells, boss = facts.get(name, ([], False))
		spell = max((spells.get(s, 0) for s in script_spells), default=0)
		threat = math.sqrt(new_hp_max * ((dmg_min + dmg_max) / 2 + spell))
		creatures.append({"id": cid, "name": name, "hp": (hp_min, hp_max), "new_hp": (new_hp_min, new_hp_max),
		                  "hit": hit, "dodge": (dodge_min, dodge_max), "exp": (exp_min, exp_max), "threat": threat,
		                  "boss": boss or name in EXTRA_BOSSES})
	threat_of = {c["name"]: c["threat"] for c in creatures}
	missing = sorted({name for name, _ in DODGE_ANCHORS + HIT_ANCHORS} - threat_of.keys())
	if missing:
		raise SystemExit(f"refused: anchor creature(s) not tiered (excluded, or no damage / experience): {', '.join(missing)}")
	low, mid = threat_of[DODGE_ANCHORS[0][0]], threat_of[DODGE_ANCHORS[1][0]]
	higher_mid_from = low * (mid / low) ** HIGHER_MID_FRACTION
	for c in creatures:
		c["new_dodge"] = on_curve(c["threat"], DODGE_ANCHORS, threat_of)
		c["new_hit"] = on_curve(c["threat"], HIT_ANCHORS, threat_of)
		c["target"] = REWARD_BOSS if c["boss"] else REWARD_HIGHER_MID if c["threat"] >= higher_mid_from else REWARD_NORMAL
		scale = c["target"] * EXP_PER_THREAT * c["threat"] / c["exp"][0]
		c["new_exp"] = (round(c["exp"][0] * scale), round(c["exp"][1] * scale))
	return sorted(creatures, key=lambda c: c["threat"]), higher_mid_from


def print_table(creatures, higher_mid_from):
	print(f"higher mid-game from threat {higher_mid_from:.0f}")
	print(f"{'creature':<26}{'threat':>8}  {'hp_max':>12}  {'dodge':>10}  {'hit':>11}  reward  {'experience':>24}")
	for c in creatures:
		reward = c["exp"][0] / c["threat"] / EXP_PER_THREAT
		print(f"{c['name']:<26}{c['threat']:>8.1f}  {c['hp'][1]:>5} -> {c['new_hp'][1]:<5}"
		      f"{c['dodge'][0]:>5} -> {c['new_dodge']:<5}{c['hit']:>5} -> {c['new_hit']:<5} {reward:>4.2f}->{c['target']:<5}"
		      f"{c['exp'][0]:>5}-{c['exp'][1]:<5} -> {c['new_exp'][0]}-{c['new_exp'][1]}")


def write_sql(creatures, path):
	lines = [f"-- release: {RELEASE}",
	         "-- HB-0778: wild creatures' hit ratio, dodge and experience from their threat score (generated by",
	         "--   src/tools/scripts/gen_creature_tier_migration.py; method: .claude/design/plans/creature_tiering.md).",
	         "-- Each UPDATE is keyed by id and guarded on internal_name. Re-running converges (fixed values).",
	         ""]
	for c in sorted(creatures, key=lambda c: c["id"]):
		hp = ""
		if c["new_hp"] != c["hp"]:
			hp = f"`hp_min` = {c['new_hp'][0]}, `hp_max` = {c['new_hp'][1]}, "
		lines.append(f"UPDATE `creatures` SET {hp}`hit_ratio` = {c['new_hit']}, `dodge_min` = {c['new_dodge']}, "
		             f"`dodge_max` = {c['new_dodge']}, `experience_min` = {c['new_exp'][0]}, "
		             f"`experience_max` = {c['new_exp'][1]} WHERE `id` = {c['id']} AND `internal_name` = '{c['name']}';")
	path.write_bytes(("\n".join(lines) + "\n").encode("ascii"))  # LF, as the other data migrations
	print(f"wrote {len(creatures)} UPDATE(s) to {path}")


def add_gold(creatures):
	"""Sets c["gold"] = (gold_drop_min, gold_drop_max) on the GOLD_BASE -> GOLD_TOP power curve; returns the exponent."""
	threat_of = {c["name"]: c["threat"] for c in creatures}
	base_name, base_min, base_max = GOLD_BASE
	top_name, top_max = GOLD_TOP
	missing = sorted({base_name, top_name} - threat_of.keys())
	if missing:
		raise SystemExit(f"refused: gold anchor creature(s) not tiered: {', '.join(missing)}")
	exponent = math.log(top_max / base_max) / math.log(threat_of[top_name] / threat_of[base_name])
	for c in creatures:
		scale = (c["threat"] / threat_of[base_name]) ** exponent
		low = max(1, round(base_min * scale))
		c["gold"] = (low, max(low, round(base_max * scale)))
	return exponent


def print_gold(creatures, exponent):
	print(f"gold exponent k = {exponent:.4f} ({GOLD_BASE[0]} {GOLD_BASE[1]}-{GOLD_BASE[2]} -> {GOLD_TOP[0]} max {GOLD_TOP[1]})")
	print(f"{'creature':<26}{'threat':>8}  {'gold_drop':>12}")
	for c in creatures:
		print(f"{c['name']:<26}{c['threat']:>8.1f}  {c['gold'][0]:>5}-{c['gold'][1]:<6}")


def write_gold_sql(creatures, exponent, path):
	lines = [f"-- release: {RELEASE}",
	         "-- HB-0875: wild creatures' gold_drop_min / max from their threat score (generated by",
	         "--   src/tools/scripts/gen_creature_tier_migration.py --gold-out; method: .claude/design/plans/creature_drops.md",
	         f"--   sect. 7). gold = {GOLD_BASE[0]} {GOLD_BASE[1]}-{GOLD_BASE[2]} x (threat / {GOLD_BASE[0]} threat) ^ "
	         f"{exponent:.4f}, fitted to {GOLD_TOP[0]} max {GOLD_TOP[1]}.",
	         "-- Each UPDATE is keyed by id and guarded on internal_name.",
	         ""]
	for c in sorted(creatures, key=lambda c: c["id"]):
		lines.append(f"UPDATE `creatures` SET `gold_drop_min` = {c['gold'][0]}, `gold_drop_max` = {c['gold'][1]} "
		             f"WHERE `id` = {c['id']} AND `internal_name` = '{c['name']}';")
	path.write_bytes(("\n".join(lines) + "\n").encode("ascii"))  # LF, as the other data migrations
	print(f"wrote {len(creatures)} UPDATE(s) to {path}")


def refuse_existing(path):
	if path.exists():
		print(f"refused: {path} exists (migrations are append-only; pick the next NNNN)", file=sys.stderr)
		return True
	return False


def main():
	parser = argparse.ArgumentParser(description="Creature hit ratio, dodge, experience and gold from a threat score "
	                                             "(HB-0778, HB-0875).")
	parser.add_argument("--out", help="write the tier data migration here (refuses an existing file)")
	parser.add_argument("--gold", action="store_true", help="print the gold table instead of the tier table")
	parser.add_argument("--gold-out", help="write the gold data migration here (refuses an existing file)")
	args = parser.parse_args()
	if args.out and (args.gold or args.gold_out):
		parser.error("--out writes the tier migration; run it apart from --gold / --gold-out")
	creatures, higher_mid_from = build()
	if args.gold or args.gold_out:
		exponent = add_gold(creatures)
		print_gold(creatures, exponent)
		if args.gold_out:
			path = pathlib.Path(args.gold_out)
			if refuse_existing(path):
				return 1
			write_gold_sql(creatures, exponent, path)
		return 0
	print_table(creatures, higher_mid_from)
	if args.out:
		path = pathlib.Path(args.out)
		if refuse_existing(path):
			return 1
		write_sql(creatures, path)
	return 0


if __name__ == "__main__":
	sys.exit(main())
