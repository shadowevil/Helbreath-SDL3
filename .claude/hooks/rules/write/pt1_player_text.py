"""PT1 - player-seen text describes the feature as implemented (user rule 2026-10-06, RULES.md sect. 34, CLAUDE.md
"Player-seen text describes the feature as implemented").

Scope, by the user's own refinement: only the player-seen STRING LITERAL is checked. A SQL comment, a code comment and an
unbound `{token}` placeholder are never hits. The player-seen strings a write hook can read are the literals of a
`localization` statement (INSERT / INSERT OR REPLACE / REPLACE INTO / UPDATE localization) in a SQL file under
stage/server/db/world/ (migrations and world/data/). The client's lang.json lives inside stage/client/data/general.hba
and is not a file a Write/Edit hook sees (the Workbench MCP's set_entry_text carries it; not covered here).

PT1: a changed line of such a statement whose literal says a feature is missing or unbuilt: not implemented / not yet
  built, coming soon, TODO / TBD / placeholder text, will be added / in a future update, "no X exists in this world",
  "exists ... yet", "does nothing yet". Bare `yet` and `does nothing` are NOT matched: they are ordinary prose (an NPC
  "not yet laid out for trade", Berserk "does nothing whatever for spellcraft").

A rule reports only the lines the write changes. Waiver: `-- built-ok: <why>` (non-blank reason) on the line or in the
unbroken run of comment lines above it, for a phrase that is in-world speech and not build state.
Log-only: never in ENFORCE."""
import re
import time
from bisect import bisect_right

from hooklib.output import SAMPLE_MAX, excerpt
from hooklib.policy import ENFORCE, MODE
from rules.write.wk1_database_values import TEXT_MAX_CHARS, migration_source, sql_waived

MSG = {
    "PT1": "Player-seen text says a feature is missing or not built. Describe what it does once built (user rule "
           "2026-10-06, CLAUDE.md 'Player-seen text describes the feature as implemented'): build state belongs in "
           "docs and tickets, and an unbound {token} placeholder or a SQL comment may say what is pending. A phrase "
           "that is in-world speech, not build state, takes a `-- built-ok: <why>` comment on or just above the line.",
}

WORLD_SQL = re.compile(r"(?:^|/)stage/server/db/world/(?:[^/]+/)*[^/]+\.sql$")
WAIVER = "built-ok"
CONTEXT_CHARS = 40  # text kept either side of the matched phrase in a log sample

# comments and strings, each running to the end of the text when unterminated (so a hostile file stays linear)
TOKEN = re.compile(r"--[^\n]*|/\*.*?(?:\*/|\Z)|'(?:[^']|'')*'?|`[^`]*`?|\"[^\"]*\"?|;", re.S)
HEAD = re.compile(r"\s*(?:(?:INSERT(?:\s+OR\s+\w+)?|REPLACE)\s+INTO\s+[`\"\[]?localization\b"
                  r"|UPDATE\s+[`\"]?localization\b)", re.I)
PLACEHOLDER = re.compile(r"\{[^{}]*\}")
PLACEHOLDER_FILL = "\x01"  # neither a space nor a word character: a blanked {token} neither joins nor splits a phrase
WHERE_OR_PAREN = re.compile(r"[()]|\bWHERE\b", re.I)
GAP = re.compile(r"(\[[^\]]*\])|( )")
GAP_MAX = 16  # most whitespace characters a phrase may carry between two words; unbounded, `\s+` beside the
              # overlapping `[\w ]` classes backtracks quadratically (4,000 spaces after "when the" took 8 s)


def spaced(pattern):
    """The pattern with every space outside a character class read as a bounded run of whitespace (a phrase may
    wrap or carry a double space)."""
    return GAP.sub(lambda m: m.group(1) or r"\s{1,%d}" % GAP_MAX, pattern)


