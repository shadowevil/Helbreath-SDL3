#pragma once

#include "chat_overlay.h" // chat_line_height - the bubble rides the log's row pitch, one chat density

#include "shared/net/protocol.h" // chat_message (the say line off chat_overlay::on_say)

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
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
		// --- geometry + timing (.claude/design/plans/completed/chat_system.md). Authored in UI-logical space,
		// unscaled by ui_scale - the bubble belongs to a world character, not the interface. ---
		static constexpr int say_bubble_max_width = 210; // the wrap column; widens with scale rather than re-wrapping
		// the faction log's own face/pitch at one density; the DRAWN pitch multiplies this by world scale and
		// say_bubble_text_scale, so the bubble gets its own density without touching the shared log constant
		static constexpr int say_bubble_line_height = chat_line_height;
		// the bubble's own text density, multiplying the world scale. Currently a no-op (1.0): a 2026-09-06
		// request to grow it 25% turned out to be graphics_settings.h's zoom-reference bug, since fixed at the
		// boundary - see RATIONALE TO FILE. The hook stays as a separate knob even with nothing to correct.
		static constexpr float say_bubble_text_scale = 1.0f;
		// world px above the speaker's foot anchor the bottom row sits, matching 1999's DrawChatMsgBox (sY-65).
		// Went 65->81->65 chasing the same zoom-reference bug say_bubble_text_scale did - see RATIONALE TO FILE.
		static constexpr int say_bubble_foot_offset = 65;
		// how long one message holds the space over its speaker; no height cap or splitting (segmentation was
		// built and reverted 2026-09-04 - chat_system.md). ~6 rows at say_bubble_max_width covers the 192-byte cap.
		static constexpr double say_bubble_seconds = 6.0;
		// how many messages one speaker may queue; guarantees one bubble per speaker and that nothing typed is
		// silently overwritten before it is read.
		static constexpr std::size_t say_bubble_queue_limit = 6;
		// how long a CAST line holds, matching 1999's DEF_CHATTIMEOUT_C (2000ms) against speech's _A (4000ms) -
		// a cast announcement is stale the moment the spell lands, so it does not linger like a sentence.
		static constexpr double say_bubble_cast_seconds = 2.0;
		// a cast line has no offset of its own - it sits on say_bubble_foot_offset, and the bubble (never the
		// cast line) yields and rises when both are up over one head, by this gap. Replaced a separate
		// cast-foot-offset constant that was guessed three times in one day and wrong each time - see
		// RATIONALE TO FILE for the full reasoning (user, 2026-09-06).
		static constexpr int say_bubble_cast_yield_gap = 3; // world px between the two blocks when both are up
		// the cast line's own text density, the counterpart of say_bubble_text_scale; 0.75 per a direct 25%
		// reduction request (user, 2026-09-06), applied at measure time so a live line is never re-flowed.
		static constexpr float say_bubble_cast_text_scale = 0.75f;

		// --- chrome (user, 2026-09-06: "can we put it in an actual chat bubble? scrim, border and all"). An
		// ADDITION over 1999, which drew text only (Client/Game.cpp:19751) - reuses tooltip_style.h's look
		// rather than a second panel style. SPEECH ONLY: a cast line shares this path but stays bare text,
		// since plating it would change the spell UI as a side effect of a chat request. ---
		// the speech-bubble tail: world px before scale, 2*half+1 wide, narrowing to a 1px apex, drawn as
		// horizontal runs so it steps cleanly at any scale instead of smearing a diagonal
		static constexpr int say_bubble_tail_half_width = 5;
		static constexpr int say_bubble_tail_height = 6;
		// the `!` a cast line ends with - presentation, so it lives here rather than in the stored spell name
		// (spells.md 4.11, matching the original's wsprintf(cTxt, "%s!", ...))
		static constexpr std::string_view say_bubble_cast_suffix = "!";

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

		// THE BUBBLE'S PLATE: the shared TOOLTIP look (tooltip_style.h), sized from the MEASURED wrapped rows
		// with a tail descending to point at the speaker. `scale` is the bubble's density (world scale times
		// say_bubble_text_scale). Edges round to whole logical px and the border stays exactly 1 logical px
		// (never fractional) so the renderer's uniform output scale keeps the chrome pixel-sharp - see
		// RATIONALE TO FILE for why a fractional rect would smear it. The text itself is untouched by this.
		static void draw_bubble_chrome(renderer& target, const std::vector<say_row>& rows, float speaker_center_x,
		                               float text_top, float last_row_top, int line_height, float scale);
#ifdef DEF_CLAUDE_TESTING
		// The joined text of a message, for the agent journal only - a message draws row by row, so the line
		// it came from exists nowhere else once the wrap has run.
		[[nodiscard]] static std::string message_text(const std::vector<say_row>& rows);
#endif

		screen_context& m_context;
		std::vector<speaker> m_speakers; // only speakers with something to say; emptied ones are dropped
	};

} // namespace hb::client
