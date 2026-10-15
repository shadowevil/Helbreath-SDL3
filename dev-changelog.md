## Socials: a resizable chat dialog with channel filters and saved history

### Client

**Fixed**
- A repeated rejection notice folds into the previous overlay line even when say lines arrived between the two (`last_overlay_line()`).
- The overlay's unseen-messages pill reappears after its count was cleared (a count of 1 could never reshow it).
- The top-left chat block fades out over `chat_dialog_fade_seconds` (0.2 s) while the chat dialog is open and back in on close (`chat_overlay::set_hidden_by_dialog`, one presence multiplier, `return_pill::render` alpha); while hidden it takes no input or hover and its input line is closed.
- Holding Enter in a message input sends once instead of once per key repeat.
- Local send refusals (dead, no faction, send cooldown) are announced on the status feed by both the overlay and the chat dialog, at most once per `chat_refusal_quiet_seconds` (1.5 s) per reason, instead of dropping silently.
- Chip and pill borders are whole output pixels on every side (`kit_border_px` 1 to `kit_max_border_px` 2) with smooth corners, drawn by `stroke_rounded_rect_crisp` from a tinted nine-slice rather than a per-size, per-colour bake.
- Pixel-exact UI draws place from SDL's floored pixel-viewport origin (`ui_pixel_transform` floors `SDL_GetRenderLogicalPresentationRect`'s x/y), so nearest-sampled kit shapes no longer land one pixel off at half-pixel letterbox offsets (1920x1080 and 2560x1440 at 853 wide, 1366x768) (HB-0611).
- The filter chips are centred between the panel top and the log top.

**Added**
- Chat dialog (`dialog_id::chat`, `chat_dialog.h/.cpp`): non-modal and resizable (minimum 300x220), with Chat / Messages / Social kit tabs, opened and closed by the action bar's fifth button (`hud_chat_cell`).
- Chat section: Local / Faction / System toggle chips filling the top band (`dialog::page_header_rise`) over one merged, `HH:MM`-stamped history, plus a kit `message_input` that sends through the overlay's channel latch, cooldown, gates and command path (`chat_overlay::send_typed`, shared `transmit()`), announcing dead / no-faction refusals on the status feed.
- The chat dialog's log auto-follows the newest line until the reader scrolls away, and a "Recent Conversations" button (`chat.dialog.recent`) jumps back and resumes following.
- Kit `return_pill` (`ui_return_pill.h/.cpp`), shared by the dialog's Recent Conversations button and the overlay's unseen-messages pill, with the `ui_icons::arrow_down` glyph.
- Kit chat-log row helper `ui_chat_log` (stamp and row draw at the shared pitch) and `ui_colors::chat_line_ink`, used by both the overlay log and the chat dialog log.
- Kit `press_state` (hot, armed, release-inside) shared by `icon_button`, `return_pill` and `toggle_chip`, and `draw_pill_frame` shared by chips and return pills; every kit outline goes through `stroke_rounded_rect_crisp`.
- Kit chips take `chip_metrics` (`scaled_chip_metrics`, `fitted_chip_metrics`); the overlay chip keeps the defaults.
- `dialog_manager::keep_frame_above_floor` keeps a resizable dialog and its tab strip above the action bar after a restore or window-size change.
- Chat history saved per character as JSON lines in `<asset_root>/chat_history/character_<encoded name>.jsonl` (`chat_history_file`): lines older than 3 days are dropped on load and save, the file is written via temp + rename, and a load reads only a bounded tail (4 MiB, 8 KiB lines, 5000 entries).
- Resizable dialog frame in the kit: a dialog opts in with `min_size()`, gets the corner grip, clamps to its minimum and the dialog view above the action bar, re-lays out through `on_resized`, and persists its geometry in client.json (`game.dialog_geometry`), skipping malformed entries.
- Kit `resize_grip` (`draw_resize_grip`, `resize_drag`), now shared by the chat log and resizable dialogs.
- Kit `draw_chip` / `toggle_chip` with outline, on and off looks; the chat input's channel chip draws through it.
- Kit unread count badge (also on tabs via `tab_strip::set_badge`) and online/offline presence dot (`ui_badges`).
- Kit `icon_button` (icon-only square buttons) with the send and close glyphs baked; mail, group and block constants reserved for their first draw site.
- Kit `message_input` (text field with placeholder and send button) and `conversation_view` (clipped message bubbles with name, time and rich-text body).
- `two_pane` fixed left width and divider, `row_list::draw_dividers`, `scroll_view::scroll_to_end` / `at_end`, and the 1999 whisper colour (150,150,170) as `chat_whisper` in `ui_colors.h`.
- Lang ids `chat.dialog.title`, `chat.dialog.tab.{chat,messages,social}`, `chat.dialog.filter.{local,faction,system}` and `chat.dialog.placeholder` in `general.hba` `data/lang.json`.

**Changed**
- `chat_overlay` stores say lines (never drawn in the overlay log) with a channel, arrival time, cached clock text and serial per line; the store holds 500 lines and evicts say lines first.
- The chat dialog caches each line's layout by serial, so a new line lays out once and a filter toggle lays out nothing.
- All chat text (overlay log, chat dialog log, say bubbles, conversation bubbles) renders at one face, `chat_message_face_px` 9 at UI 100% (`chat_message_face.h`), with the row pitch derived in integer maths (12).
- The overlay log's default height is 8 rows (96 px), so saved log heights now show slightly more rows.
- The dialog's chips are centred in the top band (17 px, equal 4 px gaps), and Recent Conversations uses `prominent_return_pill` (about 84% opaque fill, 2 px gold border, bright ink); the overlay pill keeps `subtle_return_pill`.
- `client.json` is not rewritten when a dialog's geometry is unchanged.

### Project

**Added**
- `bin/client/chat_history/` is gitignored.

Summary: Client chat dialog shell and Chat section (HB-0561) on new UI kit widgets (HB-0560): resizable dialogs with persisted geometry, chips, badges, icon buttons, message input, conversation bubbles, and a per-character on-disk chat history. (2026-10-15)
