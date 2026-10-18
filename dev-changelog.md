## Socials: a resizable chat window with saved history, private messages, friends and ignore lists, mail, a regrouped Settings window, and trees that sway in the wind

### SQL

**Added**
- `item_effects` 67 `magic_damage_bonus_5` (kind 3, on_cast, +5%) beside rows 9 (+10) and 10 (+15) (world data 0095, HB-0615).
- New schema kind `logistics` (schema `hb_logistics`, `schema_kind_count` 4, `src/schema/models/logistics_model.cpp`) with table `chat_messages`: `id`, `sent_at` (integer Unix seconds), `from_account`, `from_character`, nullable `to_account` / `to_character`, `channel` 0-2 and `message` up to 384 bytes, with checks tying `to_*` to channel 2 and indexes on `sent_at` and `(from_character, sent_at)` (HB-0562).
- `hb_world.chat_commands` id 6 `/to` (social, role 0, parameter `player_name`) with its lang keys (world data 0097, HB-0562).
- `hb_player.character_friends` and `character_ignores` (`character_id`, `other_character_id`, `added_at` written by the server; PK on the pair, FKs to `characters` ON DELETE CASCADE, a not-self check, an index on `other_character_id`), placed before `character_masteries` (HB-0563).
- `characters.level_visibility` and `map_visibility` (NOT NULL DEFAULT 1, check 0..2: hidden / people I have added / anyone) after `engagement_changed_at`; model diff only, no migration (HB-0563).
- `hb_player.mail_letters` (HB-0605): one row per letter with recipient, sender kind (0 player, 1 GM, 2 system) / character / name snapshot, subject (256 B), body (2048 B), gold, `sent_at`, nullable `expires_at` (NULL = never) and read / returned flags, indexed on (recipient_character_id, sent_at), (expires_at) and sender_character_id.
- `player_items.mail_letter_id`, nullable and indexed, keyed to `mail_letters(id)` ON DELETE CASCADE, with a check that it is set exactly when `location = 3` (mail), and `location` now checked to 0-3; model diff only, no migration.
- The facade's `less_than` range filter on `select_rows` / `for_each_row`, built on Schemata's `where::lt`, with facade self-test coverage (HB-0605).

**Changed**
- The Advanced Magic Wands (97, 112, 113) carry magic damage +5 / +10 / +15% in `effect_id2` beside their mana save, so the equip tooltip lists it and spells get it (0095).
- The Dark Mage Magic Wand (98) has mana save 20 and +10% spell damage, and the Dark Mage Master Wand (99) mana save 30 and +20% through the new `item_effects` 68 `magic_damage_bonus_20`; rows 49 `mana_save_28` and 50 `mana_save_34` are now unused (world data 0096, HB-0616).
- The world server ensures `hb_logistics` after gamedata and the login server waits for it; `database_config`, `connection` and the verify scripts carry the fourth schema (HB-0562).
- Verify schema tags are 1-7 characters (`selftst`, `snaptst`, `snaporp`), so the longest name, `_logistics`, stays within the 43-character limit (HB-0562).

### Server (login/world)

