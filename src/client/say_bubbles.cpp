#include "say_bubbles.h"

#include "emoji_text.h"
#include "font.h"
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

} // namespace

say_bubbles::say_bubbles(screen_context& context)
	: m_context(context)
{
}

//============================================================================
// composing a message
//============================================================================

std::vector<say_row> say_bubbles::wrap_message(const std::string& text) const
{
	font& face = m_context.font_label;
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
	who.seconds_left = say_bubble_seconds + carry_seconds;

#ifdef DEF_CLAUDE_TESTING
	journal_record(journal_channel::chat_message, "say_message", [&](journal_fields& fields)
	{
		const bubble_message& current = who.queue.front();
		fields.add("speaker_id", who.id)
			.add("rows", current.rows.size())
			.add("seconds", say_bubble_seconds)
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
	std::vector<say_row> rows = wrap_message(line.text);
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

void say_bubbles::update(double step_seconds)
{
	for (speaker& who : m_speakers)
	{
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
	std::erase_if(m_speakers, [](const speaker& who) { return who.queue.empty(); });
}

void say_bubbles::clear()
{
	m_speakers.clear();
}

//============================================================================
// drawing
//============================================================================

void say_bubbles::render(renderer& target, const anchor_resolver& anchor)
{
	if (m_speakers.empty() || !anchor)
	{
		return;
	}
	font& face = m_context.font_label;
	font& emoji_face = m_context.font_emoji; // pinned at screen density - the bubbles' own density
	for (speaker& who : m_speakers)
	{
		if (who.queue.empty())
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
		const std::vector<say_row>& message_rows = who.queue.front().rows;
		const int rows = static_cast<int>(message_rows.size());
		// the LAST row is pinned above the head and the block grows UPWARD from it, exactly as the
		// original stacked its lines - so a one-row line and a six-row one sit at the same height over
		// the sprite instead of the whole block sliding down as it shortens
		const int last_row_top = static_cast<int>(std::lround(foot_y)) - say_bubble_foot_offset;
		const int top = last_row_top - (rows - 1) * say_bubble_line_height;
		const int center = static_cast<int>(std::lround(center_x));
		for (int index = 0; index < rows; ++index)
		{
			const say_row& row = message_rows[static_cast<std::size_t>(index)];
			// style D: the channel's one colour over the original three-offset shadow, nothing else -
			// no plate and no scrim, so the text reads as the character's own. An authored
			// ":shortcode:" draws as its own colour glyph and takes neither (emoji_text.h).
			emoji_text::draw_shadowed(target, face, emoji_face, row.text, center - row.width / 2,
			                          top + index * say_bubble_line_height, ui_colors::chat_say,
			                          ui_colors::text_shadow);
		}
	}
}

} // namespace hb::client