BUILD_STATE = re.compile("|".join(spaced(p) for p in (
    # said outright
    r"\bunimplemented\b",
    r"\bnot (?:yet )?implemented\b",
    r"\bnot yet (?:supported|in the game|in this world|exist\w*)\b",
    r"\byet to be (?:implemented|added to (?:the game|this world))\b",
    # markers
    r"\bcoming soon\b",
    r"\bunder construction\b",
    r"\bwork in progress\b",
    r"(?-i:\b(?:WIP|TODO|TBD)\b)",  # upper case only: `wip` and `todo` are words
    r"\blorem ipsum\b",
    r"\bplaceholder (?:text|description|name)\b",
    # promised
    r"\b(?:will|would) be implemented\b",
    r"\b(?:will|would) be (?:added|introduced) (?:later|soon|in a (?:future|later)|in the (?:future|next)|"
    r"with (?:a|the) (?:next|future|later)|to the (?:game|world))\b",
    r"\bin a (?:future|later) (?:update|version|patch|release|build)\b",
    r"\bwhen (?:it|they|this|that|the [\w ]{1,20}) (?:is|are|gets?) implemented\b",
    r"\bonce (?:it|they|this|that|the [\w ]{1,20}) (?:is|are|gets?) implemented\b",
    # absent
    # a bare "no finer blade exists in the world" is in-world praise; it needs a build-state marker
    r"\bno [\w' -]{1,30}? exists? (?:in|within|anywhere in) (?:this|the) (?:world|game) "
    r"(?:yet|currently|as of now|right now|at present|for now)\b",
    r"\b(?:does not|doesn't|do not|don't) exist (?:in (?:this|the) (?:world|game) )?yet\b",
    r"\bexist(?:s|ed)?\b[\w ]{0,25}\byet\b",  # no comma: "exists, yet few take it" is prose
    # inert
    r"\b(?:does|do) nothing (?:at all )?(?:yet|for now|at present|currently)\b",
    r"\bno effect (?:yet|for now|at present|currently)\b",
    r"\bnothing (?:uses|consumes|fires) (?:it|them|this) yet\b",
)), re.I)


def localization_literals(text):
    """[(offset of the literal's first character after its quote, its content with '' read as ')] for every string
    literal of every statement that writes the localization table, outside every WHERE clause (a literal in
    a WHERE clause is a condition on the old row, not text a player reads)."""
    masked = []  # the text with comments blanked
    bare = []  # the text with comments, strings and quoted names blanked: where the keywords can be found
    pos = 0
    strings = []
    bounds = []
    for m in TOKEN.finditer(text):
        tok = m.group(0)
        gap = text[pos:m.start()]
        masked.append(gap)
        bare.append(gap)
        pos = m.end()
        bare.append(" " * len(tok))
        if tok.startswith(("--", "/*")):
            masked.append(" " * len(tok))
        else:
            masked.append(tok)
            if tok == ";":
                bounds.append(m.start())
            elif tok[0] == "'":
                strings.append((m.start(), tok))
    masked.append(text[pos:])
    bare.append(text[pos:])
    masked = "".join(masked)
    bare = "".join(bare)
    bounds.append(len(text))
    out = []
    start = 0
    index = 0
    for end in bounds:
        first = index
        while index < len(strings) and strings[index][0] < end:
            index += 1
        if HEAD.match(masked, start, end):  # the masked comments before the keyword are blanks, however long
            out.extend(literals_outside_where(bare, strings[first:index], start, end))
        start = end + 1
    return out


def literals_outside_where(bare, strings, start, end):
    """[(offset, content), ...] of the statement's string literals that sit outside every WHERE clause, a WHERE
    ruling the rest of its own parenthesis level (a subquery's WHERE ends at its closing parenthesis)."""
    out = []
    events = WHERE_OR_PAREN.finditer(bare, start, end)
    pending = next(events, None)
    levels = [False]  # per open parenthesis: has a WHERE been seen at this level
    for s, tok in strings:
        while pending is not None and pending.start() < s:
            word = pending.group(0)
            if word == "(":
                levels.append(False)
            elif word == ")":
                if len(levels) > 1:
                    levels.pop()
            else:
                levels[-1] = True
            pending = next(events, None)
        if not any(levels):
            body = tok[1:-1] if len(tok) > 1 and tok.endswith("'") else tok[1:]
            out.append((s + 1, body.replace("''", "'")))
    return out


