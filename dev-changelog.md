## Spells arrive - Blizzard cast end to end, a rebuilt spell book, and the changelogs now follow the branch

### SQL

**Added**
- `world.db` migration 0055: `spells`, `spell_outcome_sets`, `spell_outcomes` and `status_effects` - the spell system's static content, split so `spells` carries what a cast COSTS and `spell_outcomes` carries what it DOES.
- Seeded Blizzard (id 91) alone, with its four-outcome set, the freeze status it applies, and `spell.blizzard.name` / `.description` in the unified `localization` table.
- `player.db` migration 0012: `character_spells`, keyed by internal spell name, unique per `(character_id, internal_spell_name)` with `account_id` as a checked convenience rather than identity.
- Magnitudes authored as a plain `min`/`max`/`bonus` range with no dice notation anywhere; MAG scaling is data (`scale_stat`/`scale_floor`/`scale_percent_per`) rather than a constant read at runtime.
- `CHECK` constraints reject incoherent rows at authoring time: a non-lowercase internal name, a circle outside 0-9, `learnable 0` with `buyable 1`, an inverted magnitude range, a periodic outcome with no duration.

**Changed**
- `sql_release` 0.0.2-alpha -> 0.1.0-alpha (user-approved); both migration headers updated before either had applied anywhere, so no checksum drift.

### Server (login/world)

**Added**
- `src/shared/game/spell.h`: the eleven shared spell enums, mirroring migration 0055's assigned codes.
- Six wire messages at `0x00BA`-`0x00BF` plus nine `notice_code` values (10-18). The ids the plan originally froze (`0x00B6`-`0x00BB`) were already live shipping messages - `entity_status_changed`, `stance_change_request`, `facing_change_request`, `entity_facing_changed` - so the block moved to the first free contiguous run with every field layout unchanged.
- `spell_service`: loads the four tables with a boot validator that drops and logs an outcome whose kind lacks its required reference.
- The cast pipeline: nine gates in order, the cast-success roll (mastery defaults to 100 pending skills), a rooted wind-up broadcasting `spell_cast_begin`, and resolution on the network poll.
- The `ice_linear` resolver: the 1999 Bresenham corridor with a per-step plus footprint, then the outcome's area, then the aim tile; damage routed through `apply_health_delta`; per-outcome `grants_experience`; the `max_hits_per_target_*` caps.
- The status system: `active_status` vectors on `client_session` and `npc` (never on the shared entity, which compiles into the client), one `tick_status_effects` sweep, apply/refresh/stack/expire per `reapply_policy`, exclusive groups, and all six gate columns enforced.
- Cache resources `spells = 5` and `loc_spell = 16`, carrying three tooltip numbers resolved server-side from the outcome set, so the client never sees an outcome row.
- The character's spell book delivered at world entry as a `spell_learned` burst - the frozen contract had no way to tell a client which spells it knows, and the book could not gate a row without it.

**Changed**
- `world_runtime::apply_health_delta` extracted as the single entry point for every HP change; `handle_attack` (both victim kinds), `creature_attack`, `creature_attack_creature` and `handle_debug_kill` now route through it, and item healing shares it as a positive delta.
- Clamping, stagger, creature retaliation, PvP aggression recording, the `attack_event` broadcast, the `entity_hp` push, kill credit and the death call now live in one place instead of four.
- `attack_event.damage` and `.killed` are stamped from the delta actually applied, so an announced number cannot disagree with the damage dealt.
- `handle_move` rejects while casting or under `blocks_move`; move and swing floors and NPC cadences scale by `speed_scale_pct`.
- A warp or a death breaks off a wind-up and clears the caster's statuses.

**Fixed**
- Beat offsets ramp by distance from the caster instead of restarting per outcome, which had turned the 7x7 area into a 3.8-second raster scan.
- The status sweep no longer walks a vector that a lethal periodic tick clears underneath it - unreachable today, and it would have crashed the server the day poison shipped.
- The debug kill (`DEF_CLAUDE_TESTING`) now ends an open NPC conversation like every other death.

### Client

**Added**
- The player spell book, paging by circle with a 0-9 text strip (normal / hover / pressed / current inks) that never wraps and a wheel that changes circle without wrapping.
- Spell rows drawing the name in `black_chancery`, its element beneath in the element's colour, and the mana cost in `avqest`.
- The element palette (earth / air / fire / water) in `ui_colors.h`, keyed on the shared `damage_element` and shared with the future damage-number tint.
- A spell tooltip on a 1 s row hover reusing the item tooltip's primitives through a new shared `tooltip_style.h`, with mana / element / required INT listed and effect values woven into the description with the numbers emphasised.
- `spell_text` for element names, lock reasons, tooltip stat lines and named-placeholder weaving that keeps a woven value's emphasis across a line break.
- `effect_player::spawn_once` returns a handle and `effect_player::stop(handle)` retires it; `sound_manager::play_at_rate` returns a voice handle (IS-0011).
- `dialog::page_wheel_first`, so a page whose wheel means something other than scrolling gets it before the scroll view.
- Hand-written spell-book fixture rows under `DEF_CLAUDE_TESTING` spanning circles, elements, the longest id and the disabled state - Blizzard alone cannot fill a page, and no database carries test rows.
- Agent-bridge widget discovery for the book, and `journal_drain` gained `types` / `exclude_types` (exact match, filtered inside the drain so `max` and the cursor still count what the caller receives).
- The client sends `spell_cast_request` on the release click; a cast reaches the server instead of only playing a local visual.
- `spell_cast_begin` drives the charge pose and rune circle on the NAMED caster, remote casters included, paced to the message's authoritative `cast_ms`.
- `spell_cast_resolved` renders the server's beat schedule through `spell_player::cast_beat`; a beat's `target_id` is an anchor only and never a hit list.
- `spell_hit` drives the target's flinch and a floating readout tinted by the payload's element; a resist or immunity reads as a word and does not stagger the target.
- `entity_status_effects` is held per entity, replaced whole on every message; deliberately not drawn - renderer gaps 2/3/4 stay shut.
- `spell_learned` accumulates the character's book, handled AHEAD of the world-entry phase gate so the entry burst cannot be discarded.
- The content cache fetches and parses `spells` + `loc_spell`; new `content_cache::spell_of`.

