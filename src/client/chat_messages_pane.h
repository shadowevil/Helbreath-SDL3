#pragma once

#include "chat_message_face.h"
#include "rich_text.h"
#include "ui_badges.h"
#include "ui_conversation.h"
#include "ui_layout.h"
#include "ui_message_input.h"

#ifdef DEF_CLAUDE_TESTING
#include "agent_widget.h"
#endif

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class chat_overlay;
	class font;
	struct screen_context;

	// THE MESSAGES PANE (HB-0562): the chat dialog's Messages tab. Correspondents on the left (online dot, name, unread
	// count, last time), the selected conversation on the right as kit bubbles, with its own input that whispers to that
	// correspondent. It reads the overlay's whisper book and sends through the overlay's whisper path; presence is asked
	// when the pane shows and every presence_interval_seconds while it stays shown.
	class chat_messages_pane
	{
	public:
		explicit chat_messages_pane(chat_overlay& chat);

		// the input needs a face, so it is built when the dialog opens
		void open(screen_context& ctx);
		void layout(const rect& area, screen_context& ctx);
		void render(renderer& target, screen_context& ctx);
		// a pointer event in the dialog's own space, or a key; true = consumed
		bool handle_event(const event& incoming, screen_context& ctx);
		// `shown`: the Messages tab is the page on screen
		void update(double step_seconds, bool shown);
		void clear_hover();

		// HB-0563: opens the conversation with `name` (made empty when there is none) and focuses its input
		void open_conversation(const std::string& name);

		[[nodiscard]] bool input_active() const;
		void blur_input();
		// a left press at a point in the dialog's space that is not on the input lets go of the keyboard
		void blur_unless_on_input(int local_x, int local_y);
#ifdef DEF_CLAUDE_TESTING
		// the correspondents, the input and its send button, in the dialog's local space
		void agent_widgets(std::vector<agent_widget>& out) const;
#endif

	private:
		// the correspondent column: a share of the pane, held between a floor and a ceiling (logical px)
		static constexpr int list_percent = 38;
		static constexpr int list_min_width = 96;
		static constexpr int list_max_width = 150;
		static constexpr int pane_gutter = 6;
		static constexpr int row_pad_x = 4;
		static constexpr int row_pad_y = 3;
		static constexpr int dot_gap = 4;      // between the presence dot and the name
		static constexpr int trailing_gap = 3; // between the name, the unread badge and the time
		static constexpr int view_pad = 4;     // the conversation's air inside its pane
		static constexpr int input_pad = 3;    // the input band's air above and below the field
		static constexpr int input_height = 20;
		// presence is asked again this often while the pane shows (the server's bucket allows one per 5 s)
		static constexpr double presence_interval_seconds = 15.0;
		// m_rows_revision before the first build: no book revision can equal it
		static constexpr std::uint64_t never_built = ~std::uint64_t{0};

		// lang.json ids
		static constexpr std::string_view id_empty = "chat.messages.empty";
		static constexpr std::string_view id_placeholder = "chat.messages.placeholder";

		// the conversation's faces, pinned once per chat font offset (font_cache re-bakes a pin on a scale change)
		struct pane_faces
		{
			font* body = nullptr;  // the chat message face
			font* emoji = nullptr;
			font* icons = nullptr; // the send button's glyph
		};

		// one correspondent row's text, built when the book moves rather than per frame
		struct row_text
		{
			std::string badge; // the unread count's text (empty = no badge)
			int badge_width = 0;
			int time_width = 0;
		};

		[[nodiscard]] const pane_faces& faces(screen_context& ctx);
		// rebuilds the rows and the selection when the book moved
		void sync_rows(screen_context& ctx);
		// rebuilds the open conversation's bubbles when it, its line count or the selection moved
		void sync_view();
		void select(std::size_t index);
		// the selected conversation's index, or whisper_book::not_found
		[[nodiscard]] std::size_t selected_index() const;
		void submit();
		void render_list(renderer& target, screen_context& ctx);
		void render_row(renderer& target, screen_context& ctx, int item);
		void render_conversation(renderer& target, screen_context& ctx);
		void render_empty(renderer& target, screen_context& ctx);
		[[nodiscard]] conversation_faces view_faces(screen_context& ctx);
		// one lang.json line with the correspondent's name in it
		[[nodiscard]] static std::string format_name(std::string_view id, std::string_view name);

		chat_overlay& m_chat;
		two_pane m_panes;
		row_list m_rows;
		conversation_view m_view;
		std::unique_ptr<message_input> m_input;
		std::optional<pane_faces> m_faces;
		int m_face_offset = chat_font_offset_default;

		std::string m_selected; // the correspondent shown (by name: the list reorders as whispers arrive)
		std::vector<row_text> m_row_texts;
		std::uint64_t m_rows_revision = never_built;
		std::string m_view_name;          // the conversation the bubbles were built from
		std::uint64_t m_view_revision = 0; // and its revision then
		bool m_view_follow = true;        // the conversation sits at its newest line; a new line keeps it there
		int m_view_content = 0;           // the content height last set, to see the column grow

		rich_text::block m_empty_laid; // the empty-state hint, wrapped once per width
		int m_empty_width = -1;

		bool m_was_shown = false;
		double m_presence_countdown = 0.0;
	};

} // namespace hb::client
