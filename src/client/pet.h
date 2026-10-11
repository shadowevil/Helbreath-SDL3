#pragma once

#include "camera.h"            // world_point
#include "renderer.h"          // color
#include "sprite_collection.h"

#include "shared/game/animation.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// A pendant's pet (HB-0437): what it is playing. The values ARE the sheet indices under sprites/pets/<name>/.
	enum class pet_action : std::uint8_t
	{
		idle,        // 00 - idle, stand and run all float the same
		attack,      // 01
		dash_attack, // 02
		cast,        // 03
		hit,         // 04
		dying,       // 05
		count,
	};

	inline constexpr std::size_t pet_action_count = static_cast<std::size_t>(pet_action::count);

	// One timing per sheet. Every action but dying loops while the owner holds the matching action.
	inline constexpr std::array<hb::shared::game::action_timing, pet_action_count> pet_action_timings{{
		{166, 4, true},  // idle: a slow float
		{74, 8, true},   // attack: the player's swing period
		{74, 8, true},   // dash_attack
		{80, 16, true},  // cast: the player's spell_charge period
		{64, 4, true},   // hit
		{80, 8, false},  // dying: holds its last frame
	}};

	// What each tier adds (the approved "version E - particles" mockup): rings, then what comes off them.
	struct pet_tier_look
	{
		int rings = 0;            // 0, 1, or 2 (the second is the first mirrored, so the orbs counter-rotate)
		int orb_trail = 0;        // previous ring frames drawn behind the orb, each fainter
		double orb_sparks = 0.0;  // sparks shed per second from each ring's orb
		double body_sparks = 0.0; // sparks in the pet's colour shed per second from the body
		double glow = 0.0;        // the additive glow over the angel in its colour
		double pool = 0.0;        // the ground light's size (0 = unlit: a shadow pool instead)
	};

	inline constexpr std::size_t pet_tier_count = 5;
	inline constexpr std::array<pet_tier_look, pet_tier_count> pet_tier_looks{{
		{0, 0, 0.0, 0.0, 0.0, 0.0},   // 0: the plain angel over a soft shadow
		{1, 0, 0.0, 1.8, 0.0, 1.0},   // 1: one ring, its light, an occasional body spark
		{2, 0, 0.0, 1.8, 0.15, 1.05}, // 2: two rings, a faint glow
		{2, 0, 4.8, 3.6, 0.2, 1.1},   // 3: the orbs shed sparks, steadier body sparkles
		{2, 2, 9.6, 7.2, 0.3, 1.15},  // 4: heavier orb sparks, an orb trail, a bigger light
	}};

	// One pet's registry row (entities.hba data/pets_registry.json).
	struct pet_entry
	{
		std::string internal_name;
		int draw_y_offset = 0;
		color tint{255, 255, 255, 255}; // the pet's own colour: its light, glow and body sparks
		// per facing, the body's centre from the anchor (measured off the art); empty -> frame-box fallback
		std::vector<std::array<double, 2>> body_centre;
	};

	// A short-lived additive spark in world px.
	struct pet_spark
	{
		double x = 0.0;
		double y = 0.0;
		double vx = 0.0;
		double vy = 0.0;
		double life = 0.0;
		double max_life = 0.0;
		double brightness = 1.0; // peak alpha share (0..1)
		color tint{255, 255, 255, 255};
	};

	// A pet as the client sees it: anchored to its owner and animated on its own clock.
	class pet
	{
	public:
		// summoned: brought out this moment (the flash plays); otherwise it was already out and appears quietly
		pet(std::uint32_t owner_id, std::uint8_t pet_id, std::uint8_t tier, bool summoned);

		[[nodiscard]] std::uint32_t owner_id() const { return m_owner_id; }
		[[nodiscard]] std::uint8_t pet_id() const { return m_pet_id; }
		[[nodiscard]] std::uint8_t tier() const { return m_tier; }
		[[nodiscard]] pet_action action() const { return m_action; }
		[[nodiscard]] std::uint8_t facing() const { return m_facing; }

		// A re-sent appearance (a pendant swap re-announces the same pet object): owner, angel and tier are replaced,
		// and a summoned one re-plays the summon flash. The art and colour follow the pet id every frame.
		void restate(std::uint32_t owner_id, std::uint8_t pet_id, std::uint8_t tier, bool summoned);

		// Follows the owner: a different action restarts at its first step, the facing always tracks.
		void follow(pet_action wanted, std::uint8_t facing);
		void advance(double step_seconds);

		// The step within the current action's cycle and the sheet frame it draws.
		[[nodiscard]] std::size_t frame_index(std::size_t frames_per_direction) const;

		// The pet's own anchor eases toward the owner's (exponential, so frame-rate independent); the first
		// placement, a re-summon or a jump past snap_distance lands at once instead of gliding across the map.
		void ease_toward(const world_point& target, double step_seconds, double rate, double snap_distance);
		// Where the anchor would be `extra_seconds` past the last step, without committing it (render sub-steps).
		[[nodiscard]] world_point anchor_at(const world_point& target, double extra_seconds, double rate) const;

		// Seconds since the summon flash began (< 0 = none playing).
		[[nodiscard]] double flash_elapsed() const { return m_flash_elapsed; }

		std::vector<pet_spark>& sparks() { return m_sparks; }
		[[nodiscard]] const std::vector<pet_spark>& sparks() const { return m_sparks; }

	private:
		static constexpr double flash_off = -1.0;

		std::uint32_t m_owner_id = 0;
		std::uint8_t m_pet_id = 0;
		std::uint8_t m_tier = 0;
		pet_action m_action = pet_action::idle;
		std::uint8_t m_facing = 0;
		double m_action_elapsed = 0.0;
		double m_flash_elapsed = flash_off; // a summoned pet starts under its flash (the constructor)
		world_point m_anchor;
		bool m_anchored = false; // false until first placed, and again after a re-summon: the next placement snaps
		std::vector<pet_spark> m_sparks;
	};

	// The pets' registry and their sheets, loaded on first sight.
	class pet_art
	{
	public:
		// Reads data/pets_registry.json once; later calls are free.
		void ensure_registry(const asset_archives& archives);
		[[nodiscard]] const pet_entry* entry_of(std::uint8_t pet_id) const;
		// The pet's six action sheets, or nullptr when the registry or the art is missing.
		[[nodiscard]] sprite_collection* sheets_of(std::uint8_t pet_id, renderer& target,
		                                           const asset_archives& archives);
		// The registry's sound ids (sounds.json): the summon for a tier (the last authored one past the list),
		// and the unsummon; empty = none authored.
		[[nodiscard]] std::string_view summon_sound(std::uint8_t tier) const;
		[[nodiscard]] std::string_view unsummon_sound() const { return m_unsummon_sound; }

	private:
		static constexpr std::string_view registry_path = "data/pets_registry.json";
		static constexpr std::string_view sheet_group_prefix = "sprites/pets/";
		static constexpr std::size_t rgb_channel_count = 3;
		static constexpr std::size_t body_centre_axes = 2; // x, y

		bool m_registry_read = false;
		std::unordered_map<std::uint8_t, pet_entry> m_entries;
		std::vector<std::string> m_summon_sounds; // by tier
		std::string m_unsummon_sound;
		// nullptr = tried and missing, so a broken pet warns once
		std::unordered_map<std::uint8_t, std::unique_ptr<sprite_collection>> m_sheets;
	};

} // namespace hb::client
