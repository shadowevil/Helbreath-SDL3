#pragma once

#include "screen.h"

namespace hb::client
{

// The original loading page with its width-clipped "Loading Data ..." reveal.
// Currently a demo sweep; becomes the real streamed-asset loading state machine
// (the original's ONLOADING) when bulk assets arrive.
class loading_screen final : public screen
{
public:
	using screen::screen;

	void update(double step_seconds) override;
	void render(renderer& target) override;

	[[nodiscard]] bool shows_cursor() const override
	{
		return false;
	}

	// fill the window: the bar/text centre in ui_width and the version stamp sits in the true window
	// corner (not the centred 4:3 view)
	[[nodiscard]] bool fills_ui() const override
	{
		return true;
	}

private:
	double m_elapsed = 0.0;
	bool m_finished = false;
	bool m_assets_verified = false; // the one-shot item-catalog readiness check has run
	bool m_assets_ready = false;    // result of that check (logged; informational for now)
};

} // namespace hb::client
