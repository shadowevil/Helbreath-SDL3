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
inline constexpr int say_bubble_max_width = 210; // the wrap column
// The same 11px face and 13px row pitch the faction log uses: one channel's text at one density.
inline constexpr int say_bubble_line_height = chat_line_height;
// How far above the speaker's FOOT ANCHOR the bottom row sits. The original hung the last line of a
// say message here whatever the sprite was (Client/Game.cpp, DrawChatMsgBox: sY - 65, with the rows
// stacked upward from it), and say only ever comes from a player, so one offset covers every speaker
// - which is also why this does not consult the silhouette: a per-frame art measurement would make
// the text bob with the walk cycle.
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
	void update(double step_seconds);
	void render(renderer& target, const anchor_resolver& anchor);
	// Every live line belongs to the map being left (a warp, or leaving the world).
	void clear();

private:
	// One received message, already wrapped and measured. The text itself is not retained beyond this.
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
		// Whether the anchor resolved on the LAST rendered frame, so the journal can report the moment
		// it changes instead of once per frame. A bubble that stops drawing is otherwise indistinguishable
		// from one that timed out, and telling those two apart is the whole diagnosis (a missing entity vs
		// an expired line). Starts true: the first frame after a line arrives reports only a real failure.
		bool anchored = true;
	};

	// Wraps a message to the bubble column through emoji_text (the same wrap the log uses - there is
	// no second one) and measures each row once. No row cap: the message wraps to whatever it needs.
	[[nodiscard]] std::vector<say_row> wrap_message(const std::string& text) const;
	// Puts the front message up. `carry_seconds` is the overshoot from the message that just ended
	// (<= 0), so a long frame does not stretch what follows it.
	void show_front(speaker& who, double carry_seconds);
	[[nodiscard]] speaker& speaker_for(std::uint32_t speaker_id);

	screen_context& m_context;
	std::vector<speaker> m_speakers; // only speakers with something to say; emptied ones are dropped
};

} // namespace hb::client
