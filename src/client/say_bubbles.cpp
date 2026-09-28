#include "say_bubbles.h"

#include "content_box.h"        // fill_rounded_rect / stroke_rounded_rect_open_bottom - the kit's chrome
#include "emoji_text.h"
#include "font.h"
#include "font_cache.h"        // font_face - the face a world-scaled atlas is resolved from
#include "graphics_settings.h" // min_world_text_scale - the world-text rule's own floor
#include "tooltip_style.h"     // the ONE tooltip look the bubble's plate is drawn in
#include "ui_colors.h"

#include "shared/util/log.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_journal.h"
#endif

#include <algorithm>
#include <cmath>
#include <utility>

namespace hb::client
{
	namespace
	{

		// The joined text of a message, for the agent journal only - a message is drawn row by row, so the
		// line it came from exists nowhere else once the wrap has run.
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::string message_text(const std::vector<say_row>& rows)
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

		// THE BUBBLE'S PLATE: the shared TOOLTIP look (tooltip_style.h - every colour, the padding and the
		// radius), sized from the MEASURED wrapped rows rather than from an assumed row count, with a tail
		// descending from the bottom edge to point at the speaker. Drawn with the kit's own primitives; the only
		// new geometry is the tail and the mouth its border opens (content_box.h).
		//
		// `scale` is the bubble's density - the world scale times say_bubble_text_scale - so the plate, its
		// padding, its corners and its tail all grow and shrink with the text they wrap.
		//
		// CRISPNESS, and the one thing that is deliberately NOT world-scaled: the plate's SIZE and POSITION are
		// world measurements, but its EDGES are rounded to whole logical pixels here and its border stays exactly
		// 1 logical px, never a fractional 0.8 of one. The renderer presents the logical view to the window at a
		// uniform scale (2x at the default 1280x960), so a whole-logical edge is a whole OUTPUT pixel and the
		// border, the corner steps and the tail's steps stay pixel-sharp; a fractional rect or a fractional
		// stroke would put the same chrome half on two pixels and smear exactly the pixel-art edge the look
		// depends on. The TEXT is untouched by this - it keeps its float positions and its density-matched atlas.
		void draw_bubble_chrome(renderer& target, const std::vector<say_row>& rows, float speaker_center_x,
		                        float text_top, float last_row_top, int line_height, float scale)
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
			// both edges are rounded independently and the extents derived FROM them, so a plate cannot gain or
			// lose a pixel of width as its speaker slides across the view
			const int left = static_cast<int>(std::lround(speaker_center_x - half_text - pad_x));
			const int right = static_cast<int>(std::lround(speaker_center_x + half_text + pad_x));
			const int top = static_cast<int>(std::lround(text_top - pad_y));
			// the last row's whole LINE BOX, not the row pitch: a descender hangs below the pitch and would
			// otherwise sit on the border
			const int bottom = static_cast<int>(
				std::lround(last_row_top + static_cast<float>(line_height) * scale + pad_y));
			const rect plate{left, top, right - left, bottom - top};
			if (plate.width <= 0 || plate.height <= 0)
			{
				return;
			}
			const auto scaled_metric = [scale](int base)
			{
				return std::max(1, static_cast<int>(std::lround(static_cast<float>(base) * scale)));
			};
			const int radius = scaled_metric(tooltip_style::corner_radius);
			const int tail_half = scaled_metric(say_bubble_tail_half_width);
			const int tail_height = scaled_metric(say_bubble_tail_height);
			// THE TAIL TRACKS THE SPEAKER, not the plate's centre. The two coincide today - nothing shifts the
			// block sideways - and writing it this way is what keeps the tail pointing at the character rather
			// than at the middle of the text if an edge clamp is ever added. Clamped inside the STRAIGHT part of
			// the bottom edge so the mouth never opens into a rounded corner.
			const int mouth_low = plate.x + radius + tail_half;
			const int mouth_high = plate.x + plate.width - 1 - radius - tail_half;
			const bool has_tail = mouth_low <= mouth_high;

