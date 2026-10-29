# the wire protocol: what `protocol.h`'s ids, rows and codes MEAN (BUILT; filed 2026-09-30, HB-0168 wave 3, HB-0199)

_Cut from the comments of `src/shared/net/protocol.h`, `protocol.cpp`, `cache_service.*` and the shared enum headers,
which keep only the field list. Each section stands alone (they are a reference to look one thing up in, not an
argument), so this stays whole: read the section you need. The client<->server contract process is
`.claude/docs/team_workflow/4-coordination-pairs.md`; the spell design behind these rows is `plans/partial/spells.md` (4.32, 4.74, 4.78), the cache
delivery is `plans/partial/cache-system.md`. Citations name the FUNCTION; a line number is a dated snapshot._

Contents: 1 message ids - 2 stable codes and strings - 3 cache blobs: the widening rule - 4 the spell cache row and its
tooltip bands - 5 the status cache row and the illusion flags - 6 other cache rows - 7 cast refusal codes - 8 the cast
messages - 9 entity streaming - 10 combat, items and vitals - 11 time - 12 transport

## 1. message ids

- **A retired id is permanently dead.** `0x00B5` was `recall_request` (a debug convenience on Escape; retired 2026-09-15
  when Escape was ruled to only cancel things - the Recall spell's teleport now calls `world_runtime::recall_player`
  server-side with no client request) and `0x00BA` was `spell_cast_request` (retired 2026-09-06 when the cast became two
  steps). A stale client build that still sends one must land as an unknown message and be dropped, not be misread as
  something else, so neither is ever reused.
- **`[0x0100, 0x0200)` is the inter-server block** (login <-> world, `is_interserver_message`): both servers refuse any id
  in it that arrives on a client-facing socket. It has its own port, separate from the game port, so unsolicited client
  traffic can never reach it (defaults are remake-chosen deployment config, not wire format, and grow upward per world).
- **A frozen id block can collide with live ids, so measure before freezing.** The spell block 4.32 froze (`0x00B6-0x00BB`)
  collided with four live messages when checked on 2026-09-06 and was shifted by four into the first free contiguous run;
  the amendment's pair (`0x00C0` / `0x00C1`) then collided with the live cache handshake and moved again. Every FIELD
  LAYOUT stayed exactly as frozen; only the ids moved. A "these ids are free" comment is a dated measurement, not a
  property of the enum: state the date and re-grep before trusting one (one such comment was already false about the very
  lines that followed it).
- **Two names that must not be confused**: `entity_status_effects` is WHAT IS ON an entity (timed states); `entity_status_changed`
  is WHO it is (faction, engagement, criminal count, pose, dead). The sixth spell message was renamed for this.

## 2. stable codes and strings

- **Every enum code that is stored or sent is stable: never renumbered, new values appended.** That covers the spell enums
  (`spell.h`, assigned by world migration 0055; they ride the wire, sit in the spell cache blob and live in the
  database), the item enums (`item.h`: `items.*`, `player_items.location`), the dialogue enums (`dialogue.h`:
  `npc_offerings.kind`, `npc_talk_choices.action`, which also ride the cache blob), the holiday (a wire u8), the
  entity `team` (a wire byte mirroring `combat_design.md` sect. 1) and the damage types (`decisions/spell-catalog-loader.md`).
  An enum lists only what exists; a new resolver, outcome or trigger takes the next free number. `items.effect_id` is a
  dispatch code, 0 = no effect. A code is a label through `lang.json` on the client and is never displayed raw.
- **The seven primary stats have one canonical order** - str, vit, dex, int, mag, spi, agi - which is how `stat_code`
  numbers them from 1 and how the seven-stat array rides the wire (`character_stat_count`, asserted by the world server).
- **The four displayed element codes were renamed, not renumbered** (4.73b: none -> magic, air -> lightning, water ->
  ice): they ride the wire (`spell_hit.element`, the cache row) and sit in every client's content cache. **0 is Magic**, a
  real element; nothing on the server reads 0 as an absence.
- **Strings.** A fixed zero-padded field is a 1999-style capped value (a name); a u16-length string with no terminator
  is for genuinely variable text (item names, a chat line - a fixed 192-byte field would put ~180 wasted bytes on every
  recipient's wire - and a spell-scan `target_name`, which is a character name OR a creature's internal name, raw either
  way). A variable-length tail is a u16 count then each element in declaration order, clamped to the same cap by both
  sides so a malformed count cannot make either allocate without bound.

## 3. cache blobs: the widening rule

