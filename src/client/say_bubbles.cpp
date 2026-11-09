#include "say_bubbles.h"

#include "content_box.h"        // fill_rounded_rect / stroke_rounded_rect_open_bottom - the kit's chrome
#include "font.h"
#include "ui_math.h" // scaled_length, with_alpha
#include "font_cache.h"        // font_face - the face a world-scaled atlas is resolved from
#include "game_settings.h"     // chat_font_offset (HB-0610)
#include "graphics_settings.h" // min_world_text_scale - the world-text rule's own floor
#include "tooltip_style.h"     // the ONE tooltip look the bubble's plate is drawn in
#include "ui_colors.h"

#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_journal.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>

namespace hb::client
{

#ifdef DEF_CLAUDE_TESTING
	std::string say_bubbles::message_text(const std::vector<say_row>& rows)
	{
		std::string joined;
		for (const say_row& row : rows)
		{
			if (!joined.empty())
			{
				joined += ' ';
			}
			joined += row.text;
		}
		return joined;
	}
#endif

	void say_bubbles::draw_bubble_chrome(renderer& target, const std::vector<say_row>& rows,
	                                     float speaker_center_x, float text_top, float last_row_top,
	                                     int line_height, float scale)
	{
		int widest = 0;
		for (const say_row& row : rows)
		{
			widest = std::max(widest, row.width);
		}
		if (widest <= 0)
		{
			return; // nothing measurable to wrap a plate around
		}
		const float half_text = static_cast<float>(widest) * scale / 2.0f;
		const float pad_x = static_cast<float>(tooltip_style::pad_x) * scale;
		const float pad_y = static_cast<float>(tooltip_style::pad_y) * scale;
		// both edges round independently, so a plate never gains or loses a pixel as its speaker moves
		const int left = static_cast<int>(std::lround(speaker_center_x - half_text - pad_x));
		const int right = static_cast<int>(std::lround(speaker_center_x + half_text + pad_x));
		const int top = static_cast<int>(std::lround(text_top - pad_y));
		// the last row's whole line box, not the pitch, so a descender clears the border
		const int bottom = static_cast<int>(
			std::lround(last_row_top + static_cast<float>(line_height) * scale + pad_y));
		const rect plate{left, top, right - left, bottom - top};
		if (plate.width <= 0 || plate.height <= 0)
		{
			return;
		}
		const int radius = scaled_length(ui_corner_radius_tooltip, scale);
		const int tail_half = scaled_length(say_bubble_tail_half_width, scale);
		const int tail_height = scaled_length(say_bubble_tail_height, scale);
		// the tail tracks the speaker, not the plate's centre, clamped to the straight part of the bottom edge
		const int mouth_low = plate.x + radius + tail_half;
		const int mouth_high = plate.x + plate.width - 1 - radius - tail_half;
		const bool has_tail = mouth_low <= mouth_high;

		if (!has_tail)
		{
			// a plate too narrow to carry a pointer keeps its outline whole
			fill_rounded_rect(target, plate, radius, ui_colors::tooltip_fill);
			stroke_rounded_rect(target, plate, radius, ui_colors::tooltip_border);
			return;
		}
		const int tail_x =
			std::clamp(static_cast<int>(std::lround(speaker_center_x)), mouth_low, mouth_high);
		// plate and pointer as one outline and one fill (HB-0493); the stepped pieces below are the fallback
		if (draw_callout(target, plate, radius, tail_x, tail_half, tail_height, ui_colors::tooltip_fill,
		                 ui_colors::tooltip_border))
		{
			return;
		}
		fill_rounded_rect(target, plate, radius, ui_colors::tooltip_fill);
		// the tail as runs below the plate, never overlapping it, so the translucent fill blends only once
		const int tail_top = plate.y + plate.height;
		for (int row = 0; row < tail_height; ++row)
		{
			const float remaining = 1.0f - static_cast<float>(row + 1) / static_cast<float>(tail_height);
			const int half = static_cast<int>(std::lround(static_cast<float>(tail_half) * remaining));
			const int y = tail_top + row;
			if (half <= 0)
			{
				target.fill_rect(rect{tail_x, y, 1, 1}, ui_colors::tooltip_border); // the apex
				continue;
			}
			target.fill_rect(rect{tail_x - half + 1, y, half * 2 - 1, 1}, ui_colors::tooltip_fill);
			target.fill_rect(rect{tail_x - half, y, 1, 1}, ui_colors::tooltip_border);
			target.fill_rect(rect{tail_x + half, y, 1, 1}, ui_colors::tooltip_border);
		}
		// the outline last, opened at the mouth, so tail and plate read as one shape
		stroke_rounded_rect_open_bottom(target, plate, radius, tail_x - tail_half, tail_x + tail_half,
		                                ui_colors::tooltip_border);
	}

