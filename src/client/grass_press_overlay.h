#pragma once

#include "renderer.h"

#include "shared/util/claude_testing.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	class grass_field;

#ifdef DEF_CLAUDE_TESTING
	// HB-0884's Debug press map overlay (Settings > Debug): the GPU press map, read back, tinted over the world after
	// the grass. Brighter is pressed harder; orange where a body presses, blue where an object or its tiles do, and a
	// white tick every few px pointing the way the blades are pushed, as long as the push.
	class grass_press_overlay
	{
	public:
		// asks for the next copy of the map and draws the newest that has arrived; `on` false lets it all go
		void draw(renderer& target, const grass_field& field, bool on);

	private:
		static constexpr int tick_spacing = 8;          // a push tick per this many px, each way
		static constexpr int tick_half = tick_spacing / 2;
		static constexpr float min_tick_push_px = 1.0f; // a push under a px shows no tick

		void rebuild(renderer& target, const grass_field& field, std::span<const float> map);
		void paint_page(std::span<const float> page);

		std::uint64_t m_serial = 0;
		std::unordered_map<std::size_t, std::unique_ptr<texture>> m_pages; // map tile -> its tinted page
		std::vector<std::uint8_t> m_pixels;                                  // one page's RGBA, reused
	};
#endif
}
