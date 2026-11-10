#pragma once

#include "chat_item_links.h" // chat_link_book: the one parse of a chat line's links (HB-0844)
#include "chat_message_face.h" // chat_line_height_for - the bubble rides the log's row pitch, one chat message size
#include "rich_text.h"
#include "screen.h"

#include "shared/net/protocol.h" // chat_message (the say line off chat_overlay::m_on_say)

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

	// One wrapped row and the width it measured, so centring is a subtraction at draw time (sect. 14).
	struct say_row
	{
		std::string text;     // the row as it reads, markup gone (the journal)
		rich_text::row runs;  // HB-0481: the styled runs, measured at the logical density
		int width = 0;
	};

	//============================================================================
	// the director
	//============================================================================

	// The overhead say bubbles (plans/completed/chat_system.md phase 5): queued and aged per speaker, never
	// retained. Drawn in the world pass, so the HUD and dialogs clip a bubble rather than nudge it.
	class say_bubbles
	{
	public:
		explicit say_bubbles(screen_context& context);

		// HB-0844: speech shows an item link as its name, parsed through the chat's one link book (null = plain)
		void set_links(const chat_link_book* links)
		{
			m_links = links;
		}

		// A speaker's centre x and foot y this frame, in UI-logical units; false when the entity is unknown
		// (nothing draws, but the line keeps ageing).
		using anchor_resolver =
			std::function<bool(std::uint32_t speaker_id, float& center_x, float& foot_y)>;

		// one say line, straight off chat_overlay::m_on_say (faction lines never reach here)
		void speak(const hb::shared::net::chat_message& line);

		// A cast announcement (spells.md 4.11): the localized name plus `!`, in its own slot and clock beside
		// the speech queue, so neither cancels the other (user, 2026-09-06). A second one replaces the first.
		void announce_cast(std::uint32_t caster_id, const std::string& spell_name);
		// takes the cast line down when its wind-up ends unfired; speech is untouched, and a no-op is safe
		void clear_cast(std::uint32_t caster_id);
		void update(double step_seconds);
		// `world_scale` is in_game_screen::world_text_scale: the bubble is a world object, so every offset and
		// glyph rides it, rasterized crisp at that density
		void render(renderer& target, const anchor_resolver& anchor, float world_scale);
		// every live line belongs to the map being left (a warp, or leaving the world)
		void clear();

	private:
		// geometry and timing (chat_system.md), in UI-logical space and not ui-scaled: the bubble is the world's
		static constexpr double full_alpha = 1.0; // a bubble fades by its plate, never its runs
		static constexpr int say_bubble_max_width = 210; // the wrap column; widens with scale rather than re-wrapping
		// a cast line's pitch at one density (the stock chat pitch; speech rides the live chat face's own pitch); the
		// drawn pitch multiplies in the world and text scales
		static constexpr int say_bubble_cast_line_height = chat_line_height;
		// the bubble's own text density on top of the world scale: a no-op knob (see decisions/display-scaling.md)
		static constexpr float say_bubble_text_scale = 1.0f;
		// world px above the foot the bottom row sits: 1999's DrawChatMsgBox sY-65 (see decisions/display-scaling.md)
		static constexpr int say_bubble_foot_offset = 65;
		// how long one message holds; no height cap (~6 rows cover the 192-byte cap; chat_system.md)
		static constexpr double say_bubble_seconds = 6.0;
		// the floor on window pixels per UI pixel, so a degenerate presentation cannot divide the anchor snap by 0
		static constexpr float min_window_pixels_per_ui_pixel = 0.001f;
		// messages one speaker may queue: one bubble each, nothing typed overwritten before it is read
		static constexpr std::size_t say_bubble_queue_limit = 6;
		// a cast line's hold, 1999's DEF_CHATTIMEOUT_C (2000ms) against speech's 4000ms
		static constexpr double say_bubble_cast_seconds = 2.0;
		// world px between the cast line and the bubble that yields above it (see decisions/display-scaling.md)
		static constexpr int say_bubble_cast_yield_gap = 3;
		// the cast line's text density (user, 2026-09-06: 25% smaller), applied at measure time
		static constexpr float say_bubble_cast_text_scale = 0.75f;

		// chrome: speech only, in the tooltip look (user, 2026-09-06; 1999 drew bare text). The tail is world px
		// before scale, 2*half+1 wide to a 1px apex, drawn as horizontal runs so it steps cleanly.
		static constexpr int say_bubble_tail_half_width = 5;
		static constexpr int say_bubble_tail_height = 6;
		// the `!` a cast line ends with: presentation, never the stored name (spells.md 4.11)
		static constexpr std::string_view say_bubble_cast_suffix = "!";

		// one received speech message, wrapped and measured; the typed source is kept for a chat font change (HB-0610)
		struct bubble_message
		{
			std::vector<say_row> rows;
			std::string source;
		};

		// one speaker: the front of the queue is being spoken, the cast line has its own slot and clock
		struct speaker
		{
			std::uint32_t id = 0;
			std::deque<bubble_message> queue;
			double seconds_left = 0.0;
			std::vector<say_row> cast_rows; // empty = not announcing anything
			double cast_seconds_left = 0.0;
			// whether the anchor resolved last frame, so the journal reports the change (lost vs expired)
			bool anchored = true;
		};

		// the face a message is measured in: the label face for speech, black_chancery for a cast (4.26)
		[[nodiscard]] font& face_for(bool cast) const;
		// that face at the same logical size, baked at `glyph_scale` (world times channel scale); a font cache
		// reference, never stored (font_cache.h)
		[[nodiscard]] font& draw_face_for(bool cast, float glyph_scale) const;
		// wraps to the bubble column through rich_text (the log's own layout) and measures each row once
		[[nodiscard]] std::vector<say_row> wrap_message(const std::string& text, bool cast) const;
		// HB-0610: a changed chat font offset re-wraps every queued speech message once (casts keep the combat face)
		void sync_face();
		// puts the front message up; `carry_seconds` (<= 0) is the last one's overshoot
		void show_front(speaker& who, double carry_seconds);
		[[nodiscard]] speaker& speaker_for(std::uint32_t speaker_id);
		[[nodiscard]] std::vector<speaker>::iterator find_speaker(std::uint32_t speaker_id);

		// a block's drawn density, one expression so glyphs, pitch, widths and plate always agree
		[[nodiscard]] static float glyph_scale_for(bool cast, float world_scale)
		{
			return world_scale * (cast ? say_bubble_cast_text_scale : say_bubble_text_scale);
		}

		// how far a block reaches below its last row's top, measured off the live face, so two stack cleanly
		[[nodiscard]] float block_depth_below(bool cast, float world_scale) const;

		// Draws one block, its last row's top pinned at `last_row_top`, stacking upward as 1999 did. A cast
		// line stays bare text, no plate (spells.md 4.43).
		void draw_block(renderer& target, const std::vector<say_row>& rows, bool cast, float center_x,
		                float last_row_top, float world_scale, font& emoji_face) const;

		// the bubble's plate in the tooltip look, with a tail to the speaker; edges round to whole logical px
		// and the border stays 1 logical px, so the chrome stays pixel-sharp
		static void draw_bubble_chrome(renderer& target, const std::vector<say_row>& rows, float speaker_center_x,
		                               float text_top, float last_row_top, int line_height, float scale);
#ifdef DEF_CLAUDE_TESTING
		// a message's joined text, for the agent journal only
		[[nodiscard]] static std::string message_text(const std::vector<say_row>& rows);
#endif

		screen_context& m_context;
		const chat_link_book* m_links = nullptr;
		std::uint64_t m_links_revision = 0; // the book's revision the queued speech was wrapped at
		int m_face_offset = chat_font_offset_default; // the chat font offset the queued speech is wrapped for
		std::vector<speaker> m_speakers; // only speakers with something to say; emptied ones are dropped
	};

} // namespace hb::client
