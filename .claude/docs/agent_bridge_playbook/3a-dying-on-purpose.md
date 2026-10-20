# agent bridge playbook sect. 3a - dying on purpose (`hb_kill_player`)

*Part of [`agent_bridge_playbook.md`](../agent_bridge_playbook.md) (the index). Read before testing anything gated on player death. Section numbers cited inside ("sect. 2b") are the playbook's; the index maps each to its file.*

**Why it exists:** without it, nothing gated on player death is testable at all. The server sets
`client_session::dead` only when a creature lands a lethal blow, there is no HP-set and no god-mode
anywhere, and reaching a monster from the town spawn is a multi-map walk with no return teleport - so
the server's dead chat gate, the revive flow, corpse rendering for observers and the death UI were all
unreachable from a test. This is the one way in.

**It is a REQUEST, not a local state change.** `hb_kill_player` makes the client send
`debug_kill_request` (`0x00F1`, no payload) and set nothing at all. The server kills through its own
existing `kill_player` path and pushes back the ordinary `attack_event{attacker_id = 0, target_id =
<self>, hit = 1, killed = 1, damage = <hp removed>}` followed by `entity_hp{hp = 0}` - the same two
messages a creature's killing blow sends - and THOSE are what put the client into the dead state. So
the dead state you get is a real one; the two sides cannot disagree about whether the player is dead,
which a client-side "pretend I died" would have guaranteed they did. `attacker_id = 0` is the "no
entity" sentinel (the same one `chat_message` uses): nothing struck the player, the client resolves the
attacker to `nullptr`, and so no swing pose and no swing sound play for the victim or any observer.

Both halves are `DEF_CLAUDE_TESTING` - a release build contains neither the send nor the handling.

Using it:
- **It returns when the request is SENT, not when the player is dead.** Allow a round-trip - a
  `hb_wait {ms:500}` - before `hb_get_state` or a screenshot, or you will capture a living character.
- **Only from the entered world, and only while alive.** The client refuses otherwise
  (`kill_player needs an entered world with a live server connection`) and the server ignores a
  corpse asking to die again.
- What lands: the dying pose (held on its final frame), the "You have died" window, the chat
  overlay's muted `DEAD` chip with Enter refused, and `client_session::dead` server-side. Get back up
  with the window's **Revive** button, exactly as after a real death.
- It is batchable, so `kill -> wait -> screenshot` is one `hb_batch` call.
