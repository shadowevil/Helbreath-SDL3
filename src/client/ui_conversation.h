#pragma once

#include "renderer.h"
#include "rich_text.h"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// The UI kit's conversation view (HB-0560): a column of message bubbles for the Messages pane. Each bubble is a
// header (the sender's name in bold, then its time) over the message wrapped to the bubble's width through
// rich_text; your own lines sit at the right edge in a gold rim, theirs at the left in a stone one. Lines are
// measured once when they or the width or faces change, so a per-frame draw only walks them.
namespace hb::client
{

	class font;

	// One message. The owner formats `time_text` (a clock, "yesterday") and decides `own`; `sender` and `text` go in
	// as data, never parsed as markup in the header, and `text` under the chat syntax (styles and emoji, no colour).
	struct conversation_line
	{
		std::string sender;
		std::string time_text;
		std::string text;
		bool own = false;
	};

	// The faces a conversation draws and measures with, at one density.
	struct conversation_faces
	{
		font& body;   // the message text: chat_face_dialog_height_for (chat_message_face.h), the one chat message size
		font& name;   // the sender's name (the bold face)
		font& time;   // the time beside it (the small face)
		font* emoji = nullptr;
		float scale = 1.0f; // the draw scale
	};

	class conversation_view
	{
	public:
		// HB-0844: how a line's text becomes spans (the owner's chat link parse); unset = typed syntax alone
		std::function<std::vector<rich_text::span>(std::string_view)> m_parse_text;
		// a changed parse (a link's name arrived): every line is wrapped again at the next measure
		void invalidate() { m_stale = true; }

		void set_lines(std::vector<conversation_line> lines);
		void append(conversation_line line);
		[[nodiscard]] std::size_t line_count() const { return m_lines.size(); }

		// Wraps every line for an area `width` wide in `faces`; a call with nothing changed costs a comparison.
		void measure(const conversation_faces& faces, int width);
		// the height of the whole column, bubbles and the gaps between them (0 before measure or with no lines)
		[[nodiscard]] int content_height() const { return m_content_height; }

		// Where the column's top sits in `area` when scrolled `scroll_offset` down: a column shorter than the area
		// rests on its bottom edge, so the newest message stays by the input.
		[[nodiscard]] int top_in(const rect& area, int scroll_offset) const;

		// The bubbles inside `area` (the visible viewport), the column's top at `top_y`; bubbles wholly outside it
		// are skipped.
		void render(renderer& target, const conversation_faces& faces, const rect& area, int top_y) const;

	private:
		// the share of the area's width a bubble may fill
		static constexpr int bubble_max_percent = 70;
		static constexpr int percent_whole = 100;
		static constexpr int bubble_pad_x = 6;
		static constexpr int bubble_pad_y = 4;
		static constexpr int bubble_gap = 6;    // between bubbles
		static constexpr int header_gap = 5;    // between the name and the time
		static constexpr int header_text_gap = 2; // under the header, before the text

		struct bubble
		{
			conversation_line line;
			rich_text::block text; // the message, wrapped to the bubble's inner width
			int sender_width = 0;  // the name's measured width, so the time sits past it without a per-frame measure
			int width = 0;         // the whole bubble
			int height = 0;
			int offset = 0;        // from the column's top
		};

		std::vector<bubble> m_lines;
		int m_content_height = 0;
		int m_width = -1;
		const font* m_body = nullptr;
		float m_scale = 0.0f;
		bool m_stale = true;
	};

} // namespace hb::client
