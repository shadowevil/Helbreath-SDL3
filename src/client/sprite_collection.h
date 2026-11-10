#pragma once

#include "renderer.h"
#include "sprite.h"

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace hb::client
{

	class asset_archives;
	struct loaded_sprite;
	class sharp_resampler;
	class ui_frame_sizes;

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

		// Loads a pak GROUP ("<prefix>/NN") into slots from first_slot, gaps kept; false if absent. `smooth` is
		// LINEAR; render_density > 1 marks denser HD art (the ONLY place the HD->logical mapping lives);
		// `smoothing` lets UI anti-aliasing smooth pixel art drawn as UI (the portrait doll); `keep_pixels` keeps each
		// atlas on the CPU so its frames can be recolored (worn equipment, HB-0475); `keep_pixel_slots`
		// (group-relative) does the same for those sheets alone, so a big sheet that needs no recolor stays off the CPU.
		[[nodiscard]] bool load_group(renderer& target, const asset_archives& archives,
		                              std::string_view prefix, std::size_t first_slot = 0,
		                              bool smooth = false, float render_density = native_render_density,
		                              ui_smoothing smoothing = ui_smoothing::never, bool keep_pixels = false,
		                              std::span<const std::size_t> keep_pixel_slots = {});

		// The UI form of load_group (HB-0295): `sizes` (nullable) overrides frames' logical sizes, and every sprite
		// keeps its atlas on the CPU so `resampler` can draw each frame pre-resampled to its exact pixel size.
		[[nodiscard]] bool load_sharp_group(renderer& target, const asset_archives& archives, std::string_view prefix,
		                                    std::size_t first_slot, float render_density, sharp_resampler& resampler,
		                                    const ui_frame_sizes* sizes);

		// The pixel-art form (HB-0396) of a group of NAMED sheets (HB-0458): "<prefix>/<sheet_names[i]>" loads into
		// slot first_slot + i. Native-size 1x art whose `sharp_slots` (group-relative) draw pre-resampled to their
		// exact pixel size, enlarged by `enlarge`; every other slot draws the ordinary way, NEAREST, and those in
		// `smoothed_slots` may be smoothed by UI anti-aliasing. Every slot keeps its pixels on the CPU, so its frames
		// can be recolored (HB-0441). False when any named sheet is absent (the rest still load).
		[[nodiscard]] bool load_pixel_art_group(renderer& target, const asset_archives& archives,
		                                        std::string_view prefix, std::span<const std::string_view> sheet_names,
		                                        std::size_t first_slot,
		                                        sharp_resampler& resampler, enlarge_filter enlarge,
		                                        std::span<const std::size_t> sharp_slots,
		                                        std::span<const std::size_t> smoothed_slots);

		// An ordinary native-density group from sheets the caller already decoded, taking them over (HB-0173);
		// `keep_pixel_slots` as in load_group.
		[[nodiscard]] bool load_decoded(renderer& target, std::vector<loaded_sprite> sprites,
		                                std::string_view prefix, std::span<const std::size_t> keep_pixel_slots = {});

		void set(std::size_t index, std::unique_ptr<sprite> loaded);
		void clear();

		// Drops every slot's recolored copies (tint palette or item colours changed).
		void drop_recolored();

		static constexpr float native_render_density = 1.0f; // the art IS its on-screen size

		// The shared fallback every missing slot resolves to; drawing it is a no-op (public: a felled tree whose
		// type has no stump art draws it deliberately, HB-0750).
		[[nodiscard]] static sprite& empty_sprite();

	private:

		// The shared body of the loads; the sharp pair is null for an ordinary group. With a resampler, only the
		// group-relative `sharp_slots` go sharp, or every slot when it is empty. `smoothing` applies to the slots in
		// `smoothed_slots`, or to every slot when it is empty.
		[[nodiscard]] bool load_slots(renderer& target, std::vector<loaded_sprite> sprites, std::string_view prefix,
		                              std::size_t first_slot, bool smooth, float render_density,
		                              sharp_resampler* resampler, const ui_frame_sizes* sizes,
		                              enlarge_filter enlarge, std::span<const std::size_t> sharp_slots,
		                              ui_smoothing smoothing, std::span<const std::size_t> smoothed_slots,
		                              bool keep_pixels, std::span<const std::size_t> keep_pixel_slots = {});

		std::string m_name;
		std::vector<std::unique_ptr<sprite>> m_slots;
		std::unordered_set<std::size_t> m_reported;
	};

} // namespace hb::client
