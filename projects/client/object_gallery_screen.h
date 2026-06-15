#pragma once

#include "shared/util/claude_testing.h"
#ifdef DEF_CLAUDE_TESTING

#include "screen.h"
#include "sprite_collection.h"

#include <cstdint>
#include <string>
#include <vector>

namespace hb::client
{

// Developer object gallery (--start-screen objects-test[:<category|page>]): loads the runtime
// objects.pak and draws a paged grid of map objects on a magenta backdrop, so the keyed
// transparency is obvious, each labelled by display_id. This is the automated screenshot test for
// the object art pipeline (O2): it confirms objects.pak decodes and that the colorkey -> alpha bake
// and pivots render. A category spec ("decal"/"tree"/"building"/"object") filters to that class; a
// number selects a page of all objects. Arrow keys page; Escape returns to the menu.
class object_gallery_screen final : public screen
{
public:
	explicit object_gallery_screen(screen_context& context, std::string spec = {});

	void handle_event(const event& incoming) override;
	void update(double step_seconds) override;
	void render(renderer& target) override;

	// no game cursor over the gallery - keeps the automated screenshot clean
	[[nodiscard]] bool shows_cursor() const override { return false; }

private:
	[[nodiscard]] int page_count() const;

	sprite_collection m_objects;      // objects.pak sheets (the runtime object art)
	std::vector<std::uint16_t> m_ids; // display_ids to show (all, or filtered by category)
	std::string m_filter = "all";     // category filter label for the header
	int m_page = 0;
};

} // namespace hb::client

#endif // DEF_CLAUDE_TESTING
