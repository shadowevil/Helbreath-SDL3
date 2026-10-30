# Character setup profiles (HB-0787) - design

User rulings 2026-10-29: client files, per character only; a setup holds spell slots, hotkeys, dialog layout and gear
sets; "Loss of layout at this time is not an issue" (no migration). Client-only: no server, protocol or SQL change.
Design by a read-only Opus pass, 2026-10-30; open questions in sect. 6 await the user.

## 1. Today (file:line)

- Spell slots: logistics.json `spell_slots` {"<character_id>": [id, id, id]} (client_logistics.h:36-41, .cpp:113-146),
  applied in apply_spawn (in_game_screen.cpp:386), saved by Ctrl+1..3 (in_game_screen_hotkeys.cpp:313) and the spell
  book (in_game_screen_spell_book.cpp:228). character_id from world_enter_response (protocol.h:919); 0 = not saved.
- Hotkeys: `keybindings` (keybindings.h:116-136, to_json / load_json, clash checks), machine-wide in client.json
  "hotkeys" (game_settings.cpp:130-133, 239-240), edited on the in-game Settings Hotkeys page only.
- Dialog layout: only resizable windows persist (chat_dialog), client.json game.dialog_geometry (game_settings.cpp
  168-195, dialog.cpp:1299-1317); fixed windows keep a session-only place (dialog.h:707); no open state is saved.
- Gear: send_equip / send_unequip (in_game_screen_items.cpp:329-395) pre-check sex, faction, broken, requirements;
  equip_request{guid, target_slot} / unequip_request{guid}; the result is the next inventory_update. Server
  handle_equip (world_runtime_inventory.cpp:154-314) refuses some cases silently; worn rows count against the bag, so a
  swap never needs free space; no item grants stats yet; no equip rate limit on the server.

## 2. File layout

`bin/client/data/profiles/character_<character_id>.json`, written with hb::shared::config::write_authored_json_atomic
(tab JSON). logistics.json keeps emoji usage only; client.json drops "hotkeys" (phase 1) and dialog_geometry /
chat_log_* (phase 2).

```json
{
	"version": 1,
	"character_id": 41,
	"active": "PvP",
	"setups": [
		{
			"name": "PvP",
			"spell_slots": [0, 4, 7],
			"hotkeys": {"combat_mode": "tab", "spell_slot_1": "ctrl+1"},
			"layout": {
				"windows": {"inventory": {"open": true, "x": 400, "y": 60, "width": 0, "height": 0}},
				"chat_log": {"width": 248, "height": 129}
			},
			"gear": {"saved": true, "pieces": [{"slot": 8, "guid": 1234567890123, "item_id": 55}]}
		}
	]
}
```

- Names unique (case-blind), trimmed, <= max_setup_name_length (24); <= max_setups (8); always at least one.
- version: lower upgrades in code; higher is read but never overwritten this session (one warning); missing = one
  default setup. Type-checked, clamped loader; a corrupt file moves to .bad. character_id 0 = memory only.

## 3. Setups and switching

- New `character_profile.h/.cpp`, a profile_store owned by in_game_screen, created in apply_spawn.
- Spell slots, hotkeys and layout save live into the active setup; the gear set is explicit ("Save current gear").
- Save as (copies, incl. gear captured now), rename, delete (refused for the last, Yes/No confirm).
- Switch applies at once: slots, hotkeys (release_all_keys, cancel a capture), layout (allowlist: inventory,
  character_sheet, spell_book, skills, chat incl. size, minimap position), gear swap; one status-feed line.
- Login applies slots, hotkeys and layout; gear is never re-equipped (the server holds it). Leaving the world resets
  hotkeys to defaults.
- dialog_manager gains a placement sink (std::function) instead of writing ctx.game.dialog_geometries, persists fixed
  windows too, and seed_placement() restores them.

## 4. Gear-set swap

- in_game_screen_gear_sets.cpp: one request in flight; each step re-plans from m_owned_items, skips missing guids,
  runs the send_equip pre-checks plus the unique wear limit, sends equip_request (ring slot 10/11, else 0); the next
  inventory_update ends the step, a named ~1.5 s timeout covers silent refusals.
- Order: two-hand / bow / full_body, armour, hands, rings, then unequips of slots the set leaves empty (Q1).
- Each piece tried once (<= ~13 requests); abort on death, disconnect, leaving; ~1 s client cooldown; one summary line,
  the first failure through the existing notice codes.
- Guid-only matching (Q4): every set piece was worn, so a swap never soulbinds a new copy.
- A server equip / unequip flood guard is a separate server ticket, not needed to ship.

## 5. UI

- A Profiles category in the in-game Settings window (settings_catalog.cpp:856, before Debug): row_list of setups with
  draw_chip on the active one; label_value_row slots; draw_item_slot gear wells; footer buttons Use / Save As / Rename /
  Delete / Save Gear; yes_no_dialog; status_feed lines.
- Kit gap: a text-entry popup (message + one text_box + OK / Cancel, the quantity_dialog pattern), built as a kit piece
  from its first use, with its catalogue row.
- input_action::cycle_setup, unbound by default. No HUD control (baked art).
- DEF_CLAUDE_TESTING agent widgets on the page; every string in lang.json in the same change.

## 5a. User answers (2026-10-30)

- "Hotkeys remain application specific, not profile specific.": hotkeys stay machine-wide in client.json; a setup
  holds no hotkeys (sect. 2-3 and phase 1 change accordingly).
- Q2 and Q4: no preference (the recommended answers stand).
- Gear sets DROPPED ("Yes, drop gear sets"; they were the PM's suggestion, not a user ask). A setup holds spell slots
  and dialog layout only. Sect. 4, the gear parts of sect. 2-3 and 5, Q1, Q2, Q4 and phase 3 are void.
- Remaining build: phase 1 = the store, file, versioning, Profiles page, text-prompt kit piece and spell slots (moved
  out of logistics.json); phase 2 = dialog layout. cycle_setup stays an application-wide hotkey.

- Phase 1 trimmed (user, 2026-10-30): the file is named by the CHARACTER NAME ("This could be the actual characters
  name for the filing since it's client side"), e.g. profiles/<name>.json, made filesystem-safe; the Profiles page is
  deferred ("Profile is mostly invisible"); no cycle hotkey ("Not needed"); so no text-prompt kit piece either.
- User 2026-10-30: "Profiles are silent background stuff - nothing a player needs to see." No player-facing UI, message
  or user-changelog line for profiles; phase 2 (dialog layout) saves and restores silently too.
  Phase 1 = the per-character profile store, its file and versioning, and spell slots moved into it out of
  logistics.json. One setup per character until setups get a UI.
- logistics.json is renamed favorite_emoji.json (user, 2026-10-30: "that client side logistics file can be renamed to
  favorite_emoji.json"); it holds emoji use only.

## 6. Open questions (recommended answer first)

1. A set leaves a slot empty: take off what is worn there (recommended) or leave it?
2. Switching also swaps gear (recommended), or gear on its own button / hotkey?
3. A character with no profile starts with default hotkeys (recommended) or the old machine-wide client.json table?
4. A set's item is gone: report it missing (recommended) or equip another copy of the same item?

## 7. Phases (each shippable, each reviewed)

1. Spell slots + hotkeys: the store, file, versioning, Profiles page, text-prompt kit piece, cycle_setup.
2. Dialog layout: placement sink, fixed windows persisted, open state, chat log size.
3. Gear sets: capture, swap engine, failure reporting, cooldown, gear wells, switch triggers the swap.
4. (optional, server ticket) equip / unequip flood guard.
