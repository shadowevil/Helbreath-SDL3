"""Read the world server's player statistics (HB-0794) and roll it up into a data mart.

The world writes one file per character, <assets>/data/statistics/players/<character_id>.json, holding
`lifetime`, the open `session` and `recent_sessions` (newest first). Every key is an integer id; the names
below mirror `statistic` / `statistic_table` in src/server/player_statistics.h. Rates (per hour) are derived
here from stat 9 (seconds played), never stored.

  python src/tools/scripts/statistics_tool.py show <character_id> [--sessions]
  python src/tools/scripts/statistics_tool.py mart [--out <file.json>]
  python src/tools/scripts/statistics_tool.py verify

Read-only on the statistics files.
"""

import argparse
import json
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[3]
DEFAULT_ROOT = REPO_ROOT / "bin" / "server" / "data" / "statistics" / "players"
SECONDS_PER_HOUR = 3600
SECONDS_PLAYED = 9
SUPPORTED_FORMAT = 1
# stats with a per-hour rate in the reports
RATE_STATS = (1, 2, 6, 10, 12, 14)

STAT_NAMES = {
	1: "creature_kills",
	2: "experience_gained",
	3: "deaths_by_creature",
	4: "deaths_by_player",
	5: "deaths_other",
	6: "gold_gained",
	7: "gold_spent",
	8: "player_kills",
	9: "seconds_played",
	10: "tiles_traversed",
	11: "tiles_run",
	12: "gold_picked_up",
	13: "levels_gained",
	14: "damage_dealt_creatures",
	15: "damage_dealt_players",
	16: "damage_taken_creatures",
	17: "damage_taken_players",
	18: "physical_hits",
	19: "physical_misses",
	20: "critical_hits",
	21: "gold_from_selling",
	22: "gold_spent_buying",
	23: "mail_sent",
	24: "mail_opened",
	25: "map_changes",
	26: "chat_lines",
	27: "stat_points_spent",
	28: "fishing_casts",
	29: "fishing_catches",
	30: "revives",
	31: "recalls",
	32: "crafts_succeeded",
	33: "crafts_failed",
	34: "blows_dodged",
	35: "blows_blocked",
	36: "sessions",
}

TABLE_NAMES = {
	1: "kills_by_creature",
	2: "item_uses",
	3: "spells_cast",
	4: "gathered",
	5: "crafted",
	6: "seconds_on_map",
	7: "damage_to_creature",
	8: "deaths_to_creature",
}


def stat_name(stat_id: int) -> str:
	return STAT_NAMES.get(stat_id, f"stat_{stat_id}")


def table_name(table_id: int) -> str:
	return TABLE_NAMES.get(table_id, f"table_{table_id}")


def read_block(block) -> tuple:
	"""A statistics block as ({stat_id: value}, {table_id: {key: value}})."""
	if not block:
		return {}, {}
	stats = {int(stat_id): int(value) for stat_id, value in block.get("stats", [])}
	tables = {}
	for table_id, rows in block.get("tables", []):
		tables[int(table_id)] = {int(key): int(value) for key, value in rows}
	return stats, tables


def rates(stats: dict) -> dict:
	seconds = stats.get(SECONDS_PLAYED, 0)
	if seconds <= 0:
		return {}
	hours = seconds / SECONDS_PER_HOUR
	return {f"{stat_name(stat_id)}_per_hour": round(stats.get(stat_id, 0) / hours, 2) for stat_id in RATE_STATS}


def named_block(block) -> dict:
	stats, tables = read_block(block)
	return {
		"stats": {stat_name(stat_id): value for stat_id, value in sorted(stats.items())},
		"rates": rates(stats),
		"tables": {
			table_name(table_id): dict(sorted(rows.items(), key=lambda row: row[1], reverse=True))
			for table_id, rows in sorted(tables.items())
		},
	}


def load_files(root: Path) -> list:
	records = []
	for path in sorted(root.glob("*.json")):
		if not path.stem.isdigit():
			continue
		try:
			records.append((path, json.loads(path.read_text(encoding="utf-8"))))
		except (OSError, json.JSONDecodeError) as error:
			print(f"skipped {path.name}: {error}", file=sys.stderr)
	return records


