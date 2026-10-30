## Progress feedback: level gold, experience readouts, the traveler cap, the mail envelope

Contract: `.claude/design/plans/progress_feedback_contract.md`. Profiles design (HB-0787, not built yet): `.claude/design/plans/character_profiles.md`.

### Server

**Added**
- HB-0788: level gold sends notice 70 `level_gold_paid` (once per pay, the total). A full bag sends the gold by system mail, written in the SAME atomic unit as the level, experience and stats rows (`attach_system_gold_letter`; `deliver_system_mail` takes a caller's `write_unit*` for exactly one letter), with notice 71 `level_gold_mailed`; replaces the ground drop. `fit_system_text` shared by both mail paths.
- HB-0790: notice 72 `traveler_level_cap` (value cap + 1) when a traveler's bank first fills at the cap, and when a grant is dropped there, throttled per session by the live `experience.traveler_cap_notice_seconds` (default 60, 0 = every grant).
- HB-0789: `entity_experience` appends u32 `experience_gained` (what entered the bank, after hooks, less any cap drop; 0 for non-gain sends), `remaining()`-guarded.
- Self-tests: notices 70 / 71 / 72 and their amounts, one unit holding the character update and the letter insert, the refused unit, the throttle, `experience_gained`, the old-size wire message; 3509/3509 pass.

### Client

**Added**
- HB-0788 / HB-0790: notices 70-72 go to the status feed (`world.notice.level_gold_paid`, `_mailed`, `traveler_level_cap`); 70 / 71 play the item-obtained sound. Notices that arrive during world entry are held (at most 8) and replayed once the screen is live.
- HB-0789: progress readouts. Experience floats "+N XP" (`world.readout.experience`) in the right column in `experience_number` pink, merged within 0.5 s; HP / MP / SP gains float in the left column (green `heal_number`, blue `mana_number`, yellow `stamina_number`), merged within 1 s, never on spend, while dead, or before the max is known. The HP gain left the centre column. A readout keeps its spawn-time style (`style_amount`), so a merge never changes its size; `readout_pool` and `spawn_progress_readout` extend the existing readout system.
- HB-0793: `mail_widget` draws the baked envelope (`general.hba` `sprites/mail_widget/00`, 100x61 for the 1440p 150% UI maximum; Bicubic + unsharp mask, alpha threshold 128) beside the minimap while `mail_book::unread()` > 0, with a 2.5 s raised-cosine additive pulse; hides with the minimap; bridge widget `mail`. A press on it is consumed (`dialog::inert_hit_rect()`, new; empty by default), so it never walks, attacks or drags the minimap; the pulse restarts dim when the first unread letter arrives.

- HB-0787 phase 1: `character_profile` (new), a per-character file `data/profiles/<name>.json`. The stem is case-folded, with reserved characters and device names replaced and an FNV-1a hash suffix whenever the name changed. It is versioned (`version` 1), written atomically as tab JSON. A missing, non-integer or corrupt version moves the file aside to `.bad` / `.bad1` / ..., never over an earlier copy. A newer-version file is read and never overwritten. Character id 0, an empty name or a missing data folder (warned) keeps it in memory only. Spell slots (Ctrl+1..3, spell book) live there and load at each world entry.

**Changed**
- HB-0787: `logistics.json` is renamed `favorite_emoji.json` and holds emoji use only; old spell slots are not migrated. `client_logistics` writes through `write_authored_json_atomic` and shares `move_aside_as_bad`. `deploy_assets.py` keeps `favorite_emoji.json` as runtime data.

**Removed**
- HB-0793: the HB-0605 HUD mail envelope above the action bar (draw, tooltip, hit tests, `hud.mail` bridge widget, state, constants), `mail_icons::draw_glow`, and the lang keys `mail.hud.unread_one` / `mail.hud.unread`. The arrival status-feed notice stays; the `player_unread` art stays (the mailbox uses it).
