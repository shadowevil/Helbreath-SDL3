# 0015 - a remote player's dash has no afterimage trail

> **Status (2026-10-29, HB-0773 sweep): OPEN (unverified) - the dash afterimage capture appears only in the local player's draw path (`in_game_screen.cpp`, `in_game_screen_world_draw.cpp`).**

Logged 2026-09-05, reported by the user while testing player-versus-player movement, and traced to
the cause by the PM before filing.

## what happens

The dash lunge draws a streak of additive afterimages behind the character - bright at the launch
end, faint at the player, collapsing into them when the lunge ends. It looks right for the LOCAL
player and is missing entirely for everyone else: another player dashing past shows only their
character sliding two tiles, with no trail.

## why - there is no per-entity trail system to filter

This is not a case of remote entities being excluded from a general mechanism. **The mechanism was
only ever built for the local player**, and there is exactly one trail in the whole client:

    src/client/in_game_screen.h:1280   std::vector<ghost_sample> m_ghost_trail;   // ONE, on the screen
    src/client/in_game_screen.cpp:6902 m_ghost_trail.push_back({p.x, p.y, m_player.action(),
                                                               m_player.animation_frame()});
    src/client/in_game_screen.cpp:2732 if (item.entity == &m_player && !m_ghost_trail.empty())

The store is a single vector owned by the screen rather than anything owned per entity; the capture
samples `m_player` directly; and the draw site tests identity against `&m_player`. There is no key by
which a second entity's trail could exist, so there is nothing to relax.

The tuning constants (`in_game_screen.cpp:365-375`) are general and would carry over unchanged:
`ghost_capture_interval_seconds`, `ghost_capture_min_move_pixels`, `ghost_max_samples`,
`ghost_base_alpha`, `ghost_min_alpha_fraction`, `ghost_collapse_interval_seconds`.

## the trigger already exists on the wire

`attack_event` carries `attack_type`, and the dash is one of its values, so a remote's dash is
already knowable to an observer - the client renders the remote's swing from that same event today.
No protocol change is needed. What is missing is entirely client-side state.

## what a fix involves

Key trails by object id (a small map, or a trail on the per-entity record the client already keeps
for remotes) and start a remote's capture when its `attack_event` reports a dash. The capture would
sample the remote's own action and animation frame rather than `m_player`.

**This is the second feature to want the same missing structure**, which is the argument for building
it once and properly rather than twice narrowly. `.claude/design/effects/schema.md` already records the other
one, in its list of what still needs code:

> *"A per-entity effect registry. Instances are a flat vector with no owner, so nothing can answer
> 'is this entity already burning'."*

A per-entity visual registry would serve both. Whoever picks this up should read that section before
choosing a shape, and should decide deliberately whether to build the general registry or a
dash-specific map - both are defensible, but making that choice by accident is not.

## how to reproduce

1. Two clients in the same visible range on `default` (the eight `SyncProbe` fixtures spawn together).
2. Dash on client A - hold Shift and click two tiles away. **Note: a held modifier cannot be injected
   over the agent bridge** (`.claude/docs/agent_bridge_playbook/3-the-tools.md`, Gotchas, held modifiers), so this step is
   hand-driven; the test agent cannot reproduce it. *Note 2026-10-20 (HB-0703): stale - `hb_modifiers {shift:true}`
   latches Shift (built 2026-09-05), so a dash is reachable over the bridge; release it with `{shift:false}`.*
3. Expect: A sees its own trail; B sees A slide two tiles with no afterimages.

## what is NOT known

- **Whether creatures should trail too.** Nothing dashes but players today, so the question has not
  arisen; a per-entity registry would make it free either way.
- Whether the 1999 client drew a trail for remote players. Not checked. Our dash trail is our own
  addition rather than a port, so there may be no precedent to follow.
- The cost of N simultaneous trails. One trail is 10 samples; a crowded fight could be many, each
  drawing additive copies. Worth a measurement before shipping rather than after.

## why it is filed rather than fixed

The user asked for a ticket. It is cosmetic, and the fix wants a structural decision (general
registry versus dash-specific map) that should not be taken inside an unrelated change set.