	say_bubbles::say_bubbles(screen_context& context)
		: m_context(context)
	{
	}

	//============================================================================
	// composing a message
	//============================================================================

	font& say_bubbles::face_for(bool cast) const
	{
		// a cast takes the combat face, as the 1999 shout did (SPRFONTS2 type 0), pinned at screen density
		// speech takes the one chat message face (chat_message_face.h), at screen density
		return cast ? m_context.font_combat
		            : m_context.fonts.at(font_face::general, chat_face_height_for(m_face_offset), 1.0f);
	}

	font& say_bubbles::draw_face_for(bool cast, float glyph_scale) const
	{
		// rasterized at the size it lands on rather than minified; five zoom steps mint at most five sizes a face
		const font& measured = face_for(cast);
		return m_context.fonts.at(cast ? font_face::combat : font_face::general, measured.get_pixel_height(),
		                          glyph_scale);
	}

	std::vector<say_row> say_bubbles::wrap_message(const std::string& text, bool cast) const
	{
		font& face = face_for(cast);
		// the bubbles draw outside every scale scope, so the pinned emoji binding is the right atlas
		font& emoji_face = m_context.font_emoji;
		// HB-0481: speech is a player's typed text (bold, italic, emoji); a cast names a server spell, so it is
		// never parsed and every run of it is bold
		std::vector<rich_text::span> spans =
			!cast && m_links != nullptr ? m_links->parse_text(text, rich_text::typed_syntax)
			                            : rich_text::parse(text, {}, cast ? rich_text::no_syntax : rich_text::typed_syntax);
		if (cast)
		{
			for (rich_text::span& part : spans)
			{
				part.face = rich_text::weight::bold;
			}
		}
		// laid out ONCE here, so drawing a row is a subtraction rather than a measure per frame
		rich_text::block laid =
			rich_text::layout(spans, rich_text::faces{face, nullptr, nullptr, &emoji_face}, say_bubble_max_width);

		std::vector<say_row> rows;
		rows.reserve(laid.rows.size());
		for (rich_text::row& line : laid.rows)
		{
			std::string plain;
			for (const rich_text::run& part : line.runs)
			{
				plain += part.text;
			}
			const int width = line.width;
			rows.push_back(say_row{std::move(plain), std::move(line), width});
		}
		return rows;
	}

	//============================================================================
	// the per-speaker queue
	//============================================================================

	std::vector<say_bubbles::speaker>::iterator say_bubbles::find_speaker(std::uint32_t speaker_id)
	{
		return std::find_if(m_speakers.begin(), m_speakers.end(),
		                    [speaker_id](const speaker& who) { return who.id == speaker_id; });
	}

	say_bubbles::speaker& say_bubbles::speaker_for(std::uint32_t speaker_id)
	{
		const auto found = find_speaker(speaker_id);
		if (found != m_speakers.end())
		{
			return *found;
		}
		speaker fresh;
		fresh.id = speaker_id;
		m_speakers.push_back(std::move(fresh));
		return m_speakers.back();
	}

	void say_bubbles::show_front(speaker& who, double carry_seconds)
	{
		who.seconds_left = say_bubble_seconds + carry_seconds;

#ifdef DEF_CLAUDE_TESTING
		const bubble_message& current = who.queue.front();
		journal_record(journal_channel::chat_message, "say_message", [&](journal_fields& fields)
		{
			fields.add("speaker_id", who.id)
				.add("rows", current.rows.size())
				.add("seconds", say_bubble_seconds)
				.add("cast", false) // the queue is SPEECH now; a cast reports itself from announce_cast
				.add("queued", who.queue.size())
				.add("text", message_text(current.rows));
		});
#endif
	}

	void say_bubbles::speak(const hb::shared::net::chat_message& line)
	{
		if (line.speaker_id == 0)
		{
			// the speaker is not a visible entity, so there is nothing to anchor to and nothing to follow
			return;
		}
		std::vector<say_row> rows = wrap_message(line.text, false);
		// all-empty rows (whitespace); the server refuses those already, this is the belt on the braces
		const bool drawable = std::any_of(rows.begin(), rows.end(),
		                                  [](const say_row& row) { return !row.text.empty(); });
		if (!drawable)
		{
			return;
		}

		speaker& who = speaker_for(line.speaker_id);
		who.queue.push_back(bubble_message{std::move(rows), line.text});
		if (who.queue.size() > say_bubble_queue_limit)
		{
			// drop a whole message, the oldest not yet started, so the one being spoken is never cut
			const std::size_t victim = who.queue.size() > 1 ? 1 : 0;
			who.queue.erase(who.queue.begin() + static_cast<std::ptrdiff_t>(victim));
#ifdef DEF_CLAUDE_TESTING
			journal_record(journal_channel::chat_message, "say_dropped", [&](journal_fields& fields)
			{
				fields.add("speaker_id", who.id).add("index", victim).add("queued", who.queue.size());
			});
#endif
			hb::log::debug("say: speaker {} overflowed the bubble queue - dropped a whole message", who.id);
		}
		if (who.queue.size() == 1)
		{
			show_front(who, 0.0); // nothing was being spoken: this one starts now
		}
	}

