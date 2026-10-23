## Chat-command options are -- flags

### SQL

**Changed**

- hb_world data migration 0141 (`0141_dash_flag_command_text.sql`) rewrites 18 enUS chat-command texts for the `--` syntax: `--on|--off` for /gm, /god and /teleport, `--force`, `--modifiers`, and `--player <name>` / `--amount <n>` in the optional parameter help (text only; content hash PENDING).

### Server (login/world)

**Changed**

- Shared chat-command grammar (`chat_command_parse.{h,cpp}`): `--<name>` sets a boolean; `--on` / `--true` / `--off` / `--false` set or clear the command's only visible boolean (/gm, /god, /teleport, /spawn modifiers, /createitem and /learnspell force); `--<name> <value>` names any other parameter (`--player Bob`); the remaining plain words fill the unnamed parameters in order. Named twice or named and positional is too many arguments; a gated or unknown name and an `--on` with zero or several booleans answer bad_value. Text-rest commands (/to, /r) take no flags; the 8-word bound stays.
- `read_chat_words()` gives each typed word's role (positional, flag, flag value) and the parameter it sets; the validator and the client completion share it.
- `/gm`, `/god` and `/teleport` read their state through `has_argument`; a bare command still toggles.

**Removed**

- Positional boolean words (on/off/yes/no/true/false/1/0) and the single-dash `-force` form from HB-0732; a single-dash word is bad_value naming it, while `-5` stays a number.

### Client

**Changed**

- The chat command box walks `read_chat_words()`: a `--<name>` value completes in that parameter's dropdown, flag ghosts offer every unbound parameter plus `--on` / `--off` / `--true` / `--false` for a sole boolean, and the positional boolean ghost and single-dash completion are gone. The held-item query sends the item parameter's own index, so a value named before the item no longer gets the query refused.

### Docs

**Changed**

- CLAUDE.md states the standard (code section); the test agent brief and agent bridge playbook sect. 8 use `[--force]`.
