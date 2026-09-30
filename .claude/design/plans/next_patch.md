# Next patch - tickets

**Status: QUEUED - no code written.** Tickets the user filed for the NEXT branch (user, 2026-09-29: "File those as
tickets for the next patch"). There is no issue tracker; this file is the ticket list. A ticket leaves this file
when it ships (note the commit in `dev-changelog.md`). Sort by the code, not by this line
(`.claude/docs/documentation_standards.md` sect. 7). The version of that patch is the user's call.

## T1 - journal the login / char-select socket (client)

Found by: the all-maps login timing (2026-09-29). Only the world socket is journalled (`world_connection::queue` /
`pump` -> `record_packet`); login and char-select traffic goes through `server_request` and records nothing, so the
leg from the Start click to the login server's enter-game grant cannot be broken down - a measurement can only
show it as the remainder before `world_enter_request`, and a login-side check needs screenshots plus server-log
hashes (the P5 cache test).
Ask: `packet_out` / `packet_in` `net.packet` events for every `server_request` exchange (message name, bytes), on
the game thread like the world socket's, inside `DEF_CLAUDE_TESTING`.
Done when: a journal read shows the Start click's login request and the grant, and the all-maps timing can split
the login leg.

## T2 - stamp every received message with its arrival time (client)

Found by: the same run. Since the network thread (379d444) the journal records `packet_in` when the game thread
DRAINS it (once per frame), not when it arrives; only the latency probe carries its true read time. So for any
other reply up to one frame (~16.7 ms at 60 Hz) is either client wait or network/server time, and a
client / network / server split has an unattributed remainder.
Ask: the network thread stamps each received message's read time (it already does for the probe), and
`packet_in` journal events carry it (e.g. `read_us` plus `read_to_drain_us`), inside `DEF_CLAUDE_TESTING`.
Done when: every `packet_in` in the journal shows its arrival and drain times, and the all-maps split has no
unattributed time per hop.

## T3 - modal popups visible to `hb_widgets` (client)

Found by: the MySQL P5 test session (2026-09-29). "Account created!", "Character created", "The character has been
deleted." and the enter-refused notices are not listed by `hb_widgets`; the tool shows the screen underneath with
every widget disabled, and a tester has to click blindly (e.g. 320,240) to dismiss them.
Ask: each modal popup lists itself and its dismiss button with a stable widget id (e.g. `modal.ok`), so
`hb_click_widget` can press it; `agent_bridge_playbook.md` sect. 8 then drops the blind-click step.
Done when: every modal the account, character and enter flows open is in `hb_widgets` with a clickable id.

## T4 - "walk to tile (x, y)" bridge command (client)

Found by: the P5 session. There is no way to ask the client to move to a map tile: click-to-move reaches about 9x4
tiles, the tile pitch differs per axis (~76 x 55 px at 1920x1080) and `hb_probe` answers one point at a time, so a
220-tile trip (the magic shop through aresden) cost dozens of estimated clicks and ended in a death; a spell-learn
test could not be run.
Ask: a bridge command that walks the player to a map tile using the client's own path-to-tile (or repeated
click-to-move with the real projection), reporting arrival or why it stopped (blocked, attacked, died), plus a
tile->screen projection query.
Done when: a test can walk to a named tile across a map in one call and knows whether it arrived.
