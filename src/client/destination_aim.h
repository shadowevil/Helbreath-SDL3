#pragma once

#include "renderer.h"
#include "teleport_smoke.h"
#include "world_colors.h"

#include "shared/game/pathfinding.h" // tile_coord

#include <cstdint>
#include <string_view>

namespace hb::client
{

	class asset_archives;

	// The aim patch of a destination spell (Teleport, HB-0411): the teleport tiles' misty look as a single-tile patch
	// on the tile under the mouse, snapping tile to tile once the wind-up is done. A bad tile shows it red; a valid
	// click locks it to that tile, where it fades out over fade_seconds; a refusal unlocks it back to tracking.
	// Client-only: the caster sees it and nobody else. It decides nothing about the cast - the server validates.
	class destination_aim
	{
	public:
		// why a tile cannot be chosen (the journal's and the probe's word for it)
		enum class verdict : std::uint8_t
		{
			valid,
			out_of_range,
			not_walkable,
			occupied,
			own_tile,
		};

		// what one update changed, for the journal
		enum class change : std::uint8_t
		{
			none,
			snapped,   // the patch moved to a new tile (or appeared)
			hidden,    // the tracking patch went away
			faded_out, // the locked patch finished fading
		};

		// the tuning's `aim_patch` object in data/teleport_smoke.json; every key has a default
		void load(const asset_archives& archives);

		// One frame of state: `hover` is where the patch should track when `tracking` (eligible, pointer in the
		// world); a locked patch ignores both and only fades. Rebuilds the one-tile mist on a snap or a tint change.
		change update(renderer& target, double seconds, bool tracking, hb::shared::game::tile_coord hover,
		              verdict hover_verdict);

		// Bakes the one-tile field ahead of the first show (the arm, before the wind-up ends), so the first snap is
		// as cheap as every later one. Idempotent.
		void warm_up(renderer& target);

		// The click was valid: the patch stays on `tile`, stops following the mouse, and starts its fade.
		void lock(renderer& target, hb::shared::game::tile_coord tile);
		// The server refused the click: tracking resumes with the fade undone.
		void unlock();
		// Drop the patch at once (a map change leaves its tile behind).
		void reset();

		[[nodiscard]] teleport_smoke& smoke()
		{
			return m_smoke;
		}

		// --- read-outs for the agent probe ---
		[[nodiscard]] bool shown() const
		{
			return m_shown;
		}

		[[nodiscard]] bool locked() const
		{
			return m_locked;
		}

		[[nodiscard]] hb::shared::game::tile_coord tile() const
		{
			return m_tile;
		}

		[[nodiscard]] bool red() const
		{
			return m_shown && m_verdict != verdict::valid;
		}

		[[nodiscard]] verdict last_verdict() const
		{
			return m_verdict;
		}

		[[nodiscard]] double fade_remaining_seconds() const
		{
			return m_locked ? m_fade_remaining : 0.0;
		}

		[[nodiscard]] std::uint32_t snaps() const
		{
			return m_snaps;
		}

		[[nodiscard]] static std::string_view verdict_name(verdict value);

	private:
		static constexpr double default_fade_seconds = 1.5;     // user ruling 2026-10-08
		static constexpr color default_invalid_tint = world_colors::destination_invalid_tint;
		static constexpr double min_fade_seconds = 0.05;

		void show(renderer& target, hb::shared::game::tile_coord tile, const color& tint);
		void hide();

		teleport_smoke m_smoke;
		color m_valid_tint = world_colors::teleport_smoke_default; // the smoke's own colour, read back after the load
		color m_invalid_tint = default_invalid_tint;
		double m_fade_seconds = default_fade_seconds;
		bool m_warm = false;   // the field is baked (parked or shown)
		bool m_shown = false;  // a patch is built and drawing
		bool m_locked = false;
		hb::shared::game::tile_coord m_tile{};
		verdict m_verdict = verdict::valid;
		double m_fade_remaining = 0.0;
		std::uint32_t m_snaps = 0;
	};

} // namespace hb::client