def player_text_lines(text, changed):
    """[(line index, excerpt of the phrase), ...] for PT1 over the changed lines of one SQL file."""
    if "localization" not in text.lower():
        return []
    starts = [0]
    for m in re.finditer("\n", text):
        starts.append(m.end())
    lines = text.split("\n")
    out = []
    seen = set()
    for offset, body in localization_literals(text):
        probe = PLACEHOLDER.sub(lambda m: PLACEHOLDER_FILL * len(m.group(0)), body)
        for m in BUILD_STATE.finditer(probe):
            line = bisect_right(starts, offset) - 1 + body.count("\n", 0, m.start())
            if line in seen or (changed is not None and line not in changed):
                continue
            if sql_waived(lines, line, WAIVER):
                continue
            seen.add(line)
            out.append((line, excerpt(body[max(0, m.start() - CONTEXT_CHARS):m.end() + CONTEXT_CHARS])))
    return out


def evaluate_tool(event, offline=False):
    """[(rel, "PT1", [(line index, excerpt), ...], whole), ...] for a Write/Edit/MultiEdit of a world SQL file."""
    tool = event.get("tool_name") or ""
    ti = event.get("tool_input")
    if tool not in ("Write", "Edit", "MultiEdit") or not isinstance(ti, dict):
        return []
    path = ti.get("file_path")
    if not isinstance(path, str):
        return []
    norm = path.replace("\\", "/")
    low = norm.lower()
    if not WORLD_SQL.search(low):
        return []
    got = migration_source(tool, ti, offline)
    if got is None or len(got[0]) > TEXT_MAX_CHARS:
        return []
    text, changed = got
    found = player_text_lines(text.replace("\r\n", "\n"), changed)
    if not found:
        return []
    return [(norm[low.rfind("stage/server/db/"):], "PT1", found, tool == "Write")]


def log_rows(event, tool_hits, shell_hits, ms):
    ts = time.strftime("%Y-%m-%dT%H:%M:%S%z")
    return [{
        "ts": ts, "mode": "enforce" if rid in ENFORCE else MODE, "rule": rid,
        "tool": event.get("tool_name"), "file": rel, "whole": whole, "n": len(found),
        "lines": [ln + 1 for ln, _ in found[:SAMPLE_MAX]], "sample": [t for _, t in found[:SAMPLE_MAX]],
        "session": event.get("session_id"), "agent": event.get("agent_id"),
        "ms": ms, "msg": MSG.get(rid, ""),
    } for rel, rid, found, whole in tool_hits]


def decide(event, tool_hits, shell_hits, enforce=None):
    """The PreToolUse deny for the hits whose id is enforced, or None. Never in the real ENFORCE."""
    enforce = ENFORCE if enforce is None else enforce
    reasons = ["%s: %s:%d `%s` - %s" % (rid, rel, found[0][0] + 1, found[0][1], MSG.get(rid, ""))
               for rel, rid, found, _whole in tool_hits if rid in enforce]
    if not reasons:
        return None
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                   "permissionDecisionReason": " | ".join(reasons)}}


# ---- self-test -------------------------------------------------------------------------------------
MIG = "stage/server/db/world/0300_x.sql"
SCALE_REPEAT = 20000  # statements or tokens of the hostile files
SCALE_SECONDS = 2.0  # what they may take together; the hook timeout is 10 s
WHITESPACE_RUN = 50000  # characters of one whitespace run in a hostile literal
WHITESPACE_SECONDS = 1.0  # what each such file may take (measured 0.04-0.22 s; the unbounded gap took 8 s at 4,000)