			fill_rounded_rect(target, plate, radius, tooltip_style::fill_color);
			if (!has_tail)
			{
				// a plate too narrow to carry a mouth keeps its outline whole rather than losing its bottom edge
				stroke_rounded_rect(target, plate, radius, tooltip_style::border_color);
				return;
			}
			const int tail_x =
				std::clamp(static_cast<int>(std::lround(speaker_center_x)), mouth_low, mouth_high);
			// the tail's INTERIOR and its two edges, as horizontal runs BELOW the plate - it never overlaps the
			// body, so the translucent fill blends once rather than twice and the tail cannot read as a darker
			// patch hanging off a lighter box
			const int tail_top = plate.y + plate.height;
			for (int row = 0; row < tail_height; ++row)
			{
				const float remaining = 1.0f - static_cast<float>(row + 1) / static_cast<float>(tail_height);
				const int half = static_cast<int>(std::lround(static_cast<float>(tail_half) * remaining));
				const int y = tail_top + row;
				if (half <= 0)
				{
					target.fill_rect(rect{tail_x, y, 1, 1}, tooltip_style::border_color); // the apex
					continue;
				}
				target.fill_rect(rect{tail_x - half + 1, y, half * 2 - 1, 1}, tooltip_style::fill_color);
				target.fill_rect(rect{tail_x - half, y, 1, 1}, tooltip_style::border_color);
				target.fill_rect(rect{tail_x + half, y, 1, 1}, tooltip_style::border_color);
			}
			// ...and the body's outline LAST, OPENED at the mouth so no line is drawn across where the tail joins
			// it. That is the detail that makes the two read as one shape instead of a triangle stuck on a box.
			stroke_rounded_rect_open_bottom(target, plate, radius, tail_x - tail_half, tail_x + tail_half,
			                                tooltip_style::border_color);
		}

	} // namespace

	say_bubbles::say_bubbles(screen_context& context)
		: m_context(context)
	{
	}

	//============================================================================
	// composing a message
	//============================================================================

	font& say_bubbles::face_for(bool cast) const
	{
		// A cast takes black_chancery, the same calligraphic face the spell book puts every spell name in
		// (.claude/design/plans/spells.md 4.26) - pinned at screen density, which is the bubbles' own density.
		return cast ? m_context.font_damage : m_context.font_label;
	}

	font& say_bubbles::draw_face_for(bool cast, float glyph_scale) const
	{
		// The same face at the same LOGICAL size, baked at the density the glyphs land on. Asking the cache
		// rather than minifying the pinned atlas is the whole "native resolution" half of the world-text
		// rule: the glyph boxes are rasterized at the size they occupy on screen instead of a nearest-sampled
		// atlas dropping rows out of them at the far zoom. The camera zoom takes five discrete values and each
		// channel folds in one constant text scale, so this mints at most five sizes per face and the cache's
		// LRU carries them.
		const font& measured = face_for(cast);
		return m_context.fonts.at(cast ? font_face::damage : font_face::body, measured.get_pixel_height(),
		                          glyph_scale);
	}

	std::vector<say_row> say_bubbles::wrap_message(const std::string& text, bool cast) const
	{
		font& face = face_for(cast);
		// The bubbles draw OUTSIDE every scale scope, so the pinned screen-density colour emoji binding is
		// exactly the atlas they want - no per-scale resolve here, unlike the chat block.
		font& emoji_face = m_context.font_emoji;
		// every width on this path goes through the emoji-aware measure, so a say line carrying a
		// ":shortcode:" wraps and centres on the glyph it will DRAW as rather than on its stored bytes
		std::vector<std::string> wrapped = emoji_text::wrap(face, emoji_face, text, say_bubble_max_width);

		std::vector<say_row> rows;
		rows.reserve(wrapped.size());
		for (std::string& line : wrapped)
		{
			// widths are taken ONCE here, so drawing a row is a subtraction rather than a measure per frame
			const int width = emoji_text::measure(face, emoji_face, line);
			rows.push_back(say_row{std::move(line), width});
		}
		return rows;
	}

	//============================================================================
	// the per-speaker queue
	//============================================================================

	say_bubbles::speaker& say_bubbles::speaker_for(std::uint32_t speaker_id)
	{
		const auto found = std::find_if(m_speakers.begin(), m_speakers.end(),
		                                [speaker_id](const speaker& who) { return who.id == speaker_id; });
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
		const bubble_message& current = who.queue.front();
		who.seconds_left = say_bubble_seconds + carry_seconds;

#ifdef DEF_CLAUDE_TESTING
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
		// the wrap never returns an empty vector, so "nothing drawable" is a row set that is all empty
		// (a line of whitespace); the server already refuses those, this is the belt on the braces
		const bool drawable = std::any_of(rows.begin(), rows.end(),
		                                  [](const say_row& row) { return !row.text.empty(); });
		if (!drawable)
		{
			return;
		}
		const std::size_t row_count = rows.size();

		speaker& who = speaker_for(line.speaker_id);
		who.queue.push_back(bubble_message{std::move(rows)});
		if (who.queue.size() > say_bubble_queue_limit)
		{
			// The drop unit is a WHOLE MESSAGE, so nobody ever sees half a sentence - and that is also why
			// the one being spoken is never the victim: cutting it away mid-flow is exactly the half
			// sentence this rule exists to prevent. So the oldest message that has not started goes
			// instead, which is the front only when nothing is being spoken at all.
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
		else
		{
			hb::log::debug("say: speaker {} queued a {}-row line behind {} waiting", who.id, row_count,
			               who.queue.size() - 1);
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
		// THE CAST LINE HAS ITS OWN SLOT AND ITS OWN CLOCK - it neither queues behind speech nor clears it
		// (say_bubbles.h, announce_cast). It cannot be made late by a queue it is not in, which is the whole
		// of what the original's _RemoveChatMsgListByObjectID was protecting; and leaving the speech alone is
		// what lets a bubble outrank it on screen instead of erasing it.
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
		const auto found = std::find_if(m_speakers.begin(), m_speakers.end(),
		                                [caster_id](const speaker& who) { return who.id == caster_id; });
		if (found == m_speakers.end())
		{
			return; // this caster has nothing up: a cancel arriving after the line aged out is normal
		}
		speaker& who = *found;
		// ONLY THE CAST SLOT. Speech is a separate line on a separate clock and was never interrupted by the
		// announcement, so there is nothing to resume - a bubble that was riding above the cast line simply
		// settles back to its own place on the next frame.
		who.cast_rows.clear();
		who.cast_seconds_left = 0.0;
		if (who.queue.empty())
		{
			m_speakers.erase(found); // an emptied speaker is dropped here exactly as update() drops one
		}
	}

	void say_bubbles::update(double step_seconds)
	{
		for (speaker& who : m_speakers)
		{
			// TWO INDEPENDENT CLOCKS over one head. A cast line is retired on its own, shorter one (2s against
			// speech's 6s) and neither ages the other - which is what makes the pair legible: the announcement
			// goes when the spell has landed, the sentence stays for as long as a sentence takes to read.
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
			// a long frame can retire more than one message, so the overshoot is carried rather than
			// dropped: what the spec fixes is the seconds a message costs, not when it starts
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
		// a degenerate scale would collapse the block onto one invisible row; the caller's zoom is clamped,
		// this is the belt on the braces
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
				// EDGE-TRIGGERED, never per frame: a bubble that stops drawing looks exactly like one that
				// timed out, and only this says which it was. Reporting it costs one bool per speaker.
				who.anchored = anchored;
#ifdef DEF_CLAUDE_TESTING
				journal_record(journal_channel::chat_message, "say_anchor", [&](journal_fields& fields)
				{
					fields.add("speaker_id", who.id).add("resolved", anchored);
				});
#endif
				hb::log::debug("say: speaker {} anchor {}", who.id, anchored ? "resolved" : "lost");
			}
			if (!anchored)
			{
				continue; // the viewer does not know this entity: draw nothing (the line still ages)
			}
			// ONE HOME FOR AN OVERHEAD LINE - say_bubble_foot_offset - and whichever block is alone takes it.
			// The lift is a WORLD distance, so it holds its place over the head at any zoom.
			const float home_row_top = foot_y - static_cast<float>(say_bubble_foot_offset) * world_scale;
			// WHEN BOTH ARE UP, THE BUBBLE YIELDS THE HOME AND RISES (say_bubbles.h, say_bubble_cast_yield_gap):
			// the spell name keeps the spot clear of the caster's head and the bubble stacks above it. The rise
			// is the cast row's own depth, the gap, and the bubble's OWN chrome depth - measured off the live
			// faces rather than assumed, so a descender or a swapped face cannot push one block into the other.
			// A multi-row bubble needs nothing extra here: it grows UPWARD from this point, which is away from
			// the spell name, never back down onto it.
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
		// the plate's bottom padding and the tail that hangs under it, in the same units draw_bubble_chrome
		// lays them out in - so this cannot disagree with what is actually drawn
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
		// THE BLOCK'S OWN DENSITY, one per channel on top of the world scale: speech takes
		// say_bubble_text_scale (1.0 today - see the constant) and a CAST line takes
		// say_bubble_cast_text_scale (0.75). Everything the block is made of reads this one number - the
		// glyphs, the row pitch, the row widths, and the plate's padding, radius and tail - so the whole
		// thing is a single uniform scale of the authored layout rather than text that has outgrown its
		// own chrome.
		const float glyph_scale = glyph_scale_for(cast, world_scale);
		// The widths in `rows` were measured ONCE, through face_for, at the authored (unscaled) size. The
		// atlas resolved here reports its metrics in the same LOGICAL units, so nothing moves and a zoom
		// change never re-wraps a live bubble - which is what makes the bubble's COLUMN a world
		// measurement too: the wrap is fixed in world terms and the whole block shrinks, rather than the
		// text re-flowing every time the camera moves. The same holds for the two text scales: the
		// column is applied at MEASURE time, so a bigger face makes the block wider, never taller in rows.
		font& face = draw_face_for(cast, glyph_scale);
		const color text_color = cast ? ui_colors::chat_cast : ui_colors::chat_say;
		// the LAST row is pinned by the caller and the block grows UPWARD from it, exactly as the original
		// stacked its lines - so a one-row line and a six-row one sit at the same height over the sprite
		// instead of the whole block sliding down as it shortens.
		const float row_pitch = static_cast<float>(say_bubble_line_height) * glyph_scale;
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
			// the channel's one colour over the original three-offset shadow - the shadow is kept even on
			// the plate, because it is what holds the glyph edges apart from the scrim as well as from
			// the world. An authored ":shortcode:" draws as its own colour glyph and takes neither
			// (emoji_text.h).
			emoji_text::draw_shadowed_scaled(target, face, emoji_face, row.text,
			                                 center_x - static_cast<float>(row.width) * glyph_scale / 2.0f,
			                                 top + static_cast<float>(index) * row_pitch, glyph_scale,
			                                 text_color, ui_colors::text_shadow);
		}
	}

} // namespace hb::client