**Added**
- Private messages: `whisper_send_request`, `whisper_message`, `whisper_undelivered`, `whisper_presence_query` and `whisper_presence` (0x020A-0x020E), plus `chat_channel::whisper = 2` (HB-0562).
- `handle_whisper` uses chat's text gates and token bucket, lets dead players whisper, answers to_self and not_online, and decides no_such_character with one indexed `hb_player.characters` read done off the tick.
- An ignored whisper sender is answered through the same offline read as a truly offline name, so the answer and its timing match, and presence shows them offline (HB-0563 replaced the `is_ignoring` stub).
- A presence query with its own rate bucket (burst 4, one per 5 s), up to 32 names, which does not end arrival grace.
- The `/to` command (id 6, `cmd_to`) is registered as a server-side no-op because the client enters the whisper channel itself.
- The session carries `accounts.name`, read by the existing preload accounts select.
- Friend and ignore lists (HB-0563): `social_list` / `social_add_request` / `social_remove_request` / `social_result` / `friend_presence` / `social_visibility_set` (0x020F-0x0214), 50 each, friends one-sided and same-faction only, travelers without a friends list.
- Adding by name is one indexed `characters` lookup on the persistence worker for an offline target or one who ignores the adder (so ignoring never shows in the timing); adds persist as atomic write units to `hb_player.character_friends` / `character_ignores` that remove the entry again if the database refuses the insert, removes as single-statement units.
- Per-field presence visibility (level, map: hidden / added / anyone, default added) loaded from `characters.level_visibility` / `map_visibility` and enforced per viewer; a withheld field is never sent.
- `friend_presence` pushes a per-viewer bundle once per sim tick holding only changed friends (enter, leave, map, level, list, ignore or visibility change).
- Adds, removes and visibility changes share a rate bucket (burst 5, one per second); visibility changes it drops earn the owner one `social_list` at the next sim tick, however many were dropped, so the client snaps back to the stored value.
- Mail (HB-0605): `mail_inbox_request` / `mail_inbox` / `mail_open_request` / `mail_letter` / `mail_take_request` / `mail_delete_request` / `mail_send_request` / `mail_result` / `mail_unread` (0x0215-0x021D), `mail_reason` 0-18 and `item_location::mail = 3`, with strict readers; every request needs an open mailbox in range, rate-limited (sends 3 per 10 s, others 10 per 0.5 s).
- The inbox loads at world entry and `mail_unread` is pushed at entry and on every change; online recipients get a letter in memory and the database at once, offline ones in the database only.
- A send charges 100 gold postage taxed to the sender's own town and moves the attached gold and items in one atomic unit, answered ok only once it lands; a refused send answers try_again and returns items to free bag cells, refunding exactly even when the sender has logged out.
- Sends obey own-faction reach, travelers, ignore (`cannot_receive`), the 30 player-letter cap (in-flight letters counted), bound items through `item_may_leave` with the same-account exception, and the 64 / 512 visible-character, 32 line-break text caps.
- Taking an attachment beside a held stack tops it up to `max_stack` and leaves the remainder in the letter (one bag stack per item id, HB-0376), answers `stack_full` (19) when that stack is already full, and answers try_again to a second take of a row already in flight.
- Taking an attachment checks bag capacity and merges or moves the item row through guarded writes (guid, letter and location 3, `must_match`) that refuse their whole unit when they match nothing; a refused take gives back exactly what it gained, in memory and in the database, including for a holder who logged out.
- Deleting a letter that still holds attachments returns it to its sender; system, GM and returned letters need their attachments taken first.
- An expiry sweep every 60 s, off the tick, reads due letters through the range filter, returns them to their sender (or lets the holder keep them when the sender is gone) and skips letters with a newer write or a take in flight until the next interval.
- GM mail from a session in GM mode reaches anyone, costs no postage and never expires; `send_system_mail` lets the server mail a character itself (for HB-0536), splitting gold at one purse's cap per letter and reporting once whether every letter landed.
- `write_op::must_match`: a guarded update or remove that matches no row refuses its atomic unit (replays after an unknown commit exempt), in the MySQL and test backends.
- World self-test `self_test_mail` and a persistence worker check for `must_match`.
- World self-test `self_test_social` (41 checks): wire, add refusals, caps, remove, lookup completion (`try_again`, `no_such_character`, `other_faction`, duplicate and full-list completions), visibility per field, presence push, ignore filtering.

**Changed**
- Every delivered say, faction and whisper line is logged to `hb_logistics.chat_messages`, queued and sent to the writer as one multi-row insert every 5 s, at 256 rows, or at shutdown; refused lines are not logged and `reject_chat` only sends `chat_rejected`.
- A refused write to the logistics schema logs its text values as `<redacted>`, so chat content never reaches the world log.
- Ignoring filters chat on the server: say, faction (bubbles included) and whispers from an ignored sender never reach the ignorer unless the sender is in GM mode as they speak (`ignore_blocks_chat`), and `whisper_presence` / `friend_presence` always show the ignorer as offline.
- The world preload reads the friend and ignore lists (names resolved by one primary-key read per row until Schemata requirement R48 offers a join or IN list) and the two visibility columns with the character.
- The social messages refuse trailing bytes and an unknown kind or operation, and `friend_presence` refuses an empty push; `social_result` passes its reason unchecked so a client can fall back on a newer one.
- `world_runtime_self_test.cpp` builds with `/bigobj` after passing the COFF section limit.
- Known gap: the 7-day `chat_messages` purge logs one warning at boot and deletes nothing until the database layer offers a ranged, limited delete (Schemata requirement R47).

**Removed**
- The JSONL day-file chat log (`src/server/chat_log.*`), its gzip roll, the `chat_log.*` config keys and the log-only `chat_reject_reason` vocabulary.

### Client