def upd(text, key="spell.x.description"):
    return "UPDATE localization SET text = '%s' WHERE key = '%s';\n" % (text, key)


# (path, text, must fire?) - each judged as a whole-file Write
CASES = [
    # the trigger text, in each statement form
    (MIG, upd("A ward against loosed arrows. No bow exists in this world yet, so it turns nothing aside."), True),
    (MIG, "INSERT INTO localization (key, locale, text) VALUES ('a', 'enUS', 'Not yet implemented.');\n", True),
    (MIG, "INSERT INTO `localization` (`key`, `locale`, `text`) VALUES\n\t('a', 'enUS', 'Coming soon.');\n", True),
    (MIG, "INSERT OR REPLACE INTO localization (key, locale, text) VALUES ('a', 'enUS', 'TODO');\n", True),
    (MIG, "REPLACE INTO localization (key, locale, text) VALUES ('a', 'enUS', 'Under construction');\n", True),
    (MIG, "update localization set text = 'It will be added soon.' where key = 'a';\n", True),
    ("stage/server/db/world/data/0020_x.sql", upd("Not yet implemented."), True),
    ("C:\\r\\Helbreath\\stage\\server\\db\\world\\0301_x.sql", upd("Not yet implemented."), True),
    # each phrase family
    (MIG, upd("Heals a little. It is not built yet and unimplemented."), True),
    (MIG, upd("This is not yet supported."), True),
    (MIG, upd("This item is yet to be added to the game."), True),
    (MIG, upd("It is not yet in this world."), True),
    (MIG, upd("This is not yet available, and the cart is not yet built."), False),
    (MIG, upd("Placeholder text for now."), True),
    (MIG, upd("TBD"), True),
    (MIG, upd("Lorem ipsum dolor."), True),
    (MIG, upd("It will be introduced with the next patch."), True),
    (MIG, upd("It arrives in a future update."), True),
    (MIG, upd("It works when the bow is implemented."), True),
    (MIG, upd("Once the bow is implemented it turns arrows."), True),
    # review fix 3: "no X exists in this world" needs a build-state marker; praise without one is in-world speech
    (MIG, upd("No finer blade exists in the world."), False),
    (MIG, upd("No finer blade exists in this world."), False),
    (MIG, upd("No finer blade exists in the world and none is keener."), False),
    (MIG, upd("No arrow exists anywhere in the game that flies truer."), False),    (MIG, upd("No arrow exists anywhere in the game."), False),
    (MIG, upd("No bow exists in this world currently."), True),
    (MIG, upd("No bow exists in the game right now."), True),
    (MIG, upd("No bow exists anywhere in the game as of now."), True),
    (MIG, upd("No bow exists in this world at present."), True),
    (MIG, upd("A ward against loosed arrows. No bow exists in this world yet, so it turns nothing aside."), True),
    # review nit: a phrase may wrap or carry a double space
    (MIG, upd("Not   yet implemented."), True),
    (MIG, "UPDATE localization SET text = 'It is not yet\nimplemented.' WHERE key = 'a';\n", True),
    (MIG, "UPDATE localization SET text = 'Coming\n\tsoon' WHERE key = 'a';\n", True),
    (MIG, upd("It does\nnothing yet."), True),
    (MIG, upd("It is not" + " " * 16 + "implemented."), True),
    (MIG, upd("It is not" + " " * 17 + "implemented."), False),  # the gap is bounded (GAP_MAX), a longer run is not a phrase
    (MIG, upd("It is not {amount} implemented."), False),
    (MIG, upd("{amount}  coming soon"), True),
    # review fix 2: only the literals before a top-level WHERE are player text
    (MIG, "UPDATE localization SET text = 'It turns each arrow aside.' WHERE key = 'k' AND text LIKE "
          "'A ward against loosed arrows. No bow exists in this world yet%';\n", False),
    (MIG, "UPDATE localization SET text = 'fixed' WHERE text = 'Not yet implemented.';\n", False),
    (MIG, "update localization set text = 'fixed'\nwhere key = 'k'\n  and text = 'TODO';\n", False),
    (MIG, "UPDATE localization SET text = 'Not yet implemented' WHERE key = 'k';\n", True),
    (MIG, "UPDATE localization SET text = 'It is not yet implemented where it counts.' WHERE key = 'k';\n", True),
    (MIG, "UPDATE localization SET text = 'TODO' WHERE key = 'k' AND locale = 'enUS';\n", True),
    (MIG, "INSERT INTO localization (key, locale, text) SELECT 'k', 'enUS', 'fine' FROM t WHERE x = 'TODO';\n", False),
    (MIG, "INSERT INTO localization (key, locale, text) SELECT 'k', 'enUS', 'TODO' FROM t WHERE x = 'y';\n", True),
    (MIG, "UPDATE localization SET text = (SELECT 'fine' FROM t WHERE x = 'TODO') WHERE key = 'k';\n", False),
    (MIG, "UPDATE localization SET text = (SELECT 'TODO' FROM t WHERE x = 'y') WHERE key = 'k';\n", True),
    (MIG, "UPDATE localization SET text = (SELECT 'fine' FROM t WHERE x = 'y') || 'TODO' WHERE key = 'k';\n", True),
    (MIG, "UPDATE localization SET text = 'TODO'\nWHERE key = 'k';\nUPDATE localization SET text = 'fine' WHERE key = 'TODO';\n", True),
    (MIG, "UPDATE localization SET text = 'fine' WHERE key = 'TODO';\nUPDATE localization SET text = 'TODO' WHERE key = 'k';\n", True),
    (MIG, "UPDATE localization SET text = 'fine' WHERE key = 'k';\nUPDATE spells SET n = 'TODO' WHERE id = 1;\n", False),
    # review fix 1: a waiver at the END of the file never waives a hit at the top (lines[-1])
    (MIG, upd("Not yet implemented.").rstrip("\n") + "\n-- built-ok: why", True),
    (MIG, upd("Not yet implemented.") + "SELECT 1;\n-- built-ok: why", True),
    (MIG, "SELECT 1;\n" + upd("Not yet implemented.") + "SELECT 1;\n-- built-ok: why", True),
    (MIG, "-- built-ok: why\n" + upd("Not yet implemented."), False),
    (MIG, upd("Not yet implemented.").rstrip("\n") + " -- built-ok: why\n", False),
    (MIG, upd("The bow doesn''t exist yet."), True),
    (MIG, upd("The bow does not exist in this world yet."), True),
    (MIG, upd("It does nothing yet."), True),
    (MIG, upd("It does nothing at all for now."), True),
    (MIG, upd("It has no effect currently."), True),
    (MIG, upd("NOT YET IMPLEMENTED"), True),
    # a later line of a multi-line literal; a second statement on the same line
    (MIG, "UPDATE localization SET text = 'A fine ward.\nIt is not yet implemented.' WHERE key = 'a';\n", True),
    (MIG, "SELECT 1; " + upd("Not yet implemented."), True),
    # ordinary prose is not build state
    (MIG, upd("It does nothing whatever for spellcraft, and it may be laid on yourself or on an ally."), False),
    (MIG, upd("My scrolls and reagents are not yet laid out for trade. Return when the town has settled."), False),
    (MIG, upd("Nothing sealed yet. The east-road raids may change that soon."), False),
    (MIG, upd("It lasts two seconds yet."), False),
    (MIG, upd("A ward against loosed arrows. It turns each arrow aside, and was never any answer to magic."), False),
    (MIG, upd("The old road still exists, yet few take it."), False),
    (MIG, upd("It does nothing against the dead."), False),
    (MIG, upd("It has no effect on allies."), False),
    (MIG, upd("The mage will be added to your party."), False),
    (MIG, upd("Return once the wall is built, and the bridge will be built by spring."), False),
    (MIG, upd("My potions are not yet ready, and the bell is not yet built."), False),
    (MIG, upd("The wall is yet to be built."), False),
    (MIG, upd("It will be released upon the dead."), False),
    (MIG, upd("A todo list and a wip of a whip."), False),
    (MIG, upd("A coming of age gift."), False),
    (MIG, upd("Heals {heal_min} to {heal_max}."), False),
    # a placeholder is allowed to stand for a value that arrives later
    (MIG, upd("Turns {arrow_count} arrows; {not_yet_implemented} is a token."), False),
    (MIG, upd("Heals {todo_amount}."), False),
    # a statement preceded by a long comment block (the seed dumps open with one) is still a localization statement
    (MIG, ("-- " + "a long header comment " * 40 + "\n") * 3 + upd("Not yet implemented."), True),
    (MIG, "/* " + "a long header comment " * 40 + " */\n" + upd("Not yet implemented."), True),
    # comments are never hits
    (MIG, "-- No bow exists in this world yet, so this is not yet implemented\n" + upd("A ward."), False),
    (MIG, upd("A ward.") + "/* TODO: write the real text; not yet implemented */\n", False),
    (MIG, upd("A ward.").replace(";\n", "; -- coming soon\n"), False),
    # only localization statements, and only inside the strings
    (MIG, "UPDATE spells SET name = 'Not yet implemented' WHERE id = 1;\n", False),
    (MIG, "INSERT INTO items (name) VALUES ('coming soon');\n", False),
    (MIG, "UPDATE localization_log SET note = 'TODO';\n", False),
    (MIG, "SELECT 'TODO' FROM localization;\n", False),
    (MIG, upd("A ward.") + "UPDATE spells SET name = 'TODO' WHERE id = 1;\n", False),
    (MIG, "UPDATE localization SET text = 'a;b TODO' WHERE key = 'k';\nUPDATE spells SET n = 'TODO';\n", True),
    (MIG, "UPDATE localization SET text = 'a;b' WHERE key = 'k';\nUPDATE spells SET n = 'TODO';\n", False),
    (MIG, "UPDATE localization SET text = 'A ward.' WHERE key = 'k';\nUPDATE spells SET n = 'TODO';\n", False),
    # the waiver
    (MIG, "-- built-ok: the keeper is out of stock, in-world speech\n" + upd("Not yet implemented."), False),
    (MIG, upd("Not yet implemented.").replace(";\n", "; -- built-ok: in-world speech\n"), False),
    (MIG, "-- built-ok:\n" + upd("Not yet implemented."), True),
    (MIG, "-- built-ok: why\nSELECT 1;\n" + upd("Not yet implemented."), True),
    (MIG, "-- not built-ok: why\n" + upd("Not yet implemented."), True),
    # other paths, other files
    ("stage/server/db/dev/0300_x.sql", upd("Not yet implemented."), False),
    ("stage/server/db/player/0300_x.sql", upd("Not yet implemented."), False),
    ("stage/server/db/gamedata/0300_x.sql", upd("Not yet implemented."), False),
    ("stage/server/db/world/x.txt", upd("Not yet implemented."), False),
    ("src/server/x.sql", upd("Not yet implemented."), False),
    ("stage/server/db/world/0300_x.sql.bak", upd("Not yet implemented."), False),
]


