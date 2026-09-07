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
// the say bubble's logical geometry + timing (design/plans/completed/chat_system.md)
//============================================================================

// Authored in the client's UI LOGICAL space, like every other chat surface. The bubble is anchored to
// a CHARACTER rather than to the window, so nothing here is measured against ui_width() - the anchor
// resolver hands it a point already mapped into that space.
//
// It is deliberately NOT scaled by ui_scale: it belongs to a character in the world, not to the
// interface, the same reason the HUD and the minimap sit outside it.
// It is a MEASURE-TIME column, applied to the authored (unscaled) widths, so say_bubble_text_scale
// below widens it in step: a message wraps to the same words and gains 25% width rather than 25% more
// rows. Choosing that over re-wrapping at the same drawn column is deliberate - a bubble with no height
// cap that reaches six rows would grow DOWNWARD toward the head as it gained rows, where growing wider
// keeps the block's shape and its distance off the sprite exactly as authored.
inline constexpr int say_bubble_max_width = 210; // the wrap column
// The same 11px face and 13px row pitch the faction log uses: one channel's text at one density. This is
// the AUTHORED pitch and it stays the log's - the drawn pitch is this times the world scale times
// say_bubble_text_scale, so the bubble gets its own density without touching the shared constant (which
// the faction log's row layout reads, and which would silently resize the log).
inline constexpr int say_bubble_line_height = chat_line_height;
// THE BUBBLE'S OWN TEXT SIZE, as a multiple of the authored chat density (user, 2026-09-06: "The chat
// bubble text needs to also increase by 25%"). It multiplies the WORLD scale at draw time and so carries
// the glyphs, the row pitch, the row widths, the plate's padding and its corner radius together - the
// whole block is uniformly 25% bigger, with the same wrap and the same row count.
//
// It has an exact reading as well as a chosen one: world text draws at 1 / camera_zoom = 0.8 at the
// default 1.25 zoom, and 1 / 0.8 = 1.25, so this restores the on-screen size speech had before world
// text became world-scaled - while still shrinking with the world at the far zooms like everything else
// here. A CAST line does not take it (say_bubble_cast_foot_offset's note): it was sized against a live
// Blizzard two hours earlier and is not what was asked to grow.
inline constexpr float say_bubble_text_scale = 1.25f;
// How far above the speaker's FOOT ANCHOR the bottom row sits. The original hung the last line of a
// say message here whatever the sprite was (Client/Game.cpp, DrawChatMsgBox: sY - 65, with the rows
// stacked upward from it), and say only ever comes from a player, so one offset covers every speaker
// - which is also why this does not consult the silhouette: a per-frame art measurement would make
// the text bob with the walk cycle.
//
// 65 -> 81 (x1.25) on 2026-09-06: "the Y offset of the chat bubble needs to decrease by 25% (moving
// up)". NOTE THE SIGN - this is a distance ABOVE the anchor, so the bubble moves up when it GROWS.
inline constexpr int say_bubble_foot_offset = 81;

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

// How far above the caster's FOOT ANCHOR a CAST line's bottom row sits - its OWN lift, deliberately
// not the say bubble's (user, 2026-09-06: "the spell text should sit higher above the player. I
// would say at least 15px more minimum"). A cast is not chat: it shares the say bubble's machinery
// but it competes with the caster's own head AND the rune circle burning over it, neither of which a
// sentence has to clear, so raising say_bubble_foot_offset to fix it would move speech nobody
// complained about (design/plans/spells.md 4.11).
//
// This is a WORLD distance and the user's floor is a SCREEN one, so the two are not the same number:
// world text is multiplied by world_text_scale (1 / camera_zoom = 0.8 at the default 1.25 zoom), so
// 15 screen px is 15 / 0.8 = 18.75 world px of lift and anything less silently under-delivers. The
// extra chosen here is 30 world px = 24 screen px at the default zoom, measured against a live
// Blizzard cast rather than computed: the floor alone still left the text on the rune circle's upper
// arc, and this clears the circle and the head with the line still reading as the caster's own.
//
// It is measured off the say lift AS IT WAS when it was set (65), not off the live constant, because the
// say bubble has since moved for CHAT alone: the +25% text and the +25% lift were asked for the speech
// bubble, and a cast line inheriting them would silently undo a measurement the user signed off on two
// hours earlier. So this stays 95 whatever say_bubble_foot_offset does.
inline constexpr int say_bubble_cast_base_foot_offset = 65;
inline constexpr int say_bubble_cast_extra_lift = 30;
inline constexpr int say_bubble_cast_foot_offset =
	say_bubble_cast_base_foot_offset + say_bubble_cast_extra_lift;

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
// server's spell string stays clean and the renderer states how it reads (design/plans/spells.md 4.11,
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
// (design/plans/completed/chat_system.md, phase 5).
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
	// cast colour, for say_bubble_cast_seconds (design/plans/spells.md 4.11). `spell_name` is already
	// localized (or the raw internal name) and carries NO exclamation - this adds it.
	//
	// It CLEARS whatever that caster is currently saying rather than queueing behind it, exactly as the
	// original did (`_RemoveChatMsgListByObjectID` before both pushes). The queue exists so a sentence is
	// never cut mid-flow, but a cast is time-critical: shown six lines late it is worse than useless, and
	// by then the spell has landed.
	void announce_cast(std::uint32_t caster_id, const std::string& spell_name);
	// Take a CAST line back down early: the wind-up it announced ended without firing (a cancel, a re-arm,
	// a death, a warp - spell_cast_cancelled). The announcement is the wind-up's own chrome, exactly like
	// the rune circle and the charge voice, so it goes with them rather than sitting over a caster who is
	// visibly no longer casting for the rest of say_bubble_cast_seconds.
	//
	// Only CAST lines are removed; anything the same speaker had queued behind one resumes. A no-op for a
	// speaker with nothing up, so it is safe to call on every cancel route without asking first.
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
	// One received message, already wrapped and measured. The text itself is not retained beyond this.
	// `cast` picks the face, the colour and the lifetime - a spell announcement is a different kind of
	// line from speech and the original drew it as one (its own chat type, its own colour, its own
	// timeout), so it is a flag on the message rather than a second bubble system.
	struct bubble_message
	{
		std::vector<say_row> rows;
		bool cast = false;
	};

	// One speaker's queue. The FRONT message is the one being spoken; everything behind it is waiting
	// its turn.
	struct speaker
	{
		std::uint32_t id = 0;
		std::deque<bubble_message> queue;
		double seconds_left = 0.0;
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
	// The atlas that face is DRAWN from at `world_scale`: the same face and logical size, baked at the
	// density the glyphs actually land on, so world-scaled text rasterizes natively instead of being
	// minified out of a screen-density atlas. The reference is the font cache's lazy one - use it and let
	// it go, never store it (font_cache.h).
	[[nodiscard]] font& draw_face_for(bool cast, float world_scale) const;
	// Wraps a message to the bubble column through emoji_text (the same wrap the log uses - there is
	// no second one) and measures each row once. No row cap: the message wraps to whatever it needs.
	[[nodiscard]] std::vector<say_row> wrap_message(const std::string& text, bool cast) const;
	// Puts the front message up. `carry_seconds` is the overshoot from the message that just ended
	// (<= 0), so a long frame does not stretch what follows it.
	void show_front(speaker& who, double carry_seconds);
	[[nodiscard]] speaker& speaker_for(std::uint32_t speaker_id);

	screen_context& m_context;
	std::vector<speaker> m_speakers; // only speakers with something to say; emptied ones are dropped
};

} // namespace hb::client
