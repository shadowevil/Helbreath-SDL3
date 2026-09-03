# wire-protocol structs, data files, and logging (sections 11-13)

_Split out of `claude_docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `claude_docs/coding_standards.md`._

## 11. Wire Protocol / Network Structs

Network-serialized structs are an **intentional exception** to member naming rules. They use Hungarian notation without `m_` prefix to mirror the original 1999 binary protocol layout â€” this is load-bearing for the wire-compatibility mandate (`design/decisions.md`): a struct that *is* a packet should read like the packet documentation in `reference/analysis/networking-protocol.md`.

```cpp
#pragma pack(push, 1)
struct player_appearance
{
	int16_t iBodyType;
	int16_t iWeaponType;
	int16_t iShieldType;
	bool bFrozen;
	// ... matches wire format byte-for-byte
};
#pragma pack(pop)
```

This convention is **only** for packed protocol structures. All other structs follow standard naming.

---

## 12. Data File Conventions

- JSON keys in files we author (manifests, `lang.json`, game data tables) use `snake_case`,
  matching the code that reads them.
- All file and directory names lowercase (repo-wide rule; see `design/decisions.md`).

---

## 13. Logging

The shared logger `hb::log` (`src/shared/util/log.h`) is the **only sanctioned output
channel** â€” and deliberately the first piece of code shared between client and server.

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
  point follows the pattern: `log::initialize("<app>")` as the first line of `main()`,
  body in `try`, `catch` calls `log::report_crash(error.what())`. `initialize` also
  installs a `std::terminate` handler that captures crashes which never reach that catch.
- Direct `std::cout` / `printf` is **highly unadvisable**; permitted only when genuinely
  necessary. Sanctioned exception: a CLI tool's *primary data output* (e.g. paktool's
  results on stdout, which exist to be piped) â€” its diagnostics still go through `log`.
- No per-frame logging in hot paths (game loop, rendering) outside `log::debug`.

---
