#pragma once

#include "chat_overlay.h" // chat_line_height - the bubble rides the log's row pitch, one chat density

#include "shared/net/protocol.h" // chat_message (the say line off chat_overlay::on_say)

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace hb::client
{

	//============================================================================
	// the say bubble's logical geometry + timing (.claude/design/plans/completed/chat_system.md)
	//============================================================================

	// Authored in the client's UI LOGICAL space, like every other chat surface. The bubble is anchored to
	// a CHARACTER rather than to the window, so nothing here is measured against ui_width() - the anchor
	// resolver hands it a point already mapped into that space.
	//
	// It is deliberately NOT scaled by ui_scale: it belongs to a character in the world, not to the
	// interface, the same reason the HUD and the minimap sit outside it.
	// It is a MEASURE-TIME column, applied to the authored (unscaled) widths, so every scale the block
	// picks up at draw time - the world scale, say_bubble_text_scale - widens it in step: a message wraps to
	// the same words and gains width rather than gaining rows. Choosing that over re-wrapping at the same
	// drawn column is deliberate - a bubble with no height cap that reaches six rows would grow DOWNWARD
	// toward the head as it gained rows, where growing wider keeps the block's shape and its distance off
	// the sprite exactly as authored.
	inline constexpr int say_bubble_max_width = 210; // the wrap column
	// The same 11px face and 13px row pitch the faction log uses: one channel's text at one density. This is
	// the AUTHORED pitch and it stays the log's - the drawn pitch is this times the world scale times
	// say_bubble_text_scale, so the bubble gets its own density without touching the shared constant (which
	// the faction log's row layout reads, and which would silently resize the log).
	inline constexpr int say_bubble_line_height = chat_line_height;
	// THE BUBBLE'S OWN TEXT SIZE, as a multiple of the authored chat density. It multiplies the WORLD scale
	// at draw time and so carries the glyphs, the row pitch, the row widths, the plate's padding and its
	// corner radius together - the whole block scales uniformly, with the same wrap and the same row count.
	//
	// IT IS 1.0 AND DOES NOTHING, deliberately. It was briefly 1.25 for "The chat bubble text needs to also
	// increase by 25%" (user, 2026-09-06), but that 25% was never about the bubble: world_text_scale used to
	// return 1/zoom = 0.8 at the default, so speech - and every other world label - was drawing 20% under its
	// authored size, and 1 / 0.8 = 1.25 exactly. The reference point has since moved to the default zoom
	// (graphics_settings.h), which hands the 25% back to all of them at once, so keeping it here would
	// double-scale the bubble to 156%. The hook stays because a bubble-only density really is a separate
	// knob from the world's - it just currently has nothing to correct.
	inline constexpr float say_bubble_text_scale = 1.0f;
	// How far above the speaker's FOOT ANCHOR the bottom row sits. The original hung the last line of a
	// say message here whatever the sprite was (Client/Game.cpp, DrawChatMsgBox: sY - 65, with the rows
	// stacked upward from it), and say only ever comes from a player, so one offset covers every speaker
	// - which is also why this does not consult the silhouette: a per-frame art measurement would make
	// the text bob with the walk cycle.
	//
	// It went 65 -> 81 (x1.25) on 2026-09-06 for "the Y offset of the chat bubble needs to decrease by 25%
	// (moving up)" and is back at the original's own 65: the bubble sat low because world_text_scale
	// returned 0.8 at the default zoom, which pulled a 65px lift down to 52 on screen. That is fixed at the
	// boundary now (graphics_settings.h), so 65 world px draws as 65 screen px at the default - exactly where
	// DrawChatMsgBox put it - and 81 would overshoot by the same 25% twice.
	inline constexpr int say_bubble_foot_offset = 65;

	// How long ONE message holds the space over its speaker's head. There is NO height cap and no
	// splitting: a message is shown whole, once, for this long, however many rows it wrapped to (the
	// 192-byte input cap is the only ceiling the bubble needs - it reaches about six rows at this
	// column). Segmentation was built and then reverted 2026-09-04 after the user read a full-length
	// bubble in the world and found it fine, so the problem it solved does not exist.
	inline constexpr double say_bubble_seconds = 6.0;

	// How many messages one speaker may have waiting. Messages QUEUE rather than cut in, and the queue
	// outlived segmentation on its own merits: it is what guarantees ONE bubble per speaker at a time,
	// which matters more now that a message can be six rows tall - two blocks of text over one head
	// would otherwise overlap or stack into a column. It also means nothing is said unseen, since a
	// second line typed over a live one would otherwise erase a message nobody had read.
	inline constexpr std::size_t say_bubble_queue_limit = 6;

	// How long a CAST line holds the space over its caster's head. Shorter than a say line, and measured
	// rather than chosen: the original filed a spell name as chat type 41, which its own timeout table
	// retired at DEF_CHATTIMEOUT_C = 2000 ms against DEF_CHATTIMEOUT_A = 4000 ms for speech
	// (Client/Game.cpp ReleaseTimeoverChatMsg, Game.h:86-88). A cast announcement is time-critical and
	// stale the moment the spell lands, so it does not linger like a sentence.
	inline constexpr double say_bubble_cast_seconds = 2.0;

	// THE CAST LINE HAS NO OFFSET OF ITS OWN - IT SITS WHERE THE SAY BUBBLE SITS, on say_bubble_foot_offset
	// (user, 2026-09-06: "It now sits on the players head instead of where the chat bubble would sit").
	//
	// This replaced a separate say_bubble_cast_foot_offset that had been guessed at three times in one day
	// (95, then 48, then 60) and was wrong each time, because the requirement was never a POSITION - it is a
	// RELATIONSHIP. One overhead line has one home; expressing it as a second constant only guarantees the
	// two drift apart the next time either is looked at. There is nothing left to tune here: move
	// say_bubble_foot_offset and the spell name moves with it, which is the whole point.
	//
	// WHAT HAPPENS WHEN A CASTER IS ALSO SPEAKING is the other half of the rule (user, same message): "Chat
	// bubbles take priority and remain on top of spell names". The two now co-exist over one head - see
	// say_bubbles::announce_cast, which used to clear the speaker outright - and THE BUBBLE IS THE ONE THAT
	// MOVES, rising to sit above the spell name rather than displacing it downward. Three reasons, and the
	// alternative was genuinely open (the spell name could have been pushed down instead):
	//   - "remain ON TOP OF spell names" is then literally what is drawn.
	//   - Pushing the spell name down puts it back on the caster's hat, which is the exact complaint that
	//     produced this rule. Something has to yield and the sprite is directly below.
	//   - A bubble ALREADY grows upward as it gains rows, so rising is its own natural direction: a six-row
	//     message moves further from the spell name, never toward it. Pushing the name down instead would
	//     have had to clear a block whose height is not known until it is wrapped.
	// A displaced bubble is also the transient case - a cast line lives say_bubble_cast_seconds (2s) against
	// speech's 6 - so the bubble is back in its usual place well before the message ends.
	inline constexpr int say_bubble_cast_yield_gap = 3; // world px between the two blocks when both are up

	// THE CAST LINE'S OWN TEXT SIZE, as a multiple of the authored chat density - the exact counterpart of
	// say_bubble_text_scale for speech. It multiplies the WORLD scale at draw time, so it carries the glyph
	// atlas, the row pitch and the row widths together and the line scales uniformly; the wrap column is
	// applied at MEASURE time, so this never re-flows a live line into more rows.
	//
	// 0.75 for "reduce the size by 25%" (user, 2026-09-06). The cast line took the world scale BARE until
	// then, so this is the first thing that has ever scaled it on its own - the 25% is off its authored
	// size, not off some earlier correction, and there is nothing here compensating for a zoom the boundary
	// already handles. SIZE survived the position rewrite above: the user accepted it and only the lift was
	// ever in question.
	inline constexpr float say_bubble_cast_text_scale = 0.75f;

	//============================================================================
	// the bubble's chrome (user, 2026-09-06: "can we put it in an actual chat bubble? scrim, border and all")
	//============================================================================

	// An ADDITION, not a restoration: the 1999 CGame::DrawChatMsgBox drew text only, with no plate, no
	// border and no tail despite the name (Client/Game.cpp:19751). The look is the SHARED tooltip's - the
	// user asked to "reuse the tooltip design" - so every colour, the padding and the radius come from
	// tooltip_style.h rather than from a second panel style invented here, and the plate itself is drawn
	// with the kit's own fill_rounded_rect / stroke_rounded_rect_open_bottom (content_box.h).
	//
	// SPEECH ONLY. A cast announcement shares this path via the `cast` flag and stays BARE text: it is not
	// speech, it is already the loudest thing over a caster's head, and plating it would change the spell UI
	// as a side effect of a chat request.

	// The tail that points at the speaker - the one piece of geometry the tooltip does not already own.
	// World px before the scale, like every other measurement here. The mouth is 2 x half + 1 px wide and
	// the triangle narrows to a single-pixel apex over its height, drawn as horizontal runs so it steps
	// cleanly at any scale instead of smearing a diagonal.
	inline constexpr int say_bubble_tail_half_width = 5;
	inline constexpr int say_bubble_tail_height = 6;

	// The `!` a cast line ends with. PRESENTATION, and it belongs here rather than to the stored name: the
	// server's spell string stays clean and the renderer states how it reads (.claude/design/plans/spells.md 4.11,
	// matching the original's `wsprintf(cTxt, "%s!", ...)`).
	inline constexpr std::string_view say_bubble_cast_suffix = "!";

	//============================================================================
	// the composed bubble
	//============================================================================

	// One wrapped row and the width it measured, so centring a row is a subtraction at draw time rather
	// than a measure per frame (coding_standards.md sect. 14).
	struct say_row
	{
		std::string text;
		int width = 0;
	};

	//============================================================================
	// the director
	//============================================================================

	// The overhead SAY bubbles: what each visible speaker is saying right now, queued and aged
	// (.claude/design/plans/completed/chat_system.md, phase 5).
	//
	// Owned by in_game_screen, which hangs it off chat_overlay::on_say (say lines never enter the faction
	// log) and draws it in the WORLD pass - below the chat overlay, the action bar, the HUD, the minimap
	// and every dialog window, so a player who walks their own speech under the chrome sees it clipped by
	// whatever draws over it rather than nudged out of the way.
	//
	// Nothing is retained: a say line exists for its seconds and is gone. There is no store here on
	// purpose - the history dialog is deferred, and it will add one underneath rather than find a
	// half-built one.
	class say_bubbles
	{
	public:
		explicit say_bubbles(screen_context& context);

		// Where a speaker's bubble hangs THIS FRAME: the horizontal centre and the FOOT anchor y of its
		// sprite, both in UI-logical units. Returns false when the viewer does not know that entity, and
		// then nothing is drawn - the line still ages, so a speaker who walks back into view finishes
		// whatever is left of it rather than replaying it.
		using anchor_resolver =
			std::function<bool(std::uint32_t speaker_id, float& center_x, float& foot_y)>;

		// One say line, straight off chat_overlay::on_say. Faction lines never reach here.
		void speak(const hb::shared::net::chat_message& line);

		// A CAST announcement over `caster_id`: the spell's name plus `!`, in the calligraphic face and the
		// cast colour, for say_bubble_cast_seconds (.claude/design/plans/spells.md 4.11). `spell_name` is already
		// localized (or the raw internal name) and carries NO exclamation - this adds it.
		//
		// IT NO LONGER TOUCHES THE SAY QUEUE. Until 2026-09-06 this cleared the speaker outright, ported from
		// the original's `_RemoveChatMsgListByObjectID` before both pushes: one queue held both kinds of line,
		// so a time-critical announcement could only be made punctual by throwing the speech away. The user
		// then asked for the opposite ("Chat bubbles take priority and remain on top of spell names"), which
		// is only expressible if the two can be up AT ONCE - so the cast line now has its own slot and its own
		// clock beside the queue, and neither cancels the other. The original's concern is still met: a cast
		// never waits behind six sentences, because it never enters the queue at all.
		//
		// A second announcement replaces the first - one caster is casting one spell.
		void announce_cast(std::uint32_t caster_id, const std::string& spell_name);
		// Take a CAST line back down early: the wind-up it announced ended without firing (a cancel, a re-arm,
		// a death, a warp - spell_cast_cancelled). The announcement is the wind-up's own chrome, exactly like
		// the rune circle and the charge voice, so it goes with them rather than sitting over a caster who is
		// visibly no longer casting for the rest of say_bubble_cast_seconds.
		//
		// Only the CAST slot is emptied; the speaker's speech is untouched and simply drops back to its own
		// undisplaced position. A no-op for a speaker with nothing up, so it is safe to call on every cancel
		// route without asking first.
		void clear_cast(std::uint32_t caster_id);
		void update(double step_seconds);
		// `world_scale` is the world's own UI-px-per-world-px factor (in_game_screen::world_text_scale). The
		// bubble is a WORLD OBJECT: every offset and every glyph above rides it, so a speaker who is drawn
		// half-size at the far zoom carries speech half the size, sitting the same distance over their head
		// in WORLD terms. The glyphs still rasterize in the crisp UI pass at the density this scale lands on,
		// so world behaviour costs no sharpness.
		void render(renderer& target, const anchor_resolver& anchor, float world_scale);
		// Every live line belongs to the map being left (a warp, or leaving the world).
		void clear();

	private:
		// One received SPEECH message, already wrapped and measured. The text itself is not retained beyond
		// this. It used to carry a `cast` flag, because both kinds of line shared one queue; the cast line now
		// has a slot of its own on the speaker, so the queue is speech and nothing else and the flag has
		// nothing left to say.
		struct bubble_message
		{
			std::vector<say_row> rows;
		};

		// One speaker's queue. The FRONT message is the one being spoken; everything behind it is waiting
		// its turn.
		struct speaker
		{
			std::uint32_t id = 0;
			std::deque<bubble_message> queue;
			double seconds_left = 0.0;
			// THE CAST LINE, beside the queue rather than in it. Two independent lines over one head: they are
			// aged on separate clocks (2s against 6s), neither retires the other, and `cast_rows` being empty
			// is the whole of "this caster is not announcing anything". Keeping it out of the deque is what
			// makes "a bubble outranks a spell name" expressible at all - a queue can only ever show its front.
			std::vector<say_row> cast_rows;
			double cast_seconds_left = 0.0;
			// Whether the anchor resolved on the LAST rendered frame, so the journal can report the moment
			// it changes instead of once per frame. A bubble that stops drawing is otherwise indistinguishable
			// from one that timed out, and telling those two apart is the whole diagnosis (a missing entity vs
			// an expired line). Starts true: the first frame after a line arrives reports only a real failure.
			bool anchored = true;
		};

		// The face a message is MEASURED in: the label face for speech, the calligraphic one (black_chancery,
		// 4.26) for a cast. One accessor so the wrap and the draw can never disagree about which face the
		// widths came from. Metrics are logical whatever density an atlas was baked at, so draw_face_for below
		// can hand back a different atlas of the same face without moving a single row.
		[[nodiscard]] font& face_for(bool cast) const;
		// The atlas that face is DRAWN from at `glyph_scale`: the same face and logical size, baked at the
		// density the glyphs actually land on, so world-scaled text rasterizes natively instead of being
		// minified out of a screen-density atlas. `glyph_scale` is the world scale times the channel's own
		// text scale, NOT the world scale bare - a cast at 0.75 must rasterize at 0.75, not be minified from
		// a 1.0 atlas. The reference is the font cache's lazy one - use it and let it go, never store it
		// (font_cache.h).
		[[nodiscard]] font& draw_face_for(bool cast, float glyph_scale) const;
		// Wraps a message to the bubble column through emoji_text (the same wrap the log uses - there is
		// no second one) and measures each row once. No row cap: the message wraps to whatever it needs.
		[[nodiscard]] std::vector<say_row> wrap_message(const std::string& text, bool cast) const;
		// Puts the front message up. `carry_seconds` is the overshoot from the message that just ended
		// (<= 0), so a long frame does not stretch what follows it.
		void show_front(speaker& who, double carry_seconds);
		[[nodiscard]] speaker& speaker_for(std::uint32_t speaker_id);

		// A block's DRAWN density: the world scale times whichever channel's own text scale applies. One
		// expression, so the glyph atlas, the row pitch, the row widths and the plate can never be resolved
		// at three different sizes.
		[[nodiscard]] static float glyph_scale_for(bool cast, float world_scale)
		{
			return world_scale * (cast ? say_bubble_cast_text_scale : say_bubble_text_scale);
		}

		// How far a block reaches BELOW its own last row's top, in drawn UI px. For a CAST line that is just
		// the row's line box, because it has no chrome; for a SAY bubble it is the line box plus the plate's
		// bottom padding plus the tail that hangs under it. This is the number that stacks two blocks over one
		// head without them touching, and it is asked of the live face rather than assumed from the authored
		// pitch so a descender or a changed face cannot quietly push one into the other.
		[[nodiscard]] float block_depth_below(bool cast, float world_scale) const;

		// Draw ONE block of overhead text - a say bubble or a cast line - with its LAST row's top pinned at
		// `last_row_top` and the rest stacked UPWARD from it, exactly as the original stacked its lines. One
		// function for both because everything below the position is shared (the face, the emoji-aware
		// shadowed draw, the row pitch, the centring); only `cast` picks the face, the colour and whether the
		// plate is drawn at all.
		//
		// A CAST LINE STAYS BARE - no plate, no border, no tail. That is deliberate (.claude/design/plans/spells.md
		// 4.43): it is not speech, it is already the loudest thing over a caster's head, and plating it would
		// change the spell UI as a side effect of a chat request.
		void draw_block(renderer& target, const std::vector<say_row>& rows, bool cast, float center_x,
		                float last_row_top, float world_scale, font& emoji_face) const;

		screen_context& m_context;
		std::vector<speaker> m_speakers; // only speakers with something to say; emptied ones are dropped
	};

} // namespace hb::client