**Fixed**
- At a large UI scale, tall dialogs (shop, character sheet, spell book, skills, mailbox) shrink to fit above the action bar so their tabs, footer and buttons stay reachable; their lists and pages scroll the rest (HB-0626).
- The in-game Settings Sound volume rows show hint markers through the shared painter, a heading that follows unsectioned rows gets its gap (`section_band_walk`), and in test builds the in-game Settings window is wide enough for the Debug page (HB-0619).
- The emoji picker's no-match line has its lang entry `chat.emoji.none_match` ("No emoji match"); a sweep of every lang key the client uses found no other missing entry (HB-0620).
- At a UI scale above 1.0 a window with title art keeps that art on screen and the corrected position is saved (`dialog_manager::keep_title_on_screen`; the shop plaque was cut off at 150%).
- Windows behind the one under the cursor drop their hover every frame (`clear_covered_hovers`), and shop card / Buy Back tooltips follow a wheel scroll or re-list and clear during an item drag (`shop_dialog::refresh_hover`).
- The HUD stamina and hunger tooltips draw above dialogs through the kit `draw_hint_tooltip`, and hide while a modal, window drag, item drag or held action-bar press is active (HB-0560).
- A held shop Buy is cancelled when the stock, sold list or filter is rebuilt; the shop cancels its card, footer and search presses when a modal opens (HB-0620).
- The skills dialog no longer keeps a `font_cache::at()` reference across frames; the settings label width cache hits and its Preview buttons rebuild on a category switch (HB-0620).
- Shop card names are no longer re-measured letter by letter every frame, and every measure-once cache re-measures after a font re-bake (HB-0620).
- Emoji picks outside chat no longer suppress a later chat count, picks are forgotten when the input closes unsent, and only lines that actually went out count (HB-0620).
- A `/` line entered in one piece (paste or the bridge's `hb_set_text`) enters command mode on submit, so refusals such as `/to` with only a name allowed show their hint under the overlay and chat dialog inputs instead of being dropped silently (`chat_overlay.cpp`, HB-0563 retest).
- The letter body (`ui_text_area`) no longer scrolls before it has a size. Caret-follow scrolling and the scroll range end on whole rows, and a resize keeps the caret in view. A mouse press or drag never re-snaps a wheel stop. Rows outside the field are not drawn, so neither the placeholder nor text is cut by or drawn over the top border. Formatted runs start where the previous run ended, so there is no extra gap before a bold word (HB-0605).
- The command hint strip under the overlay input and the chat dialog input wraps to its width and grows to fit instead of clipping a long hint (`ui_command_palette`); when it does not fit it is clipped to the room, always keeping its first line, and the overlay's palette and emoji list stop at the window bottom.
- Advanced Magic Wands no longer show their mana save twice: `item_text::display_name` returns the authored name alone, without the derived " MS.<n>" suffix, and takes `(content, internal_name)` only; `in_game_screen::item_display_name` is removed (HB-0615).
- A failed chat history append is cut back to the earlier file size, the unwritten queue is capped at 3000 lines, and a character switch discards the previous character's unwritten lines instead of writing them into the new file (HB-0614).
- Reading `chat_font_offset` and the game booleans from client.json is type-checked and clamped, so one bad value no longer throws and resets the rest of the game section.
- The overlay chat input band, emoji-picker rows and command panel grow with the chat font size (derived on change, floored at the old 14 / 19 px), and the overlay re-clamps its scroll after the new row count is known.
- The chat dialog's input takes the new chat face on a font change, through the new `dialog::before_page_bands` hook that runs before a page's header and footer heights are read.
- Switching Settings category snaps the page to its top (`scroll_view::snap_to_top`).
- The in-world Settings System page's Switch Character button works again: commit 3c0ccfa had emptied its session action (`in_game_screen_dialogs.cpp`).
- The chat dialog is closed before the overlay is destroyed on leaving the world, so its input never detaches from a dead overlay.
- Keys reach the overlay input line while it fades back in after the chat dialog closes (the pointer still waits), so Enter straight after closing the window is no longer lost.
- A repeated rejection notice folds into the previous overlay line even when say lines arrived between the two (`last_overlay_line()`).
- The overlay's unseen-messages pill reappears after its count was cleared (a count of 1 could never reshow it).
- The top-left chat block fades out over `chat_dialog_fade_seconds` (0.2 s) while the chat dialog is open and back in on close (`chat_overlay::set_hidden_by_dialog`, one presence multiplier, `return_pill::render` alpha); while hidden it takes no input or hover and its input line is closed.
- Holding Enter in a message input sends once instead of once per key repeat.
- Local send refusals (dead, no faction, send cooldown) are announced on the status feed by both the overlay and the chat dialog, at most once per `chat_refusal_quiet_seconds` (1.5 s) per reason, instead of dropping silently.
- Chip and pill borders are whole output pixels on every side (`kit_border_px` 1 to `kit_max_border_px` 2) with smooth corners, drawn by `stroke_rounded_rect_crisp` from a tinted nine-slice rather than a per-size, per-colour bake.
- Pixel-exact UI draws place from SDL's floored pixel-viewport origin (`ui_pixel_transform` floors `SDL_GetRenderLogicalPresentationRect`'s x/y), so nearest-sampled kit shapes no longer land one pixel off at half-pixel letterbox offsets (1920x1080 and 2560x1440 at 853 wide, 1366x768) (HB-0611).
- The filter chips are centred between the panel top and the log top.
- The whisper target is recorded with every remembered line (commands included), so recalling a command no longer leaves an empty "To" chip, and a whisper with no target falls back to say instead of going out to nobody (HB-0562).
- Entering the world as a different character clears the whisper target, its chip and the whisper entries in the input history, so Up cannot restore the previous character's correspondent.
- A mouse release returns to the layer that took its press (world, HUD, dialogs, chat, NPC bar), and a press on any blank part of a window's frame (the empty tab strip included) belongs to that window and moves it, so a press on a window released over the world no longer walks the character (HB-0618).
- Every release reaches every window and all of a dialog's header, footer and body controls; only the press owner fires, and a release over a band reaches the body as outside its controls, so nothing stays armed or fires through a band (HB-0618).
- A modal opening cancels what is held beneath it without firing (`cancel_press` on every held control, `cancel_page_press` per dialog, `set_on_modal_opened` for the chat block and NPC bar): a live item drag snaps home, a move or resize stops where it is, and `drag_broker::end_drag` never delivers a payload twice (HB-0618).
- The set-piece tick in item tooltips draws (`ui_icons::check` is baked), and the mail icons load before the mailbox first opens (HB-0618).
- Kit button rects come from the button art (73x19), not stale literal sizes (74x17) (HB-0618).

