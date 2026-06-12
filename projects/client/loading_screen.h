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

private:
	double m_elapsed = 0.0;
	bool m_finished = false;
};

} // namespace hb::client
