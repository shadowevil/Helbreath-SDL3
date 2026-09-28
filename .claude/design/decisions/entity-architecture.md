# entity architecture (2026-06-12)

_Split out of `.claude/design/decisions.md` to keep the ledger lean; this is still part of the decisions ledger - update it here when this decision evolves. Index: `.claude/design/decisions.md`._


- **Shared simulation core** (`src/shared/game/`): `entity` base class owns all
  general entity logic - identity, tile position, direction, the action state machine
  and animation clock. `player` derives from it; future npcs/monsters likewise. The
  client and server compile the SAME code, so action timing and frame math can never
  drift between them (user requirement: the math must line up).
- **One action enum** (`entity_action`, 12 values = the 12 sprite action sheets)
  replaces the original's ~7,600-line per-action `DrawObject_On*` region (Game.cpp 8384-15984);
  the enum ties
  directly into the animation calculation. Timing tables carry the original client's
  measured frame periods converted to effective player values (the original advanced
  player frames at 2x its table period); frames-per-direction is shared DATA so the
  server needs no sprite sheets.
- **Appearance is semantic, not bit-packed**: raw byte fields (sex, skin, hair style,
  hair color, underwear color - equipment slots by item id later) travel the wire
  verbatim. The original's nibble-packed Appr words (and their 15-per-category caps)
  are deliberately left behind.
- **Optimistic actions**: the client performs actions immediately and reports them;
  the server validates with the same shared rules and answers with a reject plus its
  authoritative state when a claim is invalid. Server runs at 20 tps; all durations
  are millisecond-based so tick rate and frame rate are independent.
- **Rendering split**: `entity_renderer` (client) composites any entity from its
  state + appearance (layer order verified from the original: body, underwear, hair,
  equipment by direction tables); `doll` presents any entity stationary inside UI
  screens (character select slots, creation preview) exactly as in game.
- **Client session** (`client_session` in `screen_context`): account credentials and
  the latest character list shared across screens; the login server stays stateless
  and re-authenticates each request, like the original.