	void say_bubbles::announce_cast(std::uint32_t caster_id, const std::string& spell_name)
	{
		if (caster_id == 0 || spell_name.empty())
		{
			return; // nothing to anchor to, or nothing to say
		}
		std::string text = spell_name;
		text += say_bubble_cast_suffix; // the `!` is the renderer's, never the stored name (4.11)

		speaker& who = speaker_for(caster_id);
		// its own slot and clock: never late behind speech, never clearing it
		who.cast_rows = wrap_message(text, true);
		who.cast_seconds_left = say_bubble_cast_seconds;

#ifdef DEF_CLAUDE_TESTING
		journal_record(journal_channel::chat_message, "say_message", [&](journal_fields& fields)
		{
			fields.add("speaker_id", who.id)
				.add("rows", who.cast_rows.size())
				.add("seconds", say_bubble_cast_seconds)
				.add("cast", true)
				.add("queued", who.queue.size()) // speech waiting UNDER it now, not displaced by it
				.add("text", message_text(who.cast_rows));
		});
#endif
	}

	void say_bubbles::clear_cast(std::uint32_t caster_id)
	{
		if (caster_id == 0)
		{
			return;
		}
		const auto found = find_speaker(caster_id);
		if (found == m_speakers.end())
		{
			return; // this caster has nothing up: a cancel arriving after the line aged out is normal
		}
		speaker& who = *found;
		// only the cast slot: speech was never interrupted, so a bubble riding above just settles back
		who.cast_rows.clear();
		who.cast_seconds_left = 0.0;
		if (who.queue.empty())
		{
			m_speakers.erase(found); // an emptied speaker is dropped here exactly as update() drops one
		}
	}

	void say_bubbles::sync_face()
	{
		const int wanted = clamp_chat_font_offset(m_context.game.chat_font_offset);
		// HB-0844: a link's name arriving wraps the queued speech again, as a face change does
		const std::uint64_t links_revision = m_links != nullptr ? m_links->revision() : 0;
		if (wanted == m_face_offset && links_revision == m_links_revision)
		{
			return;
		}
		m_face_offset = wanted;
		m_links_revision = links_revision;
		for (speaker& who : m_speakers)
		{
			for (bubble_message& message : who.queue)
			{
				message.rows = wrap_message(message.source, false);
			}
		}
	}

	void say_bubbles::update(double step_seconds)
	{
		sync_face();
		for (speaker& who : m_speakers)
		{
			// two independent clocks over one head; neither ages the other
			if (who.cast_seconds_left > 0.0)
			{
				who.cast_seconds_left -= step_seconds;
				if (who.cast_seconds_left <= 0.0)
				{
					who.cast_rows.clear();
				}
			}
			if (who.queue.empty())
			{
				continue;
			}
			who.seconds_left -= step_seconds;
			// a long frame can retire several messages; the overshoot carries, so each costs its full seconds
			while (who.seconds_left <= 0.0 && !who.queue.empty())
			{
				who.queue.pop_front();
				if (!who.queue.empty())
				{
					show_front(who, who.seconds_left);
				}
			}
		}
		std::erase_if(m_speakers,
		              [](const speaker& who) { return who.queue.empty() && who.cast_rows.empty(); });
	}

	void say_bubbles::clear()
	{
		m_speakers.clear();
	}

	//============================================================================
	// drawing
	//============================================================================

