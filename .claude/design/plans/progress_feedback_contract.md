# Progress feedback: client <-> server contract (dev-50)

Agreed by the PM before either side is written (team_workflow 4: client <-> server packet contract). Tickets HB-0788,
HB-0789, HB-0790. User rulings 2026-10-29.

## 1. Notices (shared `notice_code`, src/shared/net/protocol.h, after `map_level_cap = 69`)

| code | name | `required_value` | client shows (status feed) |
|---|---|---|---|
| 70 | `level_gold_paid` | gold paid (u16; the server clamps a larger amount to 65535 in the notice only) | lang `world.notice.level_gold_paid`, "Level reward: {0} gold", plus the 1999 coin pickup sound |
| 71 | `level_gold_mailed` | gold sent | lang `world.notice.level_gold_mailed`, "Level reward: {0} gold, sent by mail (your bag is full)", plus the coin sound |
| 72 | `traveler_level_cap` | the first level a traveler cannot reach (traveler_level_cap + 1, 20) | lang `world.notice.traveler_level_cap`, "Travelers cannot grow past level {1}. Become a citizen of a town to gain more levels." (wording is the client's; `{0}` / `{1}` per the existing notice placeholder style) |

- 70 / 71 are sent once per pay (one notice for a multi-level jump, carrying the total).
- 71 replaces today's ground drop: when the gold does not fit the bag, the level gold goes out by `send_system_mail`
  with the gold attached; the level, experience and stats still persist in the level unit. The mail is asynchronous:
  no gold may be lost or paid twice if the server stops between the two (say how in the report).
- 72 is sent when a traveler's bank first fills at the cap, then again when a kill's experience is dropped at the
  cap, at most once per `experience.traveler_cap_notice_seconds` (live, default 60) per session (a relog resets it).

## 2. Experience gained (HB-0789)

`entity_experience` APPENDS `std::uint32_t experience_gained` (read `remaining()`-guarded, like every appended field):
the experience this update granted (after every multiplier), 0 for an update that is not a gain (login, GM set, curve
reload). The client floats "+N XP" in the RIGHT readout column from it; it never derives the gain from level and
bracket. Pool gains (HP, MP, SP) float in the LEFT column from the existing vitals deltas; no wire change for them.

## 3. Ownership

Server: the three notices, the mail fallback, the throttle, `experience_gained`, the self-tests, the protocol.h lines.
Client: the lang keys (same change), the coin sound, the status-feed lines, the HB-0789 readouts. Neither edits the
other's side.
