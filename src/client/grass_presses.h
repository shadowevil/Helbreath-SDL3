#pragma once

#include "grass_bake.h"
#include "shadow.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace hb::client
{
	// What presses the grass over time (HB-0742; user, 2026-10-24: "we need to keep a smooth transition between
	// displacement"). A body's press eases in when it arrives; where it leaves, the grass stays down a moment and then
	// eases back up; a moving body leaves a short trail of such presses; and a change of contact shape (stand -> lying)
	// lets the old shape go the same way while the new one eases in. All of it runs on elapsed seconds, never frames.
	class grass_presses
	{
	public:
		// a press reaches full strength this long after a body arrives
		static constexpr double press_in_seconds = 0.15;
		// grass a body has left stays pressed this long before it starts to recover (user, 2026-10-24: "drop it back to
		// 500ms", after the first 1 s)
		static constexpr double hold_seconds = 0.5;
		// and then takes this long to stand back up, eased at both ends (smoothstep) so it flows up and settles (user,
		// 2026-10-30: "speed up the recoil of the grass blades by 50%", was 0.8 s)
		static constexpr double spring_back_seconds = 0.53;
		// a moving body leaves a trail press every this many px of travel, on grass only (HB-0742 audit: half the
		// presses of 8 px)
		static constexpr double trail_spacing_px = 16.0;
		// the most trail presses one body holds; past it the faintest is released early (springs back from now), never
		// dropped, so the grass flows up instead of snapping
		static constexpr std::size_t max_trail_per_body = 3;
		// the most fading presses held at once; past it the faintest go first
		static constexpr std::size_t max_fading = 256;
		// smoothstep's 3r^2 - 2r^3, the spring-back's ease
		static constexpr double smoothstep_a = 3.0;
		static constexpr double smoothstep_b = 2.0;

		// Starts a frame `seconds` after the last: ages what is fading and forgets which bodies were seen.
		void begin_frame(double seconds);
		// One body pressing this frame, keyed by its object id, at its draw anchor (world px); `lying` for a corpse;
		// `on_grass` whether its anchor stands on grass (a trail is left only there).
		void body(std::uint32_t key, double x, double y, const shadow_caster::contact_shape& contact, bool lying,
		          bool on_grass);
		// Ends the frame: a body not seen this frame starts fading where it was; the pressers are ready, the live
		// bodies first and then the fading by strength, so a crowd past the fill's per-tile cap drops its faintest.
		void end_frame();
		// This frame's pressers (valid until the next begin_frame).
		[[nodiscard]] std::span<const grass_bake::presser> pressers() const { return m_pressers; }
		// how many of pressers() are live bodies (they come first; the rest are fading)
		[[nodiscard]] std::size_t body_count() const { return m_bodies.size(); }
		// A map change, or displacement turned off: nothing carries over.
		void clear();
		// HB-0884: moves on whenever press shapes are let go, so a shape's address seen again may hold another shape
		[[nodiscard]] std::uint64_t shapes_version() const { return m_shapes_version; }
#ifdef DEF_CLAUDE_TESTING
		// press_bench live_path (HB-0748): build the press fields with the old brute force; every shape is rebuilt
		void use_reference_shapes(bool on)
		{
			m_reference_shapes = on;
			clear();
		}
#endif

	private:
		struct tracked
		{
			double x = 0.0;
			double y = 0.0;
			const shadow_caster::contact_shape* contact = nullptr;
			double strength = 0.0;
			double trail_x = 0.0; // where the last trail press was left
			double trail_y = 0.0;
			bool lying = false;
			bool seen = false;
		};
		struct fading
		{
			double x = 0.0;
			double y = 0.0;
			const shadow_caster::contact_shape* contact = nullptr;
			double strength = 0.0; // at the moment it was left (or released early)
			double age = 0.0;      // seconds since
			std::uint32_t owner = 0;
			bool trail = false; // a held trail press, counted against its body's max_trail_per_body
		};

		void fade_from(double x, double y, const shadow_caster::contact_shape* contact, double strength,
		               std::uint32_t owner, bool trail);
		[[nodiscard]] static double strength_now(const fading& press);
		// the press field of a contact shape, built the first time it is asked for
		[[nodiscard]] const grass_bake::press_shape& press_of(const shadow_caster::contact_shape& contact);

		double m_seconds = 0.0; // this frame's step
		std::uint64_t m_contact_generation = 0; // the shadow casters' shapes this state points at
		std::unordered_map<std::uint32_t, tracked> m_bodies;
		std::vector<fading> m_fading;
		std::unordered_map<const shadow_caster::contact_shape*, grass_bake::press_shape> m_shapes;
		std::uint64_t m_shapes_version = 0;
		std::vector<grass_bake::presser> m_pressers;
#ifdef DEF_CLAUDE_TESTING
		bool m_reference_shapes = false;
#endif
	};
}
