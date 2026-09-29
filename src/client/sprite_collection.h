#pragma once

#include "renderer.h"
#include "sprite.h"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// Indexed sprite slots (the original's m_pSprite[]): dense O(1) access that never crashes - a missing
	// index reports once and draws as the shared empty sprite, a no-op.
	class sprite_collection
	{
	public:
		explicit sprite_collection(std::string name);

		sprite_collection(const sprite_collection&) = delete;
		sprite_collection& operator=(const sprite_collection&) = delete;
		sprite_collection(sprite_collection&&) = default;
		sprite_collection& operator=(sprite_collection&&) = default;

		// Always-valid access; missing index -> one-time report + empty fallback sprite.
		[[nodiscard]] sprite& operator[](std::size_t index);

		// The quiet counterpart of operator[]: nullptr for a gap or out-of-range slot, with no report.
		[[nodiscard]] sprite* find(std::size_t index);

		// Number of loaded slots (= sprite/action-sheet count of the group). 0 before load_group.
		[[nodiscard]] std::size_t slot_count() const { return m_slots.size(); }

		// Loads a pak GROUP ("<prefix>/NN") into consecutive slots from first_slot, gaps kept as empty
		// slots; false when the group is absent. `smooth` samples LINEAR (scale-to-fill backdrops).
		// render_density > 1 marks HD art baked that much denser than its on-screen size: this is the ONLY
		// place the HD->logical mapping lives.
		[[nodiscard]] bool load_group(renderer& target, const asset_archives& archives,
		                              std::string_view prefix, std::size_t first_slot = 0,
		                              bool smooth = false, float render_density = native_render_density);

		void set(std::size_t index, std::unique_ptr<sprite> loaded);
		void clear();

	private:
		static constexpr float native_render_density = 1.0f; // the art IS its on-screen size

		// The shared fallback every missing slot resolves to; drawing it is a no-op.
		[[nodiscard]] static sprite& empty_sprite();

		std::string m_name;
		std::vector<std::unique_ptr<sprite>> m_slots;
		std::unordered_set<std::size_t> m_reported;
	};

} // namespace hb::client
