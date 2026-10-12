#pragma once

#include "camera.h"          // camera
#include "entity_renderer.h" // entity_renderer, equipped_visual
#include "renderer.h"        // color

#include "shared/game/appearance.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	// The Dark Knights set visual (game::item_set_bonus::dark_knight_shadow): a moving wearer leaves soft dark
	// silhouettes of itself that rise and fade like smoke; a still one wears a faint shimmer of the same shape.
	class set_shadow_trail
	{
	public:
		// One draw of a shadowed player: captures a pose each time it has moved far enough. `now` is a steady clock.
		void observe(std::uint32_t owner, const hb::shared::game::appearance& look, std::uint8_t action,
		             std::size_t frame, std::span<const equipped_visual> worn, double world_x, double world_y,
		             double now);
		// The owner's left-behind silhouettes, oldest first; drawn just before the owner's body.
		void draw_trail(std::uint32_t owner, entity_renderer& renderer, const camera& view, double now) const;
		// The standing shimmer around the owner's body, drawn over it; fades in once the owner stops moving.
		void draw_shimmer(std::uint32_t owner, entity_renderer& renderer, const hb::shared::game::appearance& look,
		                  std::uint8_t action, std::size_t frame, std::span<const equipped_visual> worn, int x, int y,
		                  double now) const;
		// Drops faded silhouettes and owners not drawn for a while; once per frame.
		void prune(double now);

	private:
		// --- the look (one pick shipped; tune here) ---
		static constexpr color smoke_color{14, 10, 22, 0}; // near-black with a cold violet cast; alpha is per draw
		static constexpr double trail_life_seconds = 0.8;      // a silhouette's whole fade
		static constexpr double capture_spacing_pixels = 9.0;  // world px moved between silhouettes
		static constexpr std::size_t max_trail_per_owner = 12; // caps a fast mover's trail
		static constexpr int trail_peak_alpha = 70;            // the newest silhouette; never opaque
		static constexpr double trail_rise_pixels = 6.0;       // smoke drifts up this far over its life
		static constexpr double trail_spread_pixels = 3.0;     // and widens into two soft halves this far apart
		static constexpr double trail_half_share = 0.5;        // each half carries half the silhouette's alpha
		static constexpr double still_after_seconds = 0.25;    // no capture this long = standing still
		static constexpr double shimmer_fade_in_seconds = 0.5; // the shimmer eases in after stopping
		static constexpr int shimmer_min_alpha = 18;
		static constexpr int shimmer_max_alpha = 42;
		static constexpr double shimmer_pulse_hz = 0.7;
		static constexpr double shimmer_orbit_pixels = 2.5;    // the two wisps sway this far around the body
		static constexpr double shimmer_orbit_hz = 0.45;
		static constexpr double shimmer_bob_ratio = 2.0;       // the wisps bob twice per sway, a figure-eight
		static constexpr double pulse_mid = 0.5;               // maps sin's -1..1 onto 0..1
		static constexpr double forget_owner_seconds = 5.0;    // an owner not drawn this long is dropped

		struct sample
		{
			hb::shared::game::appearance look{};
			std::uint8_t action = 0;
			std::size_t frame = 0;
			std::vector<equipped_visual> worn;
			double world_x = 0.0;
			double world_y = 0.0;
			double born = 0.0;
		};
		struct owner_state
		{
			double last_capture_x = 0.0;
			double last_capture_y = 0.0;
			double last_capture_time = -1.0; // < 0 = never captured
			double last_seen = 0.0;
			std::vector<sample> trail; // oldest first
		};

		[[nodiscard]] static color smoke(int alpha);

		std::unordered_map<std::uint32_t, owner_state> m_owners;
	};

} // namespace hb::client