**Added**
- Agent bridge (HB-0625): `button` left/right/middle on `hb_click`, `hb_click_widget`, `hb_mouse_down`, `hb_mouse_up`; kit buttons self-register while a window draws (Debug only, `<window>.auto.<label>`); the character sheet Level Up button is `character_sheet.level_up`; `hb_flow logout` takes `to:"login"`; a relative `identity_file` resolves against the repo root.
- `settings_row_painter` in `settings_controls` (headings, label, hint marker, controls, layout, one height walk, label widths measured once per bake) (HB-0619).
- `world_colors.h`, the world-render palette, and about 50 named inks in `ui_colors.h` incl. `opaque_black` / `transparent_black` (HB-0622).
- Kit pieces `draw_scrubber` / `scrubber_geometry`, `fill_fade` / `fade_toward`, `draw_pane_box`, `draw_footer_rule`, `tooltip_style::draw_divider` (HB-0560).
- Kit pieces `kit_stepper` (release-inside single step, optional middle-hold repeat), `edit_core` / `field_placeholder` (filter, insert, erase, caret, selection, one clipped placeholder), `ui_text_memo.h` (`text_memo`, `face_stamp`) over a new `font::generation()` bake counter, `round_px` / `scaled_offset`, `rich_text::ink_open` / `ink_close`, `kit_button` latched / focused / `track_pointer`, `list_popup_rows::first_row_in_view` (HB-0620).
- Emoji picker: a no-match line (lang key `chat.emoji.none_match`, entry pending), and a bare `:` lists the last used emoji then the top 10 by use count, kept in `data/logistics.json` (`client_logistics`, atomic write) (HB-0620).
- Chat dialog (`dialog_id::chat`, `chat_dialog.h/.cpp`): non-modal and resizable (minimum 300x220), with Chat / Messages / Social kit tabs, opened and closed by the action bar's fifth button (`hud_chat_cell`).
- Chat section: Local / Faction / System toggle chips filling the top band (`dialog::page_header_rise`) over one merged, `HH:MM`-stamped history, plus a kit `message_input` that sends through the overlay's channel latch, cooldown, gates and command path (`chat_overlay::send_typed`, shared `transmit()`), announcing dead / no-faction refusals on the status feed.
- The chat dialog's log auto-follows the newest line until the reader scrolls away, and a "Recent Conversations" button (`chat.dialog.recent`) jumps back and resumes following.
- Kit `return_pill` (`ui_return_pill.h/.cpp`), shared by the dialog's Recent Conversations button and the overlay's unseen-messages pill, with the `ui_icons::arrow_down` glyph.
- Kit chat-log row helper `ui_chat_log` (stamp and row draw at the shared pitch) and `ui_colors::chat_line_ink`, used by both the overlay log and the chat dialog log.
- Kit `press_state` (hot, armed, release-inside) shared by `icon_button`, `return_pill` and `toggle_chip`, and `draw_pill_frame` shared by chips and return pills; every kit outline goes through `stroke_rounded_rect_crisp`.
- Kit chips take `chip_metrics` (`scaled_chip_metrics`, `fitted_chip_metrics`); the overlay chip keeps the defaults.
- `dialog_manager::keep_frame_above_floor` keeps a resizable dialog and its tab strip above the action bar after a restore or window-size change.
- Chat history written per session (HB-0614): the chat window and overlay show only this session's lines and the files are never read back; each session appends to its own `<asset_root>/chat_history/character_<encoded name>_<UTC YYYYMMDD-HHMMSS>[_N].jsonl` every 30 s and on exit, the final "(xN)" count of a repeated notice included, and session start deletes `character_*.jsonl` (and old `.jsonl.tmp`) files last written over 3 days ago (`chat_history_file`).
- Resizable dialog frame in the kit: a dialog opts in with `min_size()`, gets the corner grip, clamps to its minimum and the dialog view above the action bar, re-lays out through `on_resized`, and persists its geometry in client.json (`game.dialog_geometry`), skipping malformed entries.
- Kit `resize_grip` (`draw_resize_grip`, `resize_drag`), now shared by the chat log and resizable dialogs.
- Kit `draw_chip` / `toggle_chip` with outline, on and off looks; the chat input's channel chip draws through it.
- Kit unread count badge (also on tabs via `tab_strip::set_badge`) and online/offline presence dot (`ui_badges`).
- Kit `icon_button` (icon-only square buttons) with the send and close glyphs baked; mail, group and block constants reserved for their first draw site.
- Kit `message_input` (text field with placeholder and send button) and `conversation_view` (clipped message bubbles with name, time and rich-text body).
- `two_pane` fixed left width and divider, `row_list::draw_dividers`, `scroll_view::scroll_to_end` / `at_end`, and the 1999 whisper colour (150,150,170) as `chat_whisper` in `ui_colors.h`.
- Lang ids `chat.dialog.title`, `chat.dialog.tab.{chat,messages,social}`, `chat.dialog.filter.{local,faction,system}` and `chat.dialog.placeholder` in `general.hba` `data/lang.json`.
- Settings window (HB-0610): a left category list on kit `two_pane` + `row_list`, exactly 25% of the inner content width, whose long labels wrap into taller rows; categories System, Graphics, Interface, Gameplay, Sound, with Debug under a "Test build" header in test builds only.
- Interface category (Scaling, HUD, Chat) and Gameplay category (Movement: run toggle, tap marker; Confirmations).
- Chat font size setting: a -4..+4 px slider around the 10 px chat face, persisted as `game.chat_font_offset`, applied live to the overlay log, chat dialog log and say bubbles with an integer pitch, re-measured only on change.
- client.json `game.run_toggle`: the run toggle is saved from the Gameplay checkbox and Ctrl+R.
- Kit: `row_list::add_item(height)`, `two_pane::set_footer_height` / `footer_rect`, public `two_pane::percent_whole`, `dropdown::natural_width`, slider per-step readouts with `fit_readout` / `natural_width`.
- Bridge: the Settings list reports as `settings.cat_<name>` list items; new `settings.chat_font_size` slider and `settings.run_toggle` checkbox.
- Lang ids `settings.tab_interface`, `tab_gameplay`, `section_scaling`, `section_hud`, `section_chat`, `section_movement`, `row_chat_font_size`, `hint_chat_font_size`, `value_chat_font_size`, `list_test_build`, `row_run_toggle`, `hint_run_toggle`.
- Tree wind animation (HB-0613): `tiles.hba` `sprites/trees/00`, 114 frames (3829x2919) of authored 6-frame wind animation for all 19 wind trees in display-id order, sliced in the asset, each frame pixel-exact with its static frame's pivot.
- Wind trees cycle their frames at a per-tree 4 frames/s +-25%, rate and start frame seeded from the tile `tree_phase` on separate multipliers, looked up through a sorted-table binary search.
- `object_art_of()` resolves any map object to its drawn art and shadow masks and `object_frame_now()` to the frame it shows, so draw, lighting, fireflies, occlusion, bubble cover, shadows, silhouettes, hit-testing and debug overlays read the wind sheet for the 19 trees.
- `m_tree_shadows` (a shadow caster on `sprites/trees`) gives wind trees their ground shadow from wind frame 1 and a silhouette and bubble-cover mask that follow the animated frame; the trees group is decoded once at load feeding both (HB-0173 pattern), warns once if missing, and is in the live pivot reload.
- A `DEF_CLAUDE_TESTING` load check (`check_animated_trees`) warns when a wind frame's size or pivot differs from its static frame.
- The chat dialog's input runs the overlay input line's behaviour through an attached `input_surface` (HB-0612): commands, palette, value lists, hint strip, grey Tab completion, the emoji picker, history, Enter and Escape, with the same look (channel-coloured text, armed-clear hint, gold hairline dimmed during the send cooldown, no placeholder in command mode).
- The chat dialog's command palette and emoji picker open upward from its input and stay inside the window; a list with no room closes rather than taking keys unseen.
- Enter focuses the chat dialog's input while its Chat page shows; Escape on that input closes the emoji list, then the line, before the window, only while the chat dialog is the front window.
- Kit `ui_list_popup` (direction-aware list popup: chrome, selection, scrollbar, rows, keys, room-clamped placement), shared by `emoji_picker`, `command_palette` (both lifted out of `chat_overlay`) and the settings dropdown's open list (HB-0618).
- `dialog_manager::is_front_dismissable`, `dialog::page_has_open_dropdown` (first refusal without capturing the mouse), `dialog::screen_point_local`, `text_box::set_boxed_ink` and `text_box::caret_x`.
- Bridge: the chat dialog reports `command.*` and `emoji.row<N>`; the overlay adds `chat.emoji.row<N>`.
- `/to <name>` enters a sticky whisper channel with a localized "To <name>" chip; it runs on the client and is never sent, and two Backspaces on an empty line leave it (HB-0562).
- Whisper lines show in the overlay and the chat log in `ui_colors::chat_whisper` with From/To tags (a GM tag on a GM sender), and `whisper_undelivered` shows a localized system line per reason.
- The Messages tab (`chat_messages_pane`, `whisper_book`) lists correspondents with a presence dot, unread badge and last time beside a bubble conversation with its own input; up to 64 conversations of 200 lines, cleared on character change.
- Presence queries go out when the Messages tab opens and every 15 s while it is open, at most 32 names and 5 s apart; conversations past the cap show offline.
- The Messages tab label shows the total unread count through `dialog::set_tab_badge`.
- `line_channel::whisper` in the 3-day chat session file, and a Whisper filter chip on the Chat tab.
- Both whisper inputs share the local empty / leading '/' / printable checks, so a bad line is refused with its reason and kept; a '/' line says "Commands cannot be sent as a message." (`chat.rejected.command_as_chat`).
- `/to` with anything after the name is refused with a hint under the input (`chat.whisper.to_name_only`); nothing is sent, the channel is not entered and the text is kept (user ruling, 2026-10-16).
- Bridge: the Messages tab reports correspondents, input, send button and conversation; whisper sends, receives and undelivered replies are journalled.
- The mailbox dialog (`mailbox_dialog`) replaces the HB-0326 placeholder with Inbox and Write tabs: newest-first letters with sender icons, time left and attachment marks; a letter view with the rich text body, gold and item slots, Take All, Reply and Delete; and a kit yes/no popup before deleting a letter whose attachments go back to the sender (HB-0605).
- The Write tab has To, Subject, a body editor, a gold field capped at the gold held, five slots filled by dragging from the bag (soulbound, duplicate and over-limit items refused with a note), postage and total, and "Send as GM" only in GM mode; the letter locks and shows Sending until the server answers, and only an ok clears the draft, which survives closing the mailbox.
- Kit multi-line text area (`ui_text_area`): wrap and live formatting, caret, selection, column-keeping Up/Down, word moves, clipboard with CR and tab cleaned, Enter for a new line, byte / visible-character / line-break caps, a counter, its own emoji picker and a caret-following scroll; the layout is keyed on text and width only and measured linearly.
- `editable_text` is shared by `text_box` and `text_area`, so the emoji picker serves both.
- `mail_book` holds the inbox, the open letter, the answer and the draft, with one lang line per `mail_reason` plus a fallback; take answers pair with their request by letter id and an ok take's line waits for the re-sent letter, so a partial take reads "the rest stays in the letter".
- Letter time left rounds up (a fresh letter reads 7 days) and refreshes each minute; Reply is hidden on system mail, and Reply and Send are disabled with a hint for a traveler not in GM mode; a press on the HUD mail icon is consumed by the HUD.
- A HUD mail icon over the action bar while mail is unread, with a count badge, a tooltip and a flash on arrival, plus a status-feed notice; mail answers that arrive while the mailbox is shut go to the status feed.
- `sprites/mail_icons/00` in `general.hba`: system (splash icon), GM (gm_tag) and player unread / read envelopes, Lanczos-downscaled from their sources (168 ms total), plus glyphs `attach_file`, `reply`, `delete_letter` and `refresh`.
- 83 `mail.*` lang keys and bridge widgets for every mailbox control plus `hud.mail`.
- The chat dialog's Social tab (`chat_social_pane`) shows Friends, Ignored and Privacy sections, each list with an add-by-name field whose `social_result` answers appear inline for 6 s, wrapped to the pane width with the band growing to fit (HB-0563).
- Friend rows show an online dot, the name (red when also ignored, with a hover hint), the level and the localized map in columns, with a dash for withheld fields, sorted online first and then by name.
- A friend's message button opens or creates that conversation in the Messages tab with the input focused (`whisper_book::ensure`, `chat_messages_pane::open_conversation`).
- The Privacy section sets "Show my level to" and "Show my map to" (No one / People I've added / Anyone) through kit dropdowns with a plain explanation per choice, sending `social_visibility_set`.
- `social_book` holds the friends and ignore lists, the visibility choices and the last answer, filled from `social_list`, `friend_presence` and `social_result` (`in_game_screen_social.cpp`).
- When a friend comes online, a "<name> is online." line goes to the status feed, gated by the new Settings Interface toggle `game.friend_online_notice` (default on).
- Travelers see a one-line explanation in place of the friends list and no Privacy section; ignoring stays open to everyone.
- A `social_result` of `try_again` shows its own 'could not be changed just now' line for each list, and a reason newer than the client reads as the refused-value line.
- Kit additions: `person_add` and `visibility` glyphs, mail/close/group/block now baked, and `message_input::set_send_icon`.
- Kit `kit_button` (`content_box.h`): one text button with role, size from its frame, disabled, pressed look, release activation and its own click, used by every dialog footer and popup (shop, front-end screens and steppers follow in HB-0620) (HB-0618).
- Kit `scroll_thumb_rect`, `draw_item_slot`, `tooltip_style::draw_box`, `pane_input`, `lang::format` / `lang::fill`, `rich_text::draw_centred_in`, `ui_math.h` (`scaled_length`, `with_alpha`), `ui_corner_radius_round`, `rect::operator==` and `scoped_flag.h` (HB-0618).

**Changed**
- `dialog_manager::fit_frame_to_view` replaces `keep_frame_above_floor`: a window with a `min_fit_height` (`dialog::allow_fit_down_to`) is cut toward it to fit above the bar, or the whole view when even that cannot, grows back when room returns, and never saves the temporary size; `keep_title_on_screen` is only the last fallback; the mailbox Write body gives up height and its page no longer scrolls whole (HB-0626).
- The in-game Settings window and the front-end settings screen draw and lay out rows through one shared painter (HB-0619).
- 105 local colour literals across 35 screen, HUD, dialog, text-box and world-render files moved into `ui_colors.h` / `world_colors.h` with pixels unchanged; duplicate backdrops, veils, flame tints and blacks share one name each, run-time-alpha fades use `at_alpha` (HB-0622).
- Agent bridge: dead clients are dropped automatically once their port stops listening (after a 60 s grace for a fresh registration), and `hb_get_state` defaults to a compact summary (`verbose` / `raw` for the old forms) (HB-0625).
- Scrubbers, scrims, pane boxes, footer rules and tooltip dividers in the chat overlay, list popup, scroll view, shop, character sheet, spell book, NPC dialogue bar, settings and two_pane draw through the kit; dialog-local colour literals moved to `ui_colors.h`, and the footer rule is one colour (HB-0560).
- Shop, NPC dialogue bar, spell book dev, bigmap close and every front-end screen button are `kit_button`s that fire on release; the four -/+ copies are one `kit_stepper`; `text_box` and `text_area` edit only through `edit_core`; return_pill lays out through rich text with the count in `gold_title`; near-duplicate UI colours merged onto neutral names with aliases (HB-0620).
- `chat_overlay` stores say lines (never drawn in the overlay log) with a channel, arrival time, cached clock text and serial per line; the store holds 500 lines and evicts say lines first.
- The chat dialog caches each line's layout by serial, so a new line lays out once and a filter toggle lays out nothing.
- All chat text (overlay log, chat dialog log, say bubbles, conversation bubbles) renders at one face, `chat_message_face_px` 10 at UI 100% (`chat_message_face.h`), with the row pitch derived in integer maths (13).
- The overlay log's default height is 8 rows (96 px), so saved log heights now show slightly more rows.
- The dialog's chips are centred in the top band (17 px, equal 4 px gaps), and Recent Conversations uses `prominent_return_pill` (about 84% opaque fill, 2 px gold border, bright ink); the overlay pill keeps `subtle_return_pill`.
- `client.json` is not rewritten when a dialog's geometry is unchanged.
- The Settings window is a fixed size measured once from the release pages (Debug never sizes it), capped at the measured Graphics page with its Apply bar; taller pages scroll in their own pane, and the Apply bar and Switch Character / Logout footer sit inside the page pane.
- UI scale moves to Interface and applies live; only resolution, refresh rate, window mode and aspect stage behind Apply.
- "Game" is renamed Gameplay; the tap marker moves there from Graphics and the run toggle from Debug, and entering the world no longer turns the run toggle off.
- client.json keys renamed, each old key read as a fallback when the new one is absent or mistyped: `fps` to `fps_readout`, `warn_before_dropping` to `confirm_drop`, `shop_skip_sell_confirm` to `confirm_sell` (now stored positive); setting id `bar_scale` to `action_bar_scale`, game field `fps` to `fps_readout`.
- The chat face's size and pitch derive from the chat font offset (`chat_line_height_for` and related, range and clamp in `game_settings.h`); say bubbles keep their source text to re-wrap.
- `settings_control_bank::rows_of` returns rows cached once after `build()`, so no per-frame vector allocations.
- The 19 wind trees always draw from the wind sheet; their static `sprites/objects` frames stay in place (an object's frame index is its display id) but are no longer drawn. Turning Tree sway off lets each tree finish its cycle and rest on wind frame 1, and turning it on holds each tree on frame 1 until its own cycle comes round, replaying the last 16 toggle times and settling within 2 s. The 23 sheet-03 trees without wind frames draw static.
- The Tree sway hint reads "Trees sway in the wind. Turn it off and each tree finishes its sway and rests."; the band wave constants are renamed `band_wave_*` and serve only the pet and invisibility ripples.
- Command errors from the chat dialog show in its hint strip with the line kept instead of on the status feed, and a `/` typed there is consumed into command mode, as on the overlay input line.
- A left press anywhere outside the chat dialog's input and its open lists (world, HUD, other windows, the log) unfocuses it, keeping the text.
- The palette rebuild check compares a stamp instead of formatting a key string every frame, and the grey completion follows the field's horizontal scroll and is clipped to the field on both inputs.
- `chat_dialog` takes the `social_book`, routes the Social page (layout, events, privacy dropdown popup, hover hints) and lists its widgets on the bridge under `DEF_CLAUDE_TESTING` (HB-0563).
- Text-field colours moved into `ui_colors::text_field_*`, and `emoji_picker` takes an `editable_text&` instead of a `text_box&` (HB-0605).
- `chat_line_ink` takes a whisper flag, and the chat channel table gains a whisper row no typed character opens, so backspace-clear, chip, ink and journal names treat whisper as a sticky channel.
- Every kit pressable that runs an action fires on release inside and shows its pressed look (buttons, `toggle`, `toggle_chip`, the dialog close X); `icon_button` shares `kit_button`'s pointer core (`press_state::handle`) and plays its own click (HB-0618).
- The emoji picker, command palette and settings dropdown list, three scrollbars, the mailbox and character sheet item wells, four tooltip boxes, the Messages and Social input bands and the one-argument lang formatters each go through one kit piece; the yes/no and shop-confirm checkboxes are the kit `toggle` and the skills PLACEHOLDER stamp is `draw_chip(outline)` (HB-0618).
- Tooltip, item-slot, drop-veil, dropdown-caret, disabled-field, chat-cooldown and ground-label colours moved into `ui_colors.h`; the mailbox hint lines are laid out once; the Keep/Revert modal's height fits its message, countdown and buttons (HB-0618).

**Removed**
- The pass-through `no_shadow` copies in `rich_text.h` and `text_box.h` (callers use `ui_colors::no_shadow`) (HB-0622).
- Hand-drawn tooltip boxes, field placeholders, per-dialog divider/separator constants, per-screen button rect literals and duplicate icon-face getters (HB-0560, HB-0620).
- The `world.mailbox.placeholder` and `world.mailbox.close` lang keys (HB-0605).
- The Settings bottom tab strip and the `settings.tabN` bridge ids; lang keys `tab_game`, `section_interface`, `section_numeric`, `row_debug_run`, `hint_debug_run`; `settings_dialog::select_category`, `chat_message_face_in_dialog`, and the dialog's duplicate `percent_whole` and `max_content_height`.
- The band tree sway (`draw_swaying_tree`, `tree_sway_max_pixels`, `tree_sway_band_pixels`, `tree_sway_trunk_exponent`, `tree_sway_shape`).
- `chat_overlay::take_invoker`, `send_typed`, `send_command_typed` and the dialog-origin command flag.
- Lang key `item.name.with_mana_save` (HB-0615); the chat history load path (bounded tail reader, parser, merge-on-login) and the whole-file rewrite save (HB-0614).
- `ui_dropdown.h/.cpp`, the per-dialog hover booleans and literal button sizes, duplicate `trimmed()` / `same_rect` / `now_seconds` / alpha helpers, unused `text_area` functions and unused glyph constants (HB-0618).

### Project

**Added**
- Hook LK1 (log-only) and `src/tools/scripts/check_lang_keys.py` (exit 1 on a raw lang key) for the 2026-10-17 "no raw keys" rule.
- `bin/client/chat_history/` is gitignored.

**Changed**
- Rules and docs audit (2026-10-17): CLAUDE.md 323 -> 240 lines with every rule and dated quote kept, how-to detail moved to the owning docs, the Workbench rule reads "stays open" everywhere, 10 memory-only user rules recorded in their docs, `portable_workflow.md` indexed, and 19 duplicate memories retired.
- `deploy_assets.ps1` keeps `bin/client/data/logistics.json` when it purges stale data json (HB-0620).
- `.claude/launch.json` starts the ticket viewer and the local Item/Shop Forges in the browser pane by name.
- Schemata R46 shipped in rc.22 (adoption HB-0624); R47 sent as SCH-0048, R48's join half as SCH-0049.
- `hb_driver` flows and self-test use the Settings category ids (`settings.cat_system`) instead of the removed `settings.tab0`.
- `decisions/settings-window.md` and `decisions/in-game-screen.md` describe the category list, live UI scale, the saved run toggle and the renamed keys.
- `src/tools/item_editor/local_forge.py` runs the exported Item Forge and Shop Forge pages locally (127.0.0.1:18520 / 18521) with a `window.claude.use("db")` shim over JSON files in `working/forge/data/`, `--seed-from-game` from hb_world, and Host / Origin / content-type checks, so the Forges work across Claude accounts; `forge_drift.py` documents the local store as its input.
- `gen_object_tree_table.ps1` and the generated `object_tree_table.h` describe trees as getting fireflies and wind frames instead of canopy sway.
- `bin/server/worldserver.json` and `loginserver.json` name the `logistics` schema, and the world config drops the retired `chat_log` block (HB-0562).
- Schemata requirement R48 (a joined select or IN-list filter) recorded in `schemata_requirements.md` for the social preload (HB-0563); the IN-list half was later found already in rc.20 (`where::in`) and needs only a facade form.
- UI kit rules after the dev-22 audit (HB-0618):
  - `coding_standards/ui-kit.md` sect. 14 gains "Before writing UI": find it first, the second copy is the trigger, every new kit piece gets a catalogue row, and one convention per control kind. It also gains a kit catalogue.
  - The review brief gains check 6 (UI kit), and the client brief and CLAUDE.md point at the catalogue.
  - The rules add: a one-off surface may be bespoke, generic pieces go into the kit from their first use, and a control is extended with a property, never forked; release-inside is the one activation rule and every held control has a `cancel_press()`.
  - `ui-kit.md` is now an index (the binding rules and the catalogue stay in it) with 19 entry files in `coding_standards/ui-kit/`, each with use and avoid cases, the real API, an example and gotchas, plus `adding-an-entry.md`; check 6 also covers a missing or stale entry.
  - Deferred consolidation (shop buttons, front-end screens, steppers, the shared text edit core, colour merges) is HB-0620; the shared Settings row painter is HB-0619.
- The offline demo is no longer part of this project: it moved to its own repository (`Helbreath-SDL3-Demo`, first release `demo-v0.5.4`), and the `demo` agent brief is retired (HB-0621).

Summary: Client chat dialog shell and Chat section (HB-0561) on new UI kit widgets (HB-0560) with per-character chat history, its input sharing the overlay's command palette and emoji picker (HB-0612); Settings redesigned as a fixed-size window with a left category list, a chat font size setting, a saved run toggle and plainer client.json keys (HB-0610); authored wind animation for all 19 wind trees replacing the band sway (HB-0613); session-only chat history files (HB-0614); Advanced Magic Wand spell damage +5/10/15% and single MS tag (HB-0615, world data 0095); Dark Mage wands' spell damage and mana save (HB-0616, world data 0096); a local Item/Shop Forge host; private messages with `/to`, a Messages tab and presence, and an `hb_logistics.chat_messages` chat log replacing the JSONL files (HB-0562, world data 0097); friend and ignore lists with per-field presence privacy, server-side ignore filtering and a Social tab (HB-0563); mail at mailboxes with attachments, postage, expiry and returns, GM and system mail (HB-0605); the UI kit audit consolidating duplicated widgets into one release-inside button, list popup, scrollbar, item slot and tooltip box, with a split, example-led kit doc (HB-0618); the kit compliance sweep (HB-0560) and the deferred consolidation: steppers, a shared edit core, bake-keyed measure caches and emoji pins (HB-0620); the shared Settings row painter (HB-0619), colour literals into named headers (HB-0622), agent bridge gaps (HB-0625), the no-raw-keys check and a rules/docs audit. (2026-10-17)
