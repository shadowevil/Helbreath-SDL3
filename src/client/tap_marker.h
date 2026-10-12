#pragma once

#include "camera.h"   // world_point
#include "renderer.h" // renderer, texture, color

#include <cstddef>
#include <memory>
#include <vector>

namespace hb::client
{

	// HB-0400: the tap marker - a flat 2:1 ring lying on the ground where a walk click landed. It eases out from a
	// dot to its full size, brightest at the rim with the glow reaching inward, and fades. Each step of its life is
	// baked once (first draw) into an exact-size frame and drawn 1:1, additively: no art is ever scaled.
	// It glows the same by day and night: drawn after the lighting pass, masked by the depth stamp so every sprite
	// still covers it (user, 2026-10-07).
	class tap_marker
	{
	public:
		// One live ring, in WORLD px; its age decides its frame and its fade.
		struct ring
		{
			world_point at{};
			double age_seconds = 0.0;
		};

		// The Graphics setting (graphics_settings::tap_marker), applied live: off drops every ring and spawns none,
		// so nothing is baked either.
		void set_enabled(bool enabled);
		// A new ring at a ground point; the oldest is dropped past max_live_rings. False, spawning nothing, while
		// disabled.
		bool spawn(world_point at);
		// Ages every ring by real frame time and retires the finished ones.
		void update(double frame_seconds);
		// Draws the live rings into the world layer; origin_x/y is the camera's screen pixel of world (0,0). With
		// `depth_masked`, every stamped sprite pixel covers the ring (the after-lighting pass); a frame whose stamp
		// cannot be read draws it unmasked.
		void draw(renderer& target, int origin_x, int origin_y, bool depth_masked);
		// Drops every ring (a map left behind); the baked frames are kept.
		void clear();

		[[nodiscard]] const std::vector<ring>& rings() const { return m_rings; }
		// A ring's life in [0, 1]: 0 at the tap, 1 as it vanishes.
		[[nodiscard]] static double progress_of(const ring& r);

	private:
		// THE LOOK (user-tuned preview, 2026-10-07). Lengths are authored in the preview's OUTPUT px and become
		// world px through one factor: the 800x600 world view reaches the window at 1.8x (1080p) to 2.4x (1440p),
		// so ~2 output px per world px, and the preview's 32 px radius is half a tile on the ground.
		static constexpr double life_seconds = 0.35;
		static constexpr double world_px_per_preview_px = 0.5;
		static constexpr double preview_start_radius = 6.0;  // the dot it grows from
		static constexpr double preview_final_radius = 32.0; // the size it fades at
		static constexpr double start_radius = preview_start_radius * world_px_per_preview_px;
		static constexpr double final_radius = preview_final_radius * world_px_per_preview_px;
		// The radial profile, in the un-squashed circle: clear inside the glow, rising to the rim, nothing outside.
		static constexpr double glow_depth_share = 0.35; // how far inward the glow reaches, as a share of the radius
		static constexpr double rim_shoulder_inset = 2.0 * world_px_per_preview_px; // inside the rim: the shoulder
		static constexpr double rim_shoulder_level = 0.55;
		static constexpr double rim_peak_inset = 1.0 * world_px_per_preview_px; // the brightest band
		static constexpr double rim_peak_level = 0.95;
		static constexpr double rim_outer_reach = 1.5 * world_px_per_preview_px; // gone this far past the radius
		// Lying on the ground: the iso view halves a circle's height.
		static constexpr double iso_squash = 2.0;
		// The fade: in over the first share of life, then out along 1 - t^power.
		static constexpr double fade_in_share = 0.15;
		static constexpr double fade_out_power = 1.6;
		// One baked frame per 60 Hz frame of its life (0.35 s x 60 = 21), the last one included.
		static constexpr int frame_count = 21;
		// Each texel averages this many samples per axis, so the sub-pixel rim edges stay smooth at world size.
		static constexpr int samples_per_axis = 4;
		// A tap every 50 ms keeps seven alive; past this, an agent spamming clicks drops the oldest.
		static constexpr std::size_t max_live_rings = 16;
		// The bake reports its cost only past these (user, 2026-10-07: "report only when costly"). Measured
		// 2026-10-07 (math alone): 21 frames, 9927 texels, 39 KiB, 1-2 ms Release and 5-7 ms Debug; past these it
		// costs the tap's frame a whole 60 Hz frame.
		static constexpr double costly_bake_ms = 16.0;
		static constexpr std::size_t bytes_per_kibibyte = 1024;
		static constexpr std::size_t costly_bake_bytes = 256 * bytes_per_kibibyte;

		// The depth mask: a row above every row the stamp can hold (they start at 0), so any sprite pixel sorts in
		// front of the ring and hides it by its coverage, as drawing it under the sprites would.
		static constexpr float row_above_every_sprite = -1.0f;
		static constexpr float mask_row_softness = 1.0f; // with the row above: every stamped row is fully in front

		// A texel's centre, half a pixel in: frames are odd-sized, so the ring's centre is the middle texel's centre.
		static constexpr double texel_center = 0.5;

		// One step of the ring's life, at its exact size; the ring's centre sits at the texture's centre.
		struct frame
		{
			std::unique_ptr<texture> image;
			int width = 0;
			int height = 0;
		};

		// One point of the radial profile: its level at a distance from the centre (world px).
		struct profile_stop
		{
			double at = 0.0;
			double level = 0.0;
		};

		void bake(renderer& target);
		// Where the ring's centre sits inside a frame of this size: the middle texel's centre.
		[[nodiscard]] static double frame_center(int size);
		[[nodiscard]] static double radius_at(double progress);
		// The rim profile's level at `distance` from the centre of a ring of `radius` (both world px).
		[[nodiscard]] static double profile_at(double distance, double radius);
		[[nodiscard]] static double fade_at(double progress);
		[[nodiscard]] static std::size_t frame_index_at(double progress);

		bool m_enabled = true;
		std::vector<ring> m_rings;
		std::vector<frame> m_frames; // empty until the first draw with a ring to show
	};

} // namespace hb::client
