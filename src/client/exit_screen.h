#pragma once

#include "screen.h"

#include <string_view>
#include <vector>

namespace hb::client
{

	// The farewell screen (original ONQUIT, Game.cpp:25524+): a remastered backdrop with a
	// centered darkened panel of farewell text, then it closes the game automatically - or
	// immediately on any key or click.
	class exit_screen final : public screen
	{
	public:
		explicit exit_screen(screen_context& context);

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;

		// the application closes from here; there is no successor to fade into
		[[nodiscard]] double fade_out_duration() const override
		{
			return 0.0;
		}

	private:
		void quit_now();

		// the farewell message and its auto-sized panel are measured once at construction
		// (the text never changes), so render() only draws them
		std::vector<std::string_view> m_lines;
		rect m_panel{};
		int m_block_height = 0;
		double m_elapsed = 0.0;
		bool m_quit_sent = false;
	};

} // namespace hb::client
