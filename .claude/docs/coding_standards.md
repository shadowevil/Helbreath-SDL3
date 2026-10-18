# helbreath remake — coding standards

**Convention: `snake_case` throughout**, matching the C++ standard library. All identifiers — types, functions, variables, constants, enum values — use `snake_case`. The only exceptions are template parameters (`T`, `U`), macros (`SCREAMING_CASE`), and wire-protocol structs (§11).

These standards apply to **all code in this repository**. This is a ground-up remake: there is no legacy code to grandfather in. The 1999 source under `working/reference/original/` is read-only reference material — it is never edited, restyled, or compiled, so no rule here applies to it. When porting logic *out* of `working/reference/original/`, the ported code is new code and follows these standards fully (Hungarian prefixes dropped, `DEF_` macros become named `constexpr`, magic numbers get names).

Companion docs: `.claude/design/decisions.md` (the decisions index) - the naming rules here implement its
lowercase-filenames and no-magic-numbers rules, which live in `.claude/design/decisions/hard-rules.md`.

---

**This file is the INDEX plus the quick reference.** The rules were split into
`.claude/docs/coding_standards/` so one lookup costs one section instead of all fifteen. **Section
numbers are unchanged** - a citation like `coding_standards.md sect. 14` resolves to the file below
that carries that number. The quick-reference table at the bottom answers most questions with no
further reading.

- **sections 1-3: formatting and naming** - ASCII-only source, tabs, Allman braces, and the full
  naming convention (types, interfaces, methods, members, struct data, params, constants, enums,
  namespaces, files, globals). Read before writing new code, and when naming anything.
  -> [`coding_standards/formatting-and-naming.md`](coding_standards/formatting-and-naming.md)
- **sections 4-10: structure** - header files, `unique_ptr`-only ownership and non-owning access,
  error handling (exceptions for fatal, `bool` for recoverable), comments, modern C++ use/avoid,
  control flow, and class declaration order / singletons / virtual destructors. Read when adding a
  type or deciding how something is owned.
  -> [`coding_standards/code-structure.md`](coding_standards/code-structure.md)
- **sections 11-13: wire, data files, logging** - the packed-struct Hungarian exception (the ONLY
  place it is allowed), JSON key conventions, and the `hb::log` spec. Read before touching a packet
  struct, an authored JSON file, or any output path.
  -> [`coding_standards/wire-data-logging.md`](coding_standards/wire-data-logging.md)
- **section 14: reuse & the UI kit** - the shared `content_box` draw helpers, shared colors and
  fonts, measure-once layout, and what to do when a helper is missing. The index holds the rules and the kit
  catalogue; `coding_standards/ui-kit/` holds one entry per piece (API, example, gotchas) and `adding-an-entry.md`.
  **Carries three binding user
  rules**: resize art ON THE ASSET not in code, slice art is baked not sliced client-side, and a
  derived bake MUST report its cost. Read before writing any UI draw code or any runtime bake.
  -> [`coding_standards/ui-kit.md`](coding_standards/ui-kit.md)
- **section 15: window-resolution UI layout** - position against `renderer::ui_width()` and never a
  hardcoded 640, full-window overlays draw in output space, world-anchored overlays scale x by
  `ui_width/640`, scale sliders are literal multipliers. Read before positioning anything
  screen-anchored. -> [`coding_standards/window-resolution-ui.md`](coding_standards/window-resolution-ui.md)
- **section 16: Visual Studio filters** - every project is filtered, only the entry point stays at
  the root, and the top-level filters are `helbreath`, `engine`, `window`, `application`. Read before
  adding a file to a project. -> [`coding_standards/project-organization.md`](coding_standards/project-organization.md)

**Enforcement.** The 2026-09-28 rules are checked by a log-only Claude Code hook on every
Write/Edit (`.claude/hooks/`, wired in `.claude/settings.json`); `.claude/hooks/RULES.md` maps each
rule to its hook id (C1n ... C21), or says why it needs a build-time checker instead. Hits land in
`build/hooks/hits.jsonl`. Nothing blocks until the user moves an id into `ENFORCE`.