def as_event(path, text, tool="Write"):
    return {"tool_name": tool, "tool_input": {"file_path": path, "content": text}}


def judge(path, text):
    """Whether a whole-file Write of `text` fires PT1."""
    return bool(evaluate_tool(as_event(path, text), offline=True))


def run_self_test():
    """(case count, [failure, ...]): the table, the line numbers, the on-disk path (only changed lines count), the
    log line, the deny path, hostile input."""
    import json
    import os
    import tempfile
    failures = []
    count = len(CASES)
    if not any(c[2] for c in CASES) or not any(not c[2] for c in CASES):
        failures.append("PT1 lacks a must-fire or must-not-fire case")
    for path, text, want in CASES:
        if judge(path, text) != want:
            failures.append("PT1 must %s: %s %r" % ("fire" if want else "not fire", path, text[:90]))
    # the real entry: a Read, an Edit snippet and a MultiEdit (offline), no path, the reported line
    count += 6
    if evaluate_tool({"tool_name": "Read", "tool_input": {"file_path": MIG}}):
        failures.append("evaluate_tool judged a Read")
    snippet = {"tool_name": "Edit", "tool_input": {"file_path": MIG, "old_string": "a",
                                                    "new_string": upd("Not yet implemented.")}}
    got = evaluate_tool(snippet, offline=True)
    if not got or [ln for ln, _ in got[0][2]] != [0]:
        failures.append("an Edit snippet must report the literal's line: %r" % (got,))
    multi = {"tool_name": "MultiEdit", "tool_input": {"file_path": MIG, "edits": [
        {"old_string": "a", "new_string": upd("Coming soon.")}]}}
    if not evaluate_tool(multi, offline=True):
        failures.append("a MultiEdit of a world migration did not fire PT1")
    if evaluate_tool({"tool_name": "Write", "tool_input": {"file_path": None, "content": "x"}}):
        failures.append("a Write with no path was judged")
    two = judge_lines("-- header\n\n" + upd("fine") + upd("Not yet implemented.") + upd("TODO"))
    if two != [4, 5]:
        failures.append("PT1 reported the wrong lines: %r" % (two,))
    multiline = judge_lines("UPDATE localization SET text = 'one\ntwo\nthree TODO' WHERE key = 'a';\n")
    if multiline != [3]:
        failures.append("PT1 must report the line inside a multi-line literal: %r" % (multiline,))
    # on disk: only the lines the write changes count
    count += 5
    with tempfile.TemporaryDirectory(prefix="pt1_selftest_") as tmp:
        db = os.path.join(tmp, "stage", "server", "db", "world")
        os.makedirs(db)
        path = os.path.join(db, "0300_x.sql")
        old = upd("fine one") + upd("Not yet implemented.") + upd("fine two")
        with open(path, "w", encoding="ascii", newline="") as fh:
            fh.write(old)
        unrelated = {"tool_name": "Edit", "tool_input": {"file_path": path, "old_string": "fine one", "new_string": "fine 1"}}
        if evaluate_tool(unrelated):
            failures.append("PT1 fired on an edit that did not touch the phrase's line")
        touch = {"tool_name": "Edit", "tool_input": {"file_path": path, "old_string": "Not yet implemented.",
                                                      "new_string": "Not yet implemented, sorry."}}
        got = evaluate_tool(touch)
        if not got or [ln for ln, _ in got[0][2]] != [1]:
            failures.append("PT1 did not fire on an edit of the phrase's own line: %r" % (got,))
        fix = {"tool_name": "Edit", "tool_input": {"file_path": path, "old_string": "Not yet implemented.",
                                                    "new_string": "Turns arrows aside."}}
        if evaluate_tool(fix):
            failures.append("PT1 fired on the edit that removes the phrase")
        add = {"tool_name": "Edit", "tool_input": {"file_path": path, "old_string": "fine two",
                                                    "new_string": "fine two\nCOMING SOON"}}
        got = evaluate_tool(dict(add, tool_input=dict(add["tool_input"], new_string="fine two. Coming soon.")))
        if not got or [ln for ln, _ in got[0][2]] != [2]:
            failures.append("PT1 must report only the added phrase's line: %r" % (got,))
        if evaluate_tool(as_event(path, old)):
            failures.append("a Write that changes nothing fired")
    # the log line and the deny path: log-only ids never deny, an ENFORCE id would
    count += 5
    hits = evaluate_tool(as_event(MIG, upd("Not yet implemented.")), offline=True)
    rows = log_rows({"tool_name": "Write"}, hits, [], 1)
    if not rows or rows[0]["rule"] != "PT1" or rows[0]["mode"] != MODE or not rows[0]["sample"]:
        failures.append("log_rows did not record a log-only PT1 row")
    else:
        try:
            json.dumps(rows, ensure_ascii=True).encode("ascii")
        except UnicodeEncodeError:
            failures.append("log row is not ASCII")
    if decide({"tool_name": "Write"}, hits, []) is not None:
        failures.append("a log-only PT1 denied")
    if "PT1" in ENFORCE:
        failures.append("PT1 is in the real ENFORCE set")
    verdict = decide({"tool_name": "Write"}, hits, [], enforce=frozenset({"PT1"}))
    reason = ((verdict or {}).get("hookSpecificOutput") or {}).get("permissionDecisionReason", "")
    if "PT1" not in reason:
        failures.append("an enforced PT1 did not deny")
    # hostile: many statements, an endless comment opener, an endless quote, one huge literal, a huge file skipped
    count += 5
    # whitespace runs after a phrase's first words (the second review's repro: an unbounded `\s+` beside the
    # overlapping word classes took 8 s at 4,000 spaces); each must finish well inside the 10 s hook timeout
    shapes = []
    for lead in ("no", "when the", "once the", "not", "does nothing"):
        for fill in (" ", "\n", "\t"):
            shapes.append(lead + fill * WHITESPACE_RUN)
    shapes += ["no " * SCALE_REPEAT, "when the " * SCALE_REPEAT, ("when the" + " " * 5) * SCALE_REPEAT,
               " " * WHITESPACE_RUN + "coming soon"]
    count += len(shapes)
    for body in shapes:
        began = time.perf_counter()
        fired = judge(MIG, upd(body))
        took = time.perf_counter() - began
        if took > WHITESPACE_SECONDS:
            failures.append("PT1 took %.2f s on %r (budget %.1f s)" % (took, body[:20], WHITESPACE_SECONDS))
        if fired != body.endswith("coming soon"):
            failures.append("PT1 verdict wrong on the whitespace shape %r" % (body[:20],))
    began = time.perf_counter()
    judge(MIG, upd("fine") * SCALE_REPEAT)
    judge(MIG, "/*" * SCALE_REPEAT)
    judge(MIG, "UPDATE localization SET text = '" + "''" * SCALE_REPEAT)
    judge(MIG, "UPDATE localization SET text = '" + "word " * SCALE_REPEAT + "TODO';\n")
    judge(MIG, "'" * SCALE_REPEAT + "-- TODO\n")
    took = time.perf_counter() - began
    if took > SCALE_SECONDS:
        failures.append("hostile PT1 inputs took %.1f s (budget %.1f s)" % (took, SCALE_SECONDS))
    if not judge(MIG, "UPDATE localization SET text = '" + "word " * SCALE_REPEAT + "TODO';\n"):
        failures.append("a huge literal's phrase was missed")
    if evaluate_tool(as_event(MIG, upd("TODO") + "-- " + "x" * (TEXT_MAX_CHARS + 1) + "\n"), offline=True):
        failures.append("an over-cap file was judged")
    if judge(MIG, "UPDATE localization SET text = 'a\n" * 3):
        failures.append("an unterminated statement of plain text fired")
    if not judge(MIG, upd("TODO") * 3):
        failures.append("three repeated statements did not fire")
    return count, failures


def judge_lines(text):
    """The 1-based line numbers PT1 reports for a whole-file Write of `text`."""
    got = evaluate_tool(as_event(MIG, text), offline=True)
    return [ln + 1 for _rel, _rid, found, _w in got for ln, _ in found]
