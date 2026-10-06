# wire-protocol structs, data files, and logging (sections 11-13)

_Split out of `.claude/docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `.claude/docs/coding_standards.md`._

## 11. Wire Protocol / Network Structs

Network-serialized structs are an **intentional exception** to member naming rules. They use Hungarian notation without `m_` prefix to mirror the original 1999 binary protocol layout — this is load-bearing for the wire-compatibility mandate (`.claude/design/decisions.md`): a struct that *is* a packet should read like the packet documentation in `working/reference/analysis/networking-protocol.md`.

```cpp
#pragma pack(push, 1)
struct player_appearance
{
	std::int16_t iBodyType;
	std::int16_t iWeaponType;
	std::int16_t iShieldType;
	bool bFrozen;
	// ... matches wire format byte-for-byte
};
#pragma pack(pop)
```

This convention is **only** for packed protocol structures. All other structs follow standard naming.

Current state (checked 2026-10-06): no `#pragma pack` struct exists in `src/`. Every packet is a plain
`snake_case` struct with `serialize()` / `deserialize()` over `payload_writer` / `payload_reader`
(`src/shared/net/protocol.h`), so the Hungarian exception is allowed but currently unused.

The 2026-09-28 type rules (sect. 8) apply here too: a fixed-size text or array field is a
`std::array<char, N>` / `std::array<T, N>`, which is layout-identical to the raw array it replaces, so
the packet's bytes do not change; `static_assert(sizeof(...))` on the struct proves it.

---

## 12. Data File Conventions

- JSON keys in files we author (manifests, `lang.json`, game data tables) use `snake_case`,
  matching the code that reads them.
- All file and directory names lowercase (repo-wide rule; see `.claude/design/decisions.md`).

### Shared label namespaces in `lang.json`

Some labels name a SHARED enum code rather than one screen's wording, and those live in one
namespace that every consumer reads - never a private copy per feature. Two keys for one word is two
places to translate and one more thing that can drift.

- **`world.faction.*`** is the faction namespace. The bare town names `world.faction.aresden` and
  `world.faction.elvine` are the canonical labels: use them for anything that has to name a side.
  The compound forms beside them (`world.faction.aresden_civilian` / `_combatant` / `_criminal`, plus
  the bare `criminal`, `traveler`, `neutral`, `enemy`) are the hover nameplate's own phrasing and are deliberately whole
  strings - do NOT recompose them from the bare names, because word order varies by language.
- Added 2026-09-04 when the chat system minted a private `chat.side.*` pair for the same two words.
  It was deleted and pointed here. Anything that needs a side's name next joins this namespace.

The test for whether a label belongs here: would a second, unrelated feature need the same word for
the same enum value? If yes it is shared; if it is this screen's phrasing, it is not.

### Placeholders in `lang.json`

Two styles are in use, and both are allowed (user ruling, 2026-10-06: "Positional placeholders are
fine - the usage should rely on the understanding of the message first"). Pick the one that keeps
the message understandable to whoever reads or translates it:

- **Positional** - `std::vformat(lang::get(id), std::make_format_args(...))` with `{}` or a format
  spec (`"{:.0f} ms"`, `"-{} pts"`). The majority style; fine when the message reads clearly with its
  values in order. `{0}` / `{1}` indices reorder them if a language needs it.
- **Named** - `lang::inject(text, "{name}", value)`. Use it when a bare `{}` would leave the
  message ambiguous (several values whose roles are not obvious, as in the item tooltips).

Never concatenate translated fragments in code; the whole message, with its placeholders, is one entry.

---

## 13. Logging

The shared logger `hb::log` (`src/shared/util/log.h`) is the **only sanctioned output
channel** — and deliberately the first piece of code shared between client and server.

- **Log everything worth logging.** All warnings and all errors MUST be logged.
- Call style mirrors `std::format`, no formatting at the call site:

```cpp
log::debug("frame time {}ms", frame_ms);
log::info("loaded {} sprites from {}", count, pak_name);
log::warning("invalid --agent-bridge-port value: {}", value);
log::error("connection lost: {}", reason);
```

- Output goes to **both** sinks: the console when one is present (short `HH:MM:SS.mmm`
  timestamp, color-coded level tag) and `<application>.log` in the working directory
  (full `YYYY-MM-DD HH:MM:SS.mmm` timestamps, truncated each run, flushed per line).
- **Crashes always produce `runtime_error.log` in the working directory.** Every entry
  point follows the pattern: `log::initialize("<app>", <component>)` as the first line of `main()`,
  body in `try`, `catch` calls `log::report_crash(error.what())`. `initialize` also
  installs a `std::terminate` handler that captures crashes which never reach that catch.
- Direct `std::cout` / `printf` is **highly unadvisable**; permitted only when genuinely
  necessary. Sanctioned exception: a CLI tool's *primary data output* (results on
  stdout, which exist to be piped) — its diagnostics still go through `log`.
- No per-frame logging in hot paths (game loop, rendering) outside `log::debug`.

---
