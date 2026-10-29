# overhead say bubbles and cast announcements: why they are built the way they are (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. Rationale moved out of `say_bubbles.h` /
`say_bubbles.cpp` comments by the 2026-09-30 wave 3 sweep (batch w3c3, HB-0168). The design record (queue, 6 s, no
segmentation, scale-agnostic, draw order under the chrome) is `plans/completed/chat_system.md`, "the say bubble"; the cast
name is `plans/partial/spells.md` 4.11 and 4.26; the tuning history of the constants (`say_bubble_text_scale`,
`say_bubble_foot_offset`, `say_bubble_cast_yield_gap`) is `display-scaling.md`, "say bubbles and the world text scale".
Only what those do not say is here. Size assessment (documentation_standards sect. 1): KEPT WHOLE, about 9.5 KB; one
subject, read whole before touching `say_bubbles.*`._

## two lines over one head: the speech queue and the cast slot

- **A cast line has its own SLOT and its own CLOCK beside the speech queue; neither cancels the other.** 1999 cleared the
  speaker's chat list (`_RemoveChatMsgListByObjectID`) before pushing a cast name, because one list held both and a
  time-critical announcement could only be made punctual by throwing the speech away (`spells.md` 4.11 point 3 flagged
  that for a decision). Until 2026-09-06 the port did the same. The user then asked for the opposite ("Chat bubbles take
  priority and remain on top of spell names"), which is only expressible if the two can be up AT ONCE, and a queue can
  only ever show its front - so the cast line left the deque. The original's concern is still met: a cast never waits
  behind six sentences because it is never in the queue. A second announcement REPLACES the first (one caster is casting
  one spell). The queue is speech and nothing else now, and `cast_rows` empty is the whole of "this caster is not
  announcing".
- **Two independent clocks**: a cast line holds 2 s (1999's `DEF_CHATTIMEOUT_C` 2000 ms; speech there was 4000 ms, ours is
  6 s), because an announcement is stale the moment the spell lands and must not linger like a sentence; the sentence
  stays for as long as a sentence takes to read. The pair is legible because neither ages the other.
- **Clearing the cast slot on cancel** (`clear_cast`, from every `spell_cast_cancelled` route: a cancel, a re-arm, a death,
  a warp): the announcement is the wind-up's own chrome, like the rune circle and the charge voice, so it goes with them
  rather than sitting over a caster who is visibly no longer casting. ONLY the cast slot is emptied; the speech was never
  interrupted, so there is nothing to resume - a bubble that was riding above the cast line simply settles back to its own
  place the next frame. A no-op for a speaker with nothing up, so every cancel route calls it without asking.
- **One home for an overhead line**: `say_bubble_foot_offset`, and whichever block is alone takes it. The lift is a WORLD
  distance, so it holds over the head at any zoom. **When both are up the bubble yields the home and rises**: the spell
  name keeps the spot clear of the head and the bubble stacks above it by the cast row's own depth, the gap, and the
  bubble's own chrome depth - measured off the live faces, never assumed, so a descender or a swapped face cannot push one
  block into the other. A multi-row bubble needs nothing extra: it grows UPWARD from there, away from the spell name.
- **When a speaker's queue overflows, the unit dropped is a WHOLE MESSAGE and never the one being spoken.** Nobody ever
  sees half a sentence, and cutting the front mid-flow is exactly that, so the oldest message that has NOT started goes
  (the front only when nothing is being spoken). A long frame can retire more than one message, so the overshoot is carried
  into the next message's clock rather than dropped: the spec fixes the seconds a message costs, not when it starts.
- **The system retains nothing**: a say line exists for its seconds and is gone (faction lines never reach here). There is
  no store on purpose; the history dialog is deferred and will add one underneath rather than find a half-built one.
- **The anchor can be unknown** (the viewer does not know the entity): nothing draws, but the line keeps ageing, so a
  speaker who walks back into view finishes what is left instead of replaying it. The journal reports the anchor's
  resolved-or-not state on the EDGE, never per frame, because a bubble that stops drawing is otherwise indistinguishable
  from one that timed out and telling those apart (a missing entity against an expired line) is the whole diagnosis;
  one bool per speaker, starting true so the first frame reports only a real failure.

## the look

- **The chrome is an ADDITION over 1999, which drew bare text** (`Client/Game.cpp:19751`; user, 2026-09-06: "can we put it
  in an actual chat bubble? scrim, border and all"). It reuses `tooltip_style.h`'s look rather than a second panel style.
  **SPEECH ONLY**: a cast line shares the path but stays bare (no plate, border or tail), because it is not speech, it is
  already the loudest thing over a caster's head, and plating it would change the spell UI as a side effect of a chat
  request (`plans/partial/spells.md` 4.43). The cast line takes `black_chancery` (4.26) and its own text density, 0.75 of the
  world scale (user, 2026-09-06, a direct 25% reduction), applied at MEASURE time so a live line is never re-flowed.
- **Everything the block is made of reads ONE density**: the world scale times whichever channel's own text scale applies
  (speech 1.0, cast 0.75). The glyph atlas, the row pitch, the row widths and the plate's padding, radius and tail are a
  single uniform scale of the authored layout, so they cannot resolve at three different sizes and text cannot outgrow its
  own chrome. The draw atlas is the SAME face and logical size baked at the density the glyphs actually land on, so
  world-scaled text is rasterized natively instead of minified out of a screen-density atlas; the glyph scale is the world
  scale times the channel's scale, NOT the world scale bare (a cast at 0.75 must rasterize at 0.75). The camera zoom takes
  five discrete values and each channel folds in one constant, so this mints at most five sizes per face and the font
  cache's LRU carries them. The reference is used and dropped, never stored (`font_cache.h`). The bubbles draw outside every
  scale scope, so the pinned screen-density colour-emoji binding is exactly the atlas they want.
- **Widths are measured ONCE at the authored (unscaled) size**, through the emoji-aware measure, and the atlas reports
  metrics in the same LOGICAL units, so a zoom change never re-wraps a live bubble. That makes the bubble's COLUMN a world
  measurement too: the wrap is fixed in world terms and the whole block shrinks, rather than text re-flowing every time the
  camera moves. The column is applied at measure time, so a bigger face widens the block and never adds rows.
- **The LAST row is pinned and the block grows UPWARD from it**, as 1999 stacked its lines, so a one-row line and a
  six-row one sit at the same height over the sprite instead of the block sliding down as it shortens. The block's reach
  below its last row is asked of the live face (the line box for a cast; the line box plus the plate's bottom padding plus
  the tail for a bubble), which is what lets two blocks stack without touching.
- **Text colour and shadow**: the channel's one colour over the original three-offset shadow; the shadow is kept even on
  the plate because it is what holds the glyph edges apart from the scrim as well as from the world. An authored
  `:shortcode:` draws as its own colour glyph and takes neither (`emoji_text.h`).

## the plate and its tail (`draw_bubble_chrome`)

- **Crispness is the one thing deliberately NOT world-scaled.** The plate's SIZE and POSITION are world measurements, but
  its EDGES round to whole logical px and its border stays exactly 1 logical px, never a fractional 0.8 of one. The
  renderer presents the logical view to the window at a uniform scale (2x at the default 1280x960), so a whole-logical
  edge is a whole OUTPUT pixel and the border, the corner steps and the tail's steps stay pixel-sharp; a fractional rect
  or stroke would put the same chrome half on two pixels and smear the pixel-art edge the look depends on. The text is
  untouched (it keeps float positions and its density-matched atlas). The two edges round independently and the extents
  are derived FROM them, so a plate cannot gain or lose a pixel of width as its speaker slides across the view. The
  bottom is the last row's whole LINE BOX, not the row pitch: a descender hangs below the pitch and would sit on the
  border.
- **The tail tracks the SPEAKER, not the plate's centre.** The two coincide today (nothing shifts the block sideways);
  writing it this way keeps the tail on the character if an edge clamp is ever added. It is clamped inside the STRAIGHT
  part of the bottom edge so the mouth never opens into a rounded corner, and a plate too narrow to carry a mouth keeps its
  outline whole rather than losing its bottom edge.
- **The tail is drawn as horizontal runs BELOW the plate**, never overlapping it, so the translucent fill blends once
  rather than twice and the tail cannot read as a darker patch off a lighter box; it steps cleanly at any scale instead of
  smearing a diagonal. The body's outline is drawn LAST and OPENED at the mouth
  (`stroke_rounded_rect_open_bottom`, `content_box.h`; the two posts stay, only the span between them goes), so no line
  crosses where the tail joins and the two read as one shape.