def add_into(stats_total: dict, tables_total: dict, block) -> None:
	stats, tables = read_block(block)
	for stat_id, value in stats.items():
		stats_total[stat_id] = stats_total.get(stat_id, 0) + value
	for table_id, rows in tables.items():
		target = tables_total.setdefault(table_id, {})
		for key, value in rows.items():
			target[key] = target.get(key, 0) + value


def command_show(args) -> int:
	path = args.root / f"{args.character_id}.json"
	if not path.is_file():
		print(f"no statistics for character {args.character_id} at {path}", file=sys.stderr)
		return 1
	record = json.loads(path.read_text(encoding="utf-8"))
	report = {
		"character_id": record.get("character_id"),
		"character_created_at": record.get("character_created_at", 0),
		"updated_at": record.get("updated_at"),
		"lifetime": named_block(record.get("lifetime")),
		"session": named_block(record.get("session")) if record.get("session") else None,
	}
	if args.sessions:
		report["recent_sessions"] = [
			{
				"session_id": session.get("session_id"),
				"started_at": session.get("started_at"),
				"ended_at": session.get("ended_at"),
				**named_block(session),
			}
			for session in record.get("recent_sessions", [])
		]
	print(json.dumps(report, indent="\t"))
	return 0


def command_mart(args) -> int:
	"""Every character's lifetime summed: world totals, per-id usage tables and per-hour rates."""
	records = load_files(args.root)
	stats_total = {}
	tables_total = {}
	characters = []
	for _, record in records:
		lifetime = record.get("lifetime")
		add_into(stats_total, tables_total, lifetime)
		stats, _ = read_block(lifetime)
		characters.append({
			"character_id": record.get("character_id"),
			"seconds_played": stats.get(SECONDS_PLAYED, 0),
			**rates(stats),
		})
	mart = {
		"characters_counted": len(records),
		"world": named_block({
			"stats": list(stats_total.items()),
			"tables": [[table_id, list(rows.items())] for table_id, rows in tables_total.items()],
		}),
		"characters": sorted(characters, key=lambda row: row["seconds_played"], reverse=True),
	}
	text = json.dumps(mart, indent="\t") + "\n"
	if args.out:
		Path(args.out).write_text(text, encoding="utf-8", newline="\n")
		print(f"wrote {args.out} ({len(records)} character(s))")
	else:
		print(text, end="")
	return 0


def command_verify(args) -> int:
	"""Each file parses, has the known format, and per-id rows agree with their totals."""
	faults = 0
	records = load_files(args.root)
	for path, record in records:
		if record.get("format") != SUPPORTED_FORMAT:
			print(f"{path.name}: format {record.get('format')} (expected {SUPPORTED_FORMAT})")
			faults += 1
			continue
		blocks = [("lifetime", record.get("lifetime")), ("session", record.get("session"))]
		blocks += [(f"recent_sessions[{index}]", block) for index, block in enumerate(record.get("recent_sessions", []))]
		for label, block in blocks:
			stats, tables = read_block(block)
			kills_total = stats.get(1, 0)
			kills_by_creature = sum(tables.get(1, {}).values())
			if kills_by_creature != kills_total:
				print(f"{path.name} {label}: kills by creature {kills_by_creature} != total kills {kills_total}")
				faults += 1
			seconds = stats.get(SECONDS_PLAYED, 0)
			seconds_by_map = sum(tables.get(6, {}).values())
			if tables.get(6) and seconds_by_map != seconds:
				print(f"{path.name} {label}: seconds by map {seconds_by_map} != seconds played {seconds}")
				faults += 1
	print(f"verified {len(records)} file(s), {faults} fault(s)")
	return 1 if faults else 0


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
	parser.add_argument("--root", type=Path, default=DEFAULT_ROOT, help="the players statistics folder")
	commands = parser.add_subparsers(dest="command", required=True)
	show = commands.add_parser("show", help="one character's lifetime and session (names and rates)")
	show.add_argument("character_id", type=int)
	show.add_argument("--sessions", action="store_true", help="also the recent closed sessions")
	show.set_defaults(handler=command_show)
	mart = commands.add_parser("mart", help="every character rolled up: world totals, usage tables, rates")
	mart.add_argument("--out", help="write the mart JSON here instead of stdout")
	mart.set_defaults(handler=command_mart)
	verify = commands.add_parser("verify", help="check every statistics file")
	verify.set_defaults(handler=command_verify)
	args = parser.parse_args()
	return args.handler(args)


if __name__ == "__main__":
	sys.exit(main())