	void say_bubbles::render(renderer& target, const anchor_resolver& anchor, float world_scale)
	{
		if (m_speakers.empty() || !anchor)
		{
			return;
		}
		// a degenerate scale would collapse the block; the caller's zoom is clamped, this is the belt on the braces
		world_scale = std::max(world_scale, min_world_text_scale);
		font& emoji_face = m_context.font_emoji; // pinned at screen density - the bubbles' own density
		for (speaker& who : m_speakers)
		{
			const bool has_say = !who.queue.empty();
			const bool has_cast = !who.cast_rows.empty();
			if (!has_say && !has_cast)
			{
				continue;
			}
			float center_x = 0.0f;
			float foot_y = 0.0f;
			const bool anchored = anchor(who.id, center_x, foot_y);
			if (anchored != who.anchored)
			{
				// edge-triggered: tells a lost anchor apart from a line that timed out
				who.anchored = anchored;
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::chat_message, "say_anchor", [&](journal_fields& fields)
				{
					fields.add("speaker_id", who.id).add("resolved", anchored);
				});
#endif
			}
			if (!anchored)
			{
				continue; // the viewer does not know this entity: draw nothing (the line still ages)
			}
			// The block lays out on whole UI pixels (plate and text as one piece), then the whole piece shifts by
			// the anchor's remainder on the window-pixel grid: the sprite glides between UI pixels, so a whole-pixel
			// bubble hopped a UI pixel on frames its sprite barely moved, on each axis apart (HB-0452).
			const float to_window = std::max(target.logical_scale(), min_window_pixels_per_ui_pixel);
			const float window_x = std::round(center_x * to_window) / to_window;
			const float window_y = std::round(foot_y * to_window) / to_window;
			center_x = std::round(window_x);
			foot_y = std::round(window_y);
			const translation_scope shift(target, window_x - center_x, window_y - foot_y);
			// one home over the head, a world distance; a lone block takes it
			const float home_row_top = foot_y - static_cast<float>(say_bubble_foot_offset) * world_scale;
			// with both up, the cast line keeps the home and the bubble rises above it by the measured depths
			const float say_row_top =
				has_say && has_cast
					? home_row_top - block_depth_below(true, world_scale)
						  - static_cast<float>(say_bubble_cast_yield_gap) * world_scale
						  - block_depth_below(false, world_scale)
					: home_row_top;
			if (has_say)
			{
				draw_block(target, who.queue.front().rows, false, center_x, say_row_top, world_scale,
				           emoji_face);
			}
			if (has_cast)
			{
				draw_block(target, who.cast_rows, true, center_x, home_row_top, world_scale, emoji_face);
			}
		}
	}

	float say_bubbles::block_depth_below(bool cast, float world_scale) const
	{
		const float glyph_scale = glyph_scale_for(cast, world_scale);
		const float line_box = static_cast<float>(draw_face_for(cast, glyph_scale).get_line_height())
		                       * glyph_scale;
		if (cast)
		{
			return line_box; // bare text: the row's own box is the whole of it
		}
		// the plate's bottom padding and the tail, in draw_bubble_chrome's own units
		return line_box
		       + static_cast<float>(tooltip_style::pad_y + say_bubble_tail_height) * glyph_scale;
	}

	void say_bubbles::draw_block(renderer& target, const std::vector<say_row>& rows, bool cast,
	                             float center_x, float last_row_top, float world_scale,
	                             font& emoji_face) const
	{
		const int row_count = static_cast<int>(rows.size());
		if (row_count <= 0)
		{
			return;
		}
		// one density for the whole block (glyphs, pitch, widths, plate), so it scales uniformly
		const float glyph_scale = glyph_scale_for(cast, world_scale);
		// widths were measured once in logical units, so a zoom change never re-wraps a live bubble
		font& face = draw_face_for(cast, glyph_scale);
		const color text_color = cast ? ui_colors::chat_cast : ui_colors::chat_say;
		// the last row is pinned and the block grows upward, so any row count sits at one height
		const int line_height = cast ? say_bubble_cast_line_height : chat_line_height_for(m_face_offset);
		const float row_pitch = static_cast<float>(line_height) * glyph_scale;
		const float top = last_row_top - static_cast<float>(row_count - 1) * row_pitch;
		if (!cast)
		{
			// SPEECH gets the bubble; a cast announcement stays bare text over its caster's head
			draw_bubble_chrome(target, rows, center_x, top, last_row_top, face.get_line_height(),
			                   glyph_scale);
		}
		for (int index = 0; index < row_count; ++index)
		{
			const say_row& row = rows[static_cast<std::size_t>(index)];
			// the original's three-offset shadow, kept on the plate too; an emoji glyph takes neither (rich_text.h)
			rich_text::draw_runs(target, row.runs, rich_text::faces{face, nullptr, nullptr, &emoji_face, glyph_scale},
			                     center_x - static_cast<float>(row.width) * glyph_scale / 2.0f,
			                     top + static_cast<float>(index) * row_pitch, text_color, ui_colors::text_shadow,
			                     full_alpha, glyph_scale);
		}
	}

} // namespace hb::client