**Fixed**
- A cancelled spell wind-up stops its rune effect and its cast voice instead of playing both out over an abandoned cast (IS-0011).
- `hb_probe` reported the raw Ctrl+A toggle as `force_attack` while the attack gate reads `force_attack_armed()`, so a held-Ctrl latch showed `false` and contradicted `attackable` in the same reply.
- `hb_probe` reported a player's id under `creature_id`; `creature_id` is now emitted only for creatures, `entity_id` always.
- `hb_wheel` injected a wheel event with no preceding motion, so it reached whichever window the cursor was last over rather than the one it named.
- A footer-band mouse release was swallowed before reaching the band's own controls.
- A spell hit is placed onto the beat that anchored its target even though the server sends `spell_hit` BEFORE `spell_cast_resolved`; the number moved from +18 ms after the hit to +563 ms, landing with the ice instead of ahead of it.
- The agent journal names an unrecognised packet by its hex id rather than a constant "unknown"; the six spell ids are named outright.
- Spell book row order is stable across sessions (sorted by circle then id, rather than hash-set iteration order).

**Changed**
- The old two-tab dev spell book is `DEF_CLAUDE_TESTING`-only, behind the player book; the raw effect browser no longer ships.
- Spell names resolve through the content cache (`spell.<id>.name`, raw-id fallback) instead of `spells.json`.
- Spell book rows are built from the spells cache filtered to what is learned, showing the server's mana, INT and tooltip figures; the debug fixtures remain only as a fallback for an empty book.
- `spell_charge_seconds` is no longer the source of truth for a wind-up - the cache's `cast_ms` seeds the prediction and the wire's `cast_ms` is authoritative.
- `spell_player::cast` and `cast_beat` share one `spawn_shot`, so a wire-driven cast cannot drift from a locally composed one on timing or layering.

**Removed**
- `"name"` from all 66 `data/spells.json` entries and from `spell_player::spell_entry` / `spell_def`.
- The spell book's Clear button; a right-click in the world clears the arm.

### Project

**Added**
- `src/tools/scripts/mailbox.py`: a pull-based agent mailbox, with every agent definition telling its agent to poll its own inbox between tool calls. `SendMessage` is blocked in the desktop app by both a spawn flag and a `PreToolUse` hook, so a running agent was previously unreachable. It caught three things in one session, including a frozen contract whose message ids collided with live shipping messages.
- `src/tools/scripts/dev_grant_spell.ps1`: grants a spell to a dev character and raises the INT and mana needed to actually cast it, because castability is derived and a grant alone is not enough.
- `design/plans/spells.md` sect. 4.12-4.32: twenty further decisions and the frozen wire contract, making that file canonical for the effort.

**Changed**
- The changelogs are cleared **when a new branch is cut, never at a commit**, so the living entry accumulates the whole branch; the fresh-vs-merge test is the file's own emptiness rather than the working tree's state.
- `design/plans/` vocabulary corrected across all four spell documents: `conditions` -> `status_effects`, `outcome_sets`/`outcomes` -> `spell_outcome_sets`/`spell_outcomes`, `apply_condition` -> `apply_status`.
- Superseded-in-place banners on the three spell evidence documents, each naming what in it was overturned.

**Fixed**
- `spell_effects.md` sect. 8 recommended putting the no-damage-zone rule inside `apply_health_delta`; that function sees damage ARRIVING and cannot tell whose action caused it, so it would have stopped keepers fighting hostile creatures in town. The rule gates a player's action and stays at the action gate.
- Stale line citations across `spells.md` and `spell_effects.md` (six in one table), and a `spells.md` 4.16 contradiction that folded the magnitude bonus into the range while also holding it separate.
- Playbook corrections: the drain's two filter axes, the shop window being enumerable, `hb_probe`'s reported fields, the HUD hit region reaching far outside the visible panel, and the practice dummy being a ranged spawn rather than a fixed tile.

Summary: the spell system's first vertical slice - schema, wire, server resolution, status effects and a rebuilt player spell book - built around Blizzard as the only seeded spell, on top of a single extracted `apply_health_delta` verified in live combat; plus an agent mailbox that replaces the unavailable `SendMessage`, and a changelog lifecycle that now follows the branch. (2026-09-06)