## Quick Reference

| Element | Convention | Example |
|---------|-----------|---------|
| Encoding | ASCII only | no unicode in code/comments/literals |
| Indentation | Tabs | `\t` |
| Braces | Allman house style; placement not a rule | `{\n\t...\n}` |
| Control bodies | True path on its own line, never after the condition | `if (x)\n\treturn;` |
| Classes/Structs | `snake_case` | `weather_manager` |
| Interfaces | `snake_case` (no prefix) | `renderer`, `game_screen` |
| Methods | `snake_case` | `get_map_index()` |
| Members | `m_` + `snake_case` | `m_position_x` |
| Struct data | `snake_case` (no `m_`) | `x`, `color`, `step` |
| Params/Locals | `snake_case` | `target_id` |
| Constants | `constexpr snake_case` | `constexpr int max_slots = 50;` |
| Enums | Namespace + `snake_case` | `attack_type::normal` |
| Enum (type-safe) | `enum class snake_case` | `screen_type::login` |
| Namespaces | `hb::<scope>::snake_case` | `hb::client::combat` |
| Files | lowercase `snake_case` | `screen_login.cpp` |
| Header guards | `#pragma once` | universal |
| Namespace bodies | indented one tab | indentation means scope (§2) |
| Includes | top of file, `#pragma once` first | never mid-file (§4) |
| Types and state | in the header, in namespace + class | not private to a `.cpp` (§4) |
| Families of classes | one aggregate parent header | `dialogs.h` includes every dialog (§4) |
| Constant placement | class-only -> `private static constexpr` in its header; shared -> top of the owning header | never scattered (§3) |
| Comments | `//` only, short | a line or two; no paragraphs in code (§7) |
| Indentation depth | one tab per scope | never double-indent (§2) |
| `using namespace` | never in headers; in a `.cpp` only inside the function | slim to none (§4) |
| Header grouping | methods and members grouped by use | blank line between groups (§4, §10) |
| Variables | initialized at declaration; unused ones deleted | `int count = 0;` (§3) |
| Text | `std::string` / `std::string_view` | no `char*`, no `char[N]` (§8) |
| Arrays | `std::array` / `std::vector` / maps | no raw `[]` (§8) |
| Integers with a size | `std::int16_t`, `std::uint32_t`... | no `short`/`long`; `DWORD` only in Win32 code (§8) |
| Structs | always named | no anonymous C-style structs (§8) |
| Anonymous namespaces | very sparingly | needs a reason (§8) |
| Lambdas | a second copy becomes a named function | (§8) |
| Switches | a case calls a named function; switch on an enum | no large case bodies (§9) |
| Pass-through functions | avoid | `const` getters excepted (§10) |
| VS filters | `helbreath` / `engine` / `window` / `application` | only `main.cpp` unfiltered (§16) |
| Strings | one owner: server via cache, client via localization | never duplicated across both (CLAUDE.md) |
| Null | `nullptr` | never `NULL` or `0` |
| Ownership | `std::unique_ptr` | `std::make_unique<T>()` |
| Non-owning | Reference or raw ptr | `entity&` or `entity*` |
| Errors (fatal) | Exceptions | `throw std::runtime_error(...)` |
| Errors (recoverable) | `bool` return | `bool load_map(...)` |
| Output | `hb::log` only | `log::info("x {}", y)` - never raw `std::cout` (CLI data output excepted) |
| Crashes | `runtime_error.log` | `log::initialize` first in `main`, `report_crash` in catch |
| JSON keys | `snake_case` | `"pivot_x": 3` |
| UI draw | shared kit helpers | `draw_kit_button`, colors from `ui_colors.h`, fonts from `screen_context` |
| Reuse | no copy-paste boilerplate | 4th copy of a draw -> extract a shared helper (§14) |
