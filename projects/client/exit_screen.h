#pragma once

#include "screen.h"

namespace hb::client
{

// The farewell screen (original ONQUIT, Game.cpp:25524+): shows the credits page,
// fades in its overlay, then closes the game automatically - or immediately on any
// key or click.
class exit_screen final : public screen
{
public:
	using screen::screen;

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

	double m_elapsed = 0.0;
	bool m_quit_sent = false;
};

} // namespace hb::client
