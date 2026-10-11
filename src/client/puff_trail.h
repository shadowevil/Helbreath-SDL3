#pragma once

#include "renderer.h" // color (a puff's tint)

#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The "puff trail" display (effects.json `puff_trail` block): a status whose display_id names such an effect
	// leaves staggered, fading puffs of the effect's art on the tile its host stood on, so a poisonous creature
	// seems to leave clouds behind. Data only - the next aura is an effects.json record, not code.
	struct puff_trail_spec
	{
		// What the cloud is sized to: the host's art bounds (the default), or the art's own native size.
		enum class size_mode
		{
			host,
			art
		};

		static constexpr double default_spawn_min_ms = 600.0;
		static constexpr double default_spawn_max_ms = 1000.0;
		static constexpr double default_fade_in_ms = 500.0;
		static constexpr double default_hold_ms = 300.0;
		static constexpr double default_fade_out_ms = 700.0;
		static constexpr double min_phase_ms = 1.0;       // a fade phase divides the ramp, so never zero
		static constexpr double max_size_scale = 8.0;     // authored data is clamped, never trusted
		static constexpr std::uint8_t opaque = 255;
		static constexpr double max_rise_host_share = 2.0; // of the host's height
		static constexpr double max_rise_px = 512.0;

		size_mode size = size_mode::host;
		double size_scale = 1.0;
		double spawn_min_ms = default_spawn_min_ms; // the gap between spawns is drawn from [min, max]
		double spawn_max_ms = default_spawn_max_ms;
		double fade_in_ms = default_fade_in_ms;
		double hold_ms = default_hold_ms;
		double fade_out_ms = default_fade_out_ms;
		std::uint8_t alpha = opaque;     // the peak, reached through the hold
		std::optional<color> tint;       // replaces the effect's own colour-mod when present
		// A decal under bodies (ground), a cloud depth-sorted with them (air), or drawn over every body (over).
		enum class layer_mode
		{
			ground,
			air,
			over
		};
		layer_mode layer = layer_mode::air;
		// Where the cloud sits on the spawn point: its bottom edge at the host's feet and growing up from there
		// (feet), or centred on the ground point (centre).
		enum class anchor_mode
		{
			centre,
			feet
		};
		anchor_mode anchor = anchor_mode::centre;
		// What a puff is fixed to: the exact world position it was left at (a trail along a walking host), or the
		// centre of that tile.
		enum class anchor_to_mode
		{
			position,
			tile
		};
		anchor_to_mode anchor_to = anchor_to_mode::position;
		// The drift up over the puff's life: px plus a share of the host's own height. Both 0 = no rise.
		double rise_px = 0.0;
		double rise_host_share = 0.0;
		// Multipliers on the base size at birth and at the end of life; 1 and 1 = no growth.
		double scale_start = 1.0;
		double scale_end = 1.0;

		[[nodiscard]] double life_ms() const { return fade_in_ms + hold_ms + fade_out_ms; }
		// The puff's alpha `age_ms` after it spawned: ramp up, hold at `alpha`, ramp down; 0 outside its life.
		[[nodiscard]] std::uint8_t alpha_at(double age_ms) const;
		// How far through its rise and growth the puff is, 0..1, eased out: quick off the ground, slowing as it thins.
		[[nodiscard]] double eased_at(double age_ms) const;
	};

	// One live puff: fixed to the tile it spawned on, so it stays behind when its host walks on.
	struct puff
	{
		std::string effect_id;      // the effects.json record (art + sheet) it draws
		puff_trail_spec spec;       // copied, so a reload of the data cannot dangle it
		int tile_x = 0;
		int tile_y = 0;
		double world_x = 0.0;       // the spawn point on the ground (the host's foot), world px
		double world_y = 0.0;
		double scale = 1.0;         // art px -> world px, uniform, before the spec's growth
		double reference = 1.0;     // the art's widest frame in art px: the cloud's box edge is this x scale
		double rise_total_px = 0.0; // the whole drift, resolved against the host's height at spawn
		int frame_start = 0;        // the art window it plays through, at frame_ms
		int frame_count = 1;
		double frame_ms = 70.0;
		double born_seconds = 0.0;  // on the status-aura clock
	};

	// What a spawn needs; the screen measures it (host bounds, the art) only when a spawn is actually due.
	struct puff_request
	{
		std::uint32_t host_id = 0;
		std::string_view effect_id;
		const puff_trail_spec* spec = nullptr;
		int tile_x = 0;
		int tile_y = 0;
		double world_x = 0.0;
		double world_y = 0.0;
		double scale = 1.0;
		double reference = 1.0;
		double rise_total_px = 0.0;
		int frame_start = 0;
		int frame_count = 1;
		double frame_ms = 70.0;
		double now_seconds = 0.0;
	};

	// Every emitter and puff on screen. An emitter exists for as long as its host carried the status on the
	// frame just built; the puffs outlive it and finish their fade (status ended, host gone or dead).
	class puff_trail_field
	{
	public:
		// Bounds the live puffs, so a flood of poisonous hosts cannot grow the list without limit.
		static constexpr std::size_t max_live_puffs = 512;

		// Per frame, around the status pushes: begin, any number of due()/spawn(), then end drops the emitters
		// whose host did not carry the status this frame.
		void begin_frame();
		// Marks the host's emitter present (making it on first sight, its first spawn staggered by chance) and
		// says whether a puff is due now.
		[[nodiscard]] bool due(std::uint32_t host_id, std::string_view effect_id, const puff_trail_spec& spec,
		                       double now_seconds);
		// Adds the puff and schedules the emitter's next one, a jittered gap away.
		void spawn(const puff_request& request);
		void end_frame();
		// Retires the puffs whose life is over.
		void update(double now_seconds);
		void clear();

		[[nodiscard]] std::size_t size() const { return m_puffs.size(); }
		[[nodiscard]] const puff& at(std::size_t index) const { return m_puffs[index]; }

	private:
		struct emitter
		{
			std::uint32_t host_id = 0;
			std::string effect_id;
			double next_spawn_seconds = 0.0;
			bool seen = false;
		};

		[[nodiscard]] emitter* find(std::uint32_t host_id, std::string_view effect_id);
		[[nodiscard]] double gap_seconds(const puff_trail_spec& spec);

		static constexpr std::uint32_t rng_seed = 0x50554646u; // fixed: a visual jitter, never gameplay

		std::vector<emitter> m_emitters;
		std::vector<puff> m_puffs;
		std::mt19937 m_rng{rng_seed};
	};

} // namespace hb::client