- **A cache row struct is SHARED CODE that links into the world server, so widening it is a packet-contract change, not a
  client detail.** On 2026-09-08 a client-only widening of the status row left the server writing narrow rows; the client's
  parser ran off the end, returned `{}`, and the status catalogue went from 18 rows to 0 with no error anywhere. A round
  trip alone cannot see that (both halves move together), so the self-tests assert the exact BYTE COUNT the other side must
  parse. Either APPEND at the end of the row - every earlier field keeps its offset, the hash moves, every client
  refetches once through the existing handshake, no new message, no version field - or REWRITE (the spell tooltip tail,
  2026-09-10: four pre-computed numbers became four bands of authored inputs), which moves every offset after it and needs
  the server and client exes redeployed TOGETHER. Both binaries come from one source state or a catalogue silently empties.
- **`cache_service::self_test_*` walk record -> cache row -> canonical blob -> parsed row** because the question "does a
  seeded column actually reach the client?" had been answered wrong four times: `roll_group`, `speed_scale_pct`,
  `castable_in_no_damage_zone` and the illusion flags were each decided, migrated, seeded and read by a consumer, with the
  ONE hop that copies the value out of the record never written. Every check passes in that state (migration applies,
  acceptance diff matches, boot log clean) and the feature is silently inert, and nothing that inspects the database or the
  game can tell "0 because nobody seeded it" from "0 because nothing reads it". **Add a case for every future column that
  has to travel.**
- **Small rules.** The hash (`hash.h`) is FNV-1a 64, non-cryptographic by design: a display-only, server-authored cache
  needs change and corruption detection, and a client can only fool its own screen. A cache entry is made one way, so its
  hash is always the hash of its own bytes (the pair was once assembled by hand at four sites). A rebuild REMEMBERS any failed
  `hb_world` read (the facade clears `last_failure()` per call, so a check after the last SELECT misses an earlier one, whose
  empty blob would be pushed as the new truth). A request for a resource a service does not own is answered UNCHANGED / 0,
  never dropped. Resource ids are stable u16: structure 1..9, localization slices 10..19. Projections are SILENT - they
  re-run on the recheck timer, and `spell_service` already says once at boot everything that could be wrong (a repeated
  warning trains the reader to ignore it). The frame cap (48 KB) is generous for the bundled handshake; per-resource
  delivery is the documented fix if a bundle nears it.

## 4. the spell cache row (`spell_cache_row`) and its tooltip bands

