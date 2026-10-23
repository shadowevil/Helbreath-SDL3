#pragma once

#include "renderer.h" // renderer, texture

#include <cstddef>
#include <memory>
#include <span>
#include <vector>

namespace hb::client
{

	// A flat 2:1 ring lying on the ground, baked once per radius into an exact-size white frame that the owner tints
	// and draws 1:1: no art is ever scaled. Lifted from the tap marker (HB-0400) so the fishing ripples (HB-0715)
	// share the one bake; each owner picks its radii and its rim profile.
	struct ground_ring_profile
	{
		double glow_depth_share = 0.0;   // how far inward the glow reaches, as a share of the radius
		double rim_shoulder_inset = 0.0; // world px inside the rim: the shoulder
		double rim_shoulder_level = 0.0;
		double rim_peak_inset = 0.0;     // world px inside the rim: the brightest band
		double rim_peak_level = 0.0;
		double rim_outer_reach = 0.0;    // gone this far past the radius (world px)
	};

	class ground_ring_frames
	{
	public:
		// One radius's frame; the ring's centre sits at the frame's centre (frame_center).
		struct frame
		{
			std::unique_ptr<texture> image;
			int width = 0;
			int height = 0;
		};

		// What a bake cost, for the owner's "report only when costly" check.
		struct bake_cost
		{
			std::size_t texels = 0;
			std::size_t bytes = 0;
			double milliseconds = 0.0;
			double samples_per_texel = 0.0;
		};

		// One frame per radius (world px), in the order given; replaces any earlier bake.
		bake_cost bake(renderer& target, const ground_ring_profile& profile, std::span<const double> radii);

		[[nodiscard]] bool empty() const { return m_frames.empty(); }
		[[nodiscard]] std::size_t size() const { return m_frames.size(); }
		[[nodiscard]] const frame& at(std::size_t index) const { return m_frames[index]; }

		// Where the ring's centre sits inside a frame of this size: the middle texel's centre (frames are odd-sized).
		[[nodiscard]] static double frame_center(int size);

	private:
		// Lying on the ground: the iso view halves a circle's height.
		static constexpr double iso_squash = 2.0;
		// Each texel averages this many samples per axis, so the sub-pixel rim edges stay smooth at world size.
		static constexpr int samples_per_axis = 4;
		// A texel's centre, half a pixel in.
		static constexpr double texel_center = 0.5;

		// The rim profile's level at `distance` from the centre of a ring of `radius` (both world px).
		[[nodiscard]] static double profile_at(const ground_ring_profile& profile, double distance, double radius);

		std::vector<frame> m_frames;
	};

} // namespace hb::client