- **The row carries everything the client needs to draw the book row, the tooltip and the ground preview and to pace its
  own wind-up - and NOTHING it could lie about**: splash magnitudes, the permission columns and `retarget_each_tick` stay
  server-side. Caster-stat scaling was on that list and is not any more (4.74, user 2026-09-10: a tooltip shows the
  READER'S OWN range): Great Heal's row read 12-32 while a Spirit-200 caster healed 109-291, so each quoted band rides as
  its AUTHORED INPUTS and the client computes it against the viewer's stats with the function the server rolls with. That
  leaks nothing a player cannot measure by casting twice.
- **Field notes.** `element` tints the BOOK ROW only (a hit's number takes its ink from `spell_hit.element`); derived from
  the declared damage types, never `spells.element` on a seeded world. `required_spirit` is the third gate and is DISPLAY
  only: without it a spirit-gated spell drew as castable and was refused at the gate (the same book-versus-gate divergence
  as the cast-range floor, which is projected so both enforce it - `decisions/spell-resolution-mechanics.md`); it is also what
  unblocked Resurrection (the first SPI-gated spell). **TRAP: `area_x_tiles` / `area_y_tiles` are the CLIENT'S ground-preview
  footprint (half-extents, 3 -> a 7-wide preview); the resolver reads `spell_outcomes.radius`, which never reaches the client.**
  The two agree today by authoring and could diverge. The visible footprint is five numbers in half-extents (only odd sizes
  are expressible), the client DERIVES its visual from them (4.33) so retuning the damage footprint moves the ice with it, and
  the line geometry has to travel or a corridor cannot be derived. Display geometry leaks nothing; radius stays withheld.
- **Wire order**, per row: u16 id, two strings (`spell_name`, `display_id`), eight u16 (behaviour, target_kind,
  area_shape, element, category, required int / level / spirit), i32 mana and learn cost, then u16 circle, cast_ms,
  cooldown_ms, cast range, area x / y, line start / length / width, tick_count, tick_interval_ms, **then the bands**. 22 u16
  in all (including the two status durations), two i32, one u32 (the field lifetime), four bands.
- **One `magnitude_band` is 26 bytes**: i32 `magnitude_min`, i32 `magnitude_max` (the authored roll range, UNSCALED), i32
  `magnitude_bonus` (NOT folded into the range: it is added after scaling), u16 `scale_stat` (`stat_code`, 0 = none), i32
  `scale_floor`, u64 `scale_percent_per` (the IEEE-754 bit pattern of the double, `std::bit_cast`, so the client holds the exact
  double the server rolls with; a decimal or fixed-point form would round, and a tooltip one point off the roll is the bug the
  contract closes). The client computes against `stats` = the viewer's seven primary stats as the server last sent them (on
  world entry and every stat update); that array IS what the server scales on (a cast snapshots the session stats at release,
  a field at placement). Nothing modifies a stat today; the day gear or a status does, both sides move together or this breaks.
- **Which row each band is read from** (resolved by the server at cache-build time, so the client never holds an outcome row):

| field | source | token(s) |
|---|---|---|
| `tooltip_magnitude` | THE HEADLINE BAND: the spell's own set's FIRST row by `ordinal` of the four magnitude kinds (`damage`, `heal`, `restore_pool`, `drain_pool`). On Heal it is health restored and on Stamina Drain stamina taken - a magnitude, still quoted as `{damage_*}` only because 24 live descriptions already say so. First-wins across all four kinds is the rule and the author chooses by ordering rows (damage-always-wins would make `ordinal` stop meaning what it says for one case) | `{damage_min} {damage_max}` = `scaled_band` |
| `tooltip_status_ms` | the spell's own set's first `apply_status` row's `duration_ms`, clamped to u16 (an authored 66 s quoted as 65 s is a small lie; 0.5 s would be a different spell) | `{status_duration}` |
| `tooltip_status_tick` | THAT SAME row's magnitude, so duration and tick always describe one status - and ONLY when that status is periodic (the row's `tick_ms`, else the status's `default_tick_ms`, above 0) and the row authors `magnitude_max` above 0, the gate both resolvers apply; otherwise every field is 0 and `scale_stat` is none. A non-periodic status with a magnitude is never quoted per tick: nothing reads it. Today Poison 12, Mass Poison 18, the burn 10 on Mass Fire Strike and Meteor Strike | `{status_tick_min} {status_tick_max}` = `status_tick_range` |
| `tooltip_field_duration_ms` | the `place_field` row's own `duration_ms`: the field's LIFETIME, on that row and never on the spell or the status (Poison Cloud hangs 30 s while its venom bites for 8) | `{field_duration}` |
| `tooltip_field_magnitude` | the headline band of the PAYLOAD set that row names (`field_outcome_set_id`), by the same four-kind first-wins rule | `{field_damage_min} {field_damage_max}` |
| `tooltip_field_status_ms` | the payload set's first `apply_status` row's `duration_ms`, clamped to u16: the rider a field leaves on whoever stands in it (`{status_duration}` cannot reach it: a field spell's own set holds only its `place_field` row) | `{field_status_duration}` |
| `tooltip_field_status_tick` | that payload rider's magnitude under the same periodic gate. Today Poison Cloud 12, Cloud Kill 18, the burn 10 on Fire Wall and Fire Field | `{field_status_tick_min} {field_status_tick_max}` |

  - **Bind each PAIR only when its computed `.max` is above 0 and each duration only when above 0** - an unbound token prints
    verbatim (the house rule's visible failure, `decisions/in-game-screen.md`). Recompute when the viewer's stats change: a
    band is inputs, never a cached number. Both functions live in `shared/game/spell_magnitude.h` and are what the roll calls;
    never reimplement them.
  - **The units differ, which is why the field bands are separate.** The headline band is per CAST; the field band and both
    tick bands are per TICK. Every authored field and periodic status ticks at 1000 ms, so per tick reads as per second today,
    and the cadence deliberately does NOT ride: world.db 0078 refused a `{tick_interval}` token as "a transform, not a column",
    so a description states the cadence in prose. **The footprint does not ride either** (`field_width`, `field_height`): the
    shape is on the ground the moment the field lands, and a token would only let "five paces long" outlive the tuning.
  - **The applier's side only.** A band is what the applier's stats buy; the victim's wards, poison's `damage_floor_hp` and the
    occupancy graze all reduce what lands, and none is a property of the spell.
  - **Projection rules** (`cache_service`). A field spell's numbers live ONE HOP away, on the payload set, and so does the rider
    (after 0113 Poison Cloud's payload is nothing but its venom - the cloud is the applicator and the status the damage - while
    Fire Wall's strikes AND burns). Reading the placing row's magnitude, or its `apply_status` sibling's duration in place of the
    lifetime, gives a tooltip wrong by a factor rather than blank, and nothing in a running game shows it. Two passes, because
    a payload set may be walked after the set naming it, and pass two reads only what pass one wrote (so a copy cannot chain
    through a second field, even though the boot validator refuses a `place_field` inside a payload set). A dangling payload
    reference answers nothing and leaves the lifetime honest. `place_field` is deliberately NOT a magnitude kind: its own
    columns are unread and 0 on every authored row, and what a field spell wants is its payload's - a different quantity in a
    different unit. One row's magnitude is the six columns exactly as `spell_outcome_def` loads them, no clamp, so the band the
    tooltip and the roll compute from are the same six numbers; folding the bonus in first (which the loader once did) put the
    formula's terms in the wrong order for every scaled row. Five spells (Heal, Great Heal, both Stamina Recoveries, Stamina
    Drain) were authored as prose until the four kinds shared one band (0059 recorded the gap).
  - **Rewritten, not appended** (2026-09-10): the layout is new from `tick_interval_ms` onward, so a client parsing the old one
    runs off the end and `parse_spells_blob` answers `{}` - an empty spell book with no error anywhere. Redeploy both binaries.

## 5. the status cache row and the illusion flags (`status_effect_cache_row`)

- **What rides is exactly what a client must DISPLAY, and no more.** The status catalogue is what turns
  `entity_status_effects`' bare integer id into a name, an icon or an aura (4.39; until it existed the message could not be
  interpreted at all). The GATES (`blocks_move`, `blocks_cast`, `speed_modifier_factor`...) deliberately do NOT travel: they are
  permissions and the server is their sole authority, and a client holding them could only lie about what it may do. The two
  numbers that do travel are the ones a player reads off their own sheet and tooltip - a shield the sheet does not count is a sheet
  that lies, which is why `defense_bonus` is here. `defense_bonus` is flat and in the unit of `items.defense`, added to the worn
  total; `magic_protection_pct` is how much of an incoming spell the status stops (0 none, 50 half, 100 immune). Both are DISPLAY
  copies of columns the server alone applies.
- **Only the Magic Protection row travels.** Widening the blob to per-type rows is a packet change that needs the client agent's
  agreement: the wire stays specific while the storage became general, and the day a Fire Protection exists the two sides design
  it together. The field INVERTED in world 0078 (it was `magic_damage_pct`, percent TAKEN, 100 = unchanged; now percent STOPPED,
  0 = unchanged) and the byte layout did NOT: same u16, same position, same size - a value change on a field nothing on the client
  read yet. Which row it is read from MOVED in 0112 (Magic Protection and Absolute Magic Protection are keyed on the hidden
  `elemental` group; the server projects `elemental` on a seeded forest and `magic` below it - reading `magic` on the new database
  would ship "turning aside 0%" under a ward that halves every spell, and the reverse fails the same way), the field did not. The
  value is clamped to the range the resolver applies, so the tooltip and the hit cannot disagree.
- **Wire order**: u16 id, `internal_name`, `display_id`, u8 positive, i32 `defense_bonus`, u16 `magic_protection_pct`, then three
  trailing u8 appended in declaration order - `disguises_factions`, `inverts_movement`, `masks_identity` - each appended so every
  earlier field keeps its offset (section 3).
- **THE THREE ILLUSION FLAGS RIDE THE VIEWER, NOT THE WIRE** (4.50 items 25-28: Illusion #80, Mass Illusion #90, Illusion
  Movement #77, Mass Illusion Movement #95).
  - All of these spells are cast ON A VICTIM and change what THAT VICTIM sees. So the status sits on the VIEWER - who already
    knows their own status set from `entity_status_effects` - and the client applies the deception at the point of DISPLAY.
    That is why they cost no wire at all: nothing per-observer fans out, `entity_status_changed` keeps its broadcast contract,
    and no entity's streamed faction is ever a lie. The alternative (the server telling each observer a different faction for the
    same entity) needed a per-viewer packet, a refresh on every status change, and a server that renders - the composer/renderer
    split backwards.
  - **The limit that buys, stated so it is not read as an oversight**: "one entity looks friendly to EVERYONE" cannot be expressed
    this way, because it is a fact about the entity and not about any viewer; it genuinely needs the wire. It is out of scope on
    purpose - the specification is victim-centric ("makes the entities THEY see ... show as friendly").
  - Each flag mirrors the `status_effects` column of the same name. The server is still their only authority and a client that
    flips one only fools its own player. **0 = the pre-migration behaviour on all three: "nobody is deceived"** - which is why the
    projection needs no presence test (a flag's neutral value IS zero; a FACTOR's is 1.0, which is not its type's zero), and why it
    normalises to 0/1 rather than passing a 2 through on a database older than the CHECK.
  - **The third flag and the 1999 behaviour it restores** (0106). The original's own notify strings say what the two spells are:
    Confusion is "impossible to determine player allegience", Illusion "impossible to tell who is who!" (`Client/Game.cpp:39302-39318`).
    So Confusion is the faction lie ALONE and Illusion is a strict SUPERSET: every other entity the carrier sees is redrawn with the
    carrier's own appearance and every name is blanked, on top of the faction lie (`Game.cpp:2097-2106` substitutes the appearance,
    `:29232` guards the name, `:29124` tests confusion OR illusion for the faction). That is why `masks_identity` is a SECOND flag and
    not a wider enum on the first: 0106 sets `disguises_factions` on both statuses and `masks_identity` on illusion alone, so the two
    COMPOSE. Like the other two it is display-only and rides the viewer; nothing server-side reads it (the 1999 server sent the status
    and nothing else). The client half is `decisions/in-game-screen.md` "Illusion, the client half".

## 6. other cache rows

- **`items`** (`cache_resource::items`): enough to render an owned or ground item from its `item_id` alone, so the gameplay messages
  stop repeating it per instance. Server-authority fields (`max_usage`, cooldown, `is_equippable`) are absent (the server enforces
  them); names ride raw and are localized through `loc_item` / `loc_effect`; ids and enum codes are u16 and effect VALUES are
  per-definition. `sex_restriction` is the `sex_requirement` enum (0 = any): the client blocks a wrong-sex equip and shows a "<sex>
  only" line, the server also enforces it. The shop economics ride too (what the shop pays, 0 = not sellable; what the player pays,
  -1 = not buyable, 0 = free; the full durability, 0 = indestructible) and the client prices stock, sold and repair displays from them.
- **`creatures`**: one TEMPLATE, enough to resolve a streamed creature from its template id alone - the art handle (`display_id`) and
  the internal name (which keys `loc_creature` and disambiguates shared art, e.g. the three guard templates). All gameplay stats
  stay server-only.
- **`npc_dialogue`**: the `ref_id` on the wire is DERIVED, not a column: world stores one typed nullable key per kind (`talk_node_id`,
  `shop_id`, `spell_shop_id`) and the loader copies the one matching `kind`, which kept the blob bytes (and so the hash) identical
  when the single `ref_id` column was split (standards wave, 2026-09-16). The internal name rides so the client builds the
  `dialogue.<internal_name>.body/.label` keys; all display text stays in `loc_dialogue`.

## 7. cast refusal codes (`notice_code`, 15-23)

- **Refusals extend `action_notice`; there is no second rejection channel**, because the client already localizes those codes from
  `lang.json`. A refusal that is an ANTI-CHEAT signal (a forged spell id, a cast of a spell the character never learned) is NOT a code:
  it is dropped silently and logged, exactly as `handle_attack` does, so a modified client learns nothing from the reply.
- **A code is named for what the player is told, not for the mechanism.** A code the client cannot phrase usefully ends up rendered as
  "something went wrong", so each code earns its value by being sayable: a future group that is not a ward, or a spell class refused
  for an existing reason, wants its own code or reuses the existing one - never a rewording.
- `cast_interrupted` (15): a wind-up broken off by something OTHER than the player - death or a warp. NEVER sent for a cancel the
  player caused (a move, a right-click, re-arming): their own client knows which, printing it on every deliberate right-click is
  noise, and `spell_cast_cancelled` is the whole story on a player cancel. `cast_failed` (16): the success roll fizzled, no mana.
  `magic_forbidden` (17): an offensive spell in a no-damage zone.
- **The stat backstop is three codes** (18 `int_too_low`, 22 `level_too_low`, 23 `spirit_too_low`), split 2026-09-09. The gate tests
  `required_int`, `required_level` and `required_spirit` and answered all three with 18, so a character short on level or SPI was told
  their intelligence was insufficient; Resurrection (INT 100, SPI 200) made that absurd - an INT-200 caster was told 200 INT was not
  enough. THREE codes, not two, because two of the three lied. **Additive, so no version negotiation**: 18 keeps its value and only
  NARROWS (a client that never heard of 22 / 23 still renders 18 truthfully, and one that does not map them falls back to its
  unknown-code line, not a falsehood). Each is named for a requirement the client can phrase (the book already prints the same
  three numbers on the row). **Only the FIRST unmet one is sent, in the order INT -> level -> SPI**; the order is chosen
  (`world_runtime` gate 4 carries the reasoning) and the book's lock reason must not pick another for the same character.
- `already_protected` (19): one ward at a time (4.46). Every entity this cast's ward could reach already carries a status from the same
  `exclusive_group`, so the cast would replace a live ward rather than add one - which is how a player silently downgrades themselves.
  Refused at the AIM gate, so nothing is spent and the arm is held (another tile may still be legal). Named for what the player is
  told because `exclusive_group` 1 is the protections.
- `safe_mode_forbids` (20): the cast is refused because SAFE ATTACK MODE is on (user rule 2026-09-07). Today that is every spell
  placing a ground field: a placed field damages whoever stands in it INCLUDING ITS CASTER, safe mode or not, so safe attack cannot
  keep its promise about that cast and the honest answer is to refuse rather than place a hazard that ignores the mode. **Named for
  the rule, not the spell class** ("field spells" is what it covers this week; it means "your attack mode will not allow this cast"),
  so a future class refused for the same reason reuses it. It is the attack-mode half only: a field spell in a no-damage zone
  answers `magic_forbidden`. An AIM refusal: the arm is held and the wind-up is not charged twice; the recovery is a toggle and a second click, not a different tile.
- `status_forbids` (21): a status effect on you refuses this action (4.50 items 15 / 16 / 19). The three action gates - `blocks_cast`
  (Inhibition Casting), `blocks_attack`, `blocks_pickup` - all refused SILENTLY until this code existed, because every near neighbour
  said something untrue: `cast_interrupted` claims a cast was broken off (and DISARMS the client), `item_gone` claims the item
  vanished, `int_too_low` blames a stat. A silent refusal is the same class of fault as damage with no number over it - the mechanic
  works and the player concludes it does not. **One value for all three gates**, named for the rule: the player already knows which
  action they attempted, and which status is answered by their icon bar and its pie timer (4.53), which no per-action code would
  answer either; a fourth gate inherits the code.
  - **What it does to an armed cast is decided by the client's OWN arm state**, which is what lets one code serve two opposite
    refusals: ARMED - the arm gate refused, the server armed NOTHING, so disarm; RELEASED - the release gate refused, the server still
    HOLDS the arm and nothing was spent, so go back to armed (an aim refusal); NONE - an attack or pickup refusal, no cast to fix. Both
    server sites are exact about which state they leave behind, so the two cannot disagree. (Client handling: `decisions/in-game-screen.md`.)

## 8. the cast messages

- **`attack_modes` replaced the `safe_attack` byte** (HB-0378, 2026-10-06) on `attack_request` and `spell_release_request`:
  bit0 `attack_mode_safe` (the Ctrl+A latch, polarity as below), bit1 `attack_mode_force` (Ctrl held), bits 2-7 reserved and
  sent 0; the struct default stays `attack_mode_safe`, so an old client's 1/0 still reads as safe on / safe off without Ctrl.
  Swings and shots judge both bits through `game::may_strike`; casts read bit0 only. The paragraph below is the bit0 history.
- **Ranged additions** (HB-0375, 2026-10-06): `attack_event` appends `u8 delivery` (`attack_delivery` melee 0 / arrow 1) and
  `u8 no_ammo`; an arrow's `attack_event` carries hit, damage and killed as 0, and the landed hit arrives later in
  `ranged_impact` (0x00FD: u32 attacker, u32 target, u8 attack_type, u8 hit, u8 killed, i32 damage). `world_rules` appends
  `ranged_max_range_tiles` (and dropped `shop_max_buy_quantity`); `item_cache_row` appends `u8 ammo_type`.
- **Safe attack mode is one bit with one polarity** on `attack_request.safe_attack` and `spell_release_request.safe_attack` (4.58): 1 =
  SAFE MODE ON, the default - a target that is not hostile (a same-faction player, a neutral creature) is PROTECTED and the swing is
  refused; 0 = OFF, everything the permission layer allows is struck, allies and (for a spell) the caster included. 1 is the CAUTIOUS
  value and 0 the dangerous one, the REVERSE of the `ctrl_attack` it replaced (where 1 forced through the protection): a client that
  sends 0 by omission hurts its own allies, so the struct default is 1 and stays 1. It never opens what the permission layer forbids
  (travelers, civilians and invulnerable keepers are still refused). For a spell it is SAMPLED AT THE RELEASE, not the arm (the release
  click is the commit, as melee reads it per swing) and then SNAPSHOT onto the cast, so one cast is judged under one rule set however
  the player toggles mid-flight; it applies only to an OFFENSIVE spell (`spells.category` 1).
- **`spell_cast_begin` is sent on the ARM, before any aim exists**: its aim fields carry the only honest answer available - `target_id` 0
  and the CASTER'S OWN TILE, where the rune circle spawns anyway; the aim arrives on the release and reaches observers in
  `spell_cast_resolved`. Only the caster id rides `spell_cast_cancelled` (one arm at a time per caster, so no cast id is needed, and none
  exists on the client at arm time). `cast_ms` rides here as well as in the cache: observers pace the circle to a number the server
  chose, and a future haste will vary it per cast. A refused arm leaves the caster UNROOTED and UNARMED and broadcasts nothing.
- **`spell_cast_resolved` carries the RESOLVED AIM** as an explicit tile (an entity target read down to where it stands NOW), because the
  two-step cast took the aim off the wire. It CANNOT be recovered from the beats: they are the UNION of every outcome's tile set with
  nothing marking which contributed which tile, so for Blizzard the farthest beat is a corner of the area rectangle three tiles past the
  aim, and the centroid of the farthest beats is the far edge - both move with the cast angle. Inferring it would place aim-anchored
  visuals wrongly with no error.
- **`spell_hit.splash` is a separate axis from `result`** (resisted / landed / immune says whether the hit got through; splash says which
  part of the footprint it came from, and a splash hit can be any of the three - folding it into the enum would make both unreadable).
  It is on the wire against the cache-first rule because it is PER-APPLICATION, not per-definition: whether a strike was splash depends on
  where it landed relative to that victim on that cast, so nothing static can carry it - do not move it into the cache. Nor can the client
  infer it from the beats (an `emits_beats 0` outcome draws none, a corridor's direct set is its Bresenham path). `spell_hit.element`: 0 is
  Magic; a periodic status tick sends 0 with `spell_id` 0 and there the field is UNREAD - `spell_id`, never the element, says a hit was not
  a spell.
- **`entity_status_effects`** is an explicit, COMPLETE list (not a bitfield), replaced wholesale; an empty list announces an expiry. Each
  entry is 19 bytes: u16 `status_effect_id`, u64 `remaining_ms`, u8 `stacks`, i32 `magnitude`, u32 `tick_ms` (the last two appended by 4.78,
  agreed with the client before either side was written). `remaining_ms` is a DISPLAY HINT for an icon ring, never a timer that decides
  anything: the client holds the last known state until told otherwise. **Time fields are wide on purpose** (`remaining_ms` u64; the ground-field
  `age_ms` / `remaining_ms` and the resurrection offer's time u32): "30 s fits in a u16" is exactly the reasoning that shipped a u16 here and made
  every status past ~65 s report a wrong countdown, silently (4.41). `magnitude` is the APPLIED magnitude exactly as the server holds it - already
  stat-scaled and, on the cast path, cut by tile coverage, never re-derived from the catalogue; a row that authors one never lands below 1, so 0
  means none. `tick_ms` is the tick interval in whole ms, 0 = NOT PERIODIC. A tick rolls [1, magnitude] (`status_tick_roll_min`), so a band
  binds only when BOTH are above 0, and it is the band BEFORE the victim's wards. Both are display hints: nothing client-side may roll, predict
  or schedule a tick from them.
- **`ground_field_appeared` / `_vanished`**: the byte order is the frozen contract (agreed with the client before either side was written;
  `payload_writer` is a flat stream with no padding, so the order is not to be "tidied"); tile coordinates are int16 moved as u16; `remaining_ms`
  is a display hint to size a hold stage (clamp, do not trust) and `caster_id` is presentation only (0 when the caster is gone - a field outlives
  its caster). The appeared payload is 26 bytes and vanished 5.

## 9. entity streaming

- **`entity_appeared`** has a leading kind discriminator: player => `look` + `player_renderer`; creature => `display_id` + `creature_renderer`. The
  unused one is a harmless default (our own internal channel: clarity beats packing). `entity_equipment_updated` carries the COMPLETE new worn set
  (a full replace, the sets are tiny); the owner is not sent it (it already gets `inventory_update`).
- **`entity_status_changed`** carries an entity's MUTABLE identity and pose after first sighting (faction, engagement, criminal count, `combat_stance`,
  `dead`), whole rather than a delta (our own channel; rare; a full set cannot desync), to the streamed `known_ids` set - NOT a geometric test (an update
  naming an entity the receiver was never told about is a bug). `engagement` (the civilian / combatant PvP flag) and `combat_stance` (the peace / combat
  POSE) are two different things called "stance" and change independently. `dead` is the only channel for a corpse: an observer who missed the killing
  `attack_event` never learns of the death, and a revive was once broadcast nowhere. **`entity_facing_changed` is its own message**: turns are frequent
  (up to the throttle rate) while identity changes are rare, and it is not `entity_moved` with an unchanged tile (that would start a walk on the observer).
  `entity_stopped` exists because the move stream carries steps, not stops.
- **`attack_event` echoes the attacker's STANCE** (0 peace, 1 combat): a peace swing is a restrained bow with no weapon to hear, and the client cannot infer it
  (it does not track a remote player's stance and the swing animation may already have ended) - distinct from `hit` (a combat swing in a no-damage zone also
  reports hit 0 and IS a real swing).

## 10. combat, items and vitals

- **Stamina and hunger are private** (`vitals`-style pushes to the owner only): HP has its own channel, SP and hunger have no incremental push otherwise.
- **`inventory_update` is a FULL snapshot**, not a delta (count u16 clamped to `max_inventory_items`): simplest correct while inventories are small and
  changes rare. Dropping: `quantity` is clamped to [1, stack], splits the stack (the source keeps the remainder), and 0 means the whole stack. **Ground items**
  are a per-tile stack ordered by z: only the top (highest z) is rendered and picked up.
- **`ground_item_appeared.owner_id` is the owning OBJECT id (runtime, 0 = nobody) and `owner_protect_until` UTC epoch ms; the wire and the database say owner
  differently, deliberately** (2026-09-16): gamedata stores the owning CHARACTER id and whole Unix seconds and the server translates at send time. An owner
  who is OFFLINE has no object id, so the item goes out with owner 0 while the server still refuses other takers until the window closes - a mismatch of at most
  the owner window (15 s by default), ACCEPTED by the user rather than paid for with a wire change.

## 11. time

- **Clock sync + latency probe**: the client asks for the server's time and the server echoes the request's token, so the client can match the reply and
  measure the round trip; stateless.
- **`world_clock`**: `time_scaled` spans one full cycle in 1/65535 steps (0 = midnight wrap, 32768 about noon). The push is a periodic RESYNC, not the animation
  (`decisions/in-game-screen.md`, the clock's local advance): the server re-sends it on a fixed wall-clock cadence that does not scale with the configured cycle,
  so a client that only applied it would step the sky in jumps. `day_seconds` and `night_seconds` are REAL seconds clamped to u16 (65535, about 18.2 h per phase) on
  the way out, with a server warning on overflow; a zero duration means that phase has no configured length - do not advance locally through it, wait for the next push.
  The four numbers that define what the packet MEANS are `shared/game/day_cycle.h`; they used to be declared twice and agreed only by authorship.
- **Timestamps** (`shared/util/unix_time.h`, standards wave 2026-09-16): every stored timestamp is whole Unix seconds UTC (before that player and gamedata mixed
  seconds and milliseconds column by column, and only a comment said which). The WIRE keeps milliseconds where it always carried them
  (`ground_item_appeared.owner_protect_until`), and the one conversion lives in that header. The types are `std::chrono` time points, not bare integers, so the
  compiler refuses to hand a `sys_seconds` to something wanting milliseconds or a steady-clock reading; the bare int64 exists only at the database column
  (`to_db` / `unix_seconds_from_db`) and the wire field (`to_wire_millis`). Milliseconds survive IN MEMORY only (a cooldown, the `now` a deadline is computed from);
  nothing persisted is a `unix_millis`. **A stored deadline is CEILED to the whole second**, so it never closes a window earlier than its length (a 15 000 ms owner
  window lasts 15 to 16 s, never 14.x): an item that unlocks a moment early is a bug a player sees, one that lingers under a second is not.

## 12. transport

- **Every message records a delivery class** (reliable_ordered today, free on TCP) so the transport can be swapped without touching call sites. A connect is
  NON-BLOCKING so the frame loop never hitches (poll each tick; name resolution is synchronous, so prefer numeric addresses on hot paths).
