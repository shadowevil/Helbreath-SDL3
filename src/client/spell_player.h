#pragma once

#include "effect_player.h" // blend_mode + the baked effect blocks the spells compose

#include "shared/game/direction.h" // the 8-way facing (same one the player turns by)

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hb::client
{

class asset_archives;
class camera;
class renderer;

// The client-side magic layer: data-driven spells (data/spells.json) that turn into moving projectiles
// built from the baked effect blocks (effect_player). A spell is essentially a display_id - the CLIENT owns
// how it looks (which effects, direction frames, speed, impact window + repeats); the SERVER owns the game
// logic via the cache and will broadcast which spell + facing to play. For now it is 100% client-side: you
// arm a spell in the spell book and click a target tile. The travel direction is an INPUT (caller-supplied
// via direction_to(), the same facing the player turns by; server-broadcast later). See design/effects.md.
class spell_player
{
public:
	explicit spell_player(effect_player& effects) : m_effects(effects) {}

	// Load data/spells.json (data-driven spell construction). False if the file is absent/empty.
	bool load(asset_archives& archives);
	// Preload the effects every spell composes (so each per-frame draw is a pure lookup). Call after load().
	void preload(renderer& target, asset_archives& archives);

	// A spell's identity for the spell book: its display_id and its raw interim name (server names later).
	struct spell_entry
	{
		std::string id;
		std::string name;
	};
	[[nodiscard]] const std::vector<spell_entry>& spells() const { return m_list; }

	// Cast `spell_id` from (from_x, from_y) toward (to_x, to_y) facing `dir`. from/to are GROUND world px
	// (the caster and target TILE centres) - they set the direction, the depth tile, and the impact spot.
	// launch_height raises the bolt visually off the ground at the origin (e.g. ~75% up the caster's body),
	// tapering to the ground by the target, WITHOUT changing its depth. dir is supplied by the caller (the
	// server will broadcast it later). No-op for an unknown id.
	void cast(std::string_view spell_id, hb::shared::game::direction dir, double from_x, double from_y,
	          double to_x, double to_y, double launch_height);

	void update(double step_seconds);
	void clear() { m_missiles.clear(); }

	// World-layering seam (mirrors effect_player): each live missile is a world drawable the in-game screen
	// interleaves into its depth-sorted world pass, so a bolt is occluded by nearer objects and draws over
	// farther ones. `anchor` gives the bolt's CURRENT world point (it moves, so its depth tile changes).
	[[nodiscard]] std::size_t world_sprite_count() const { return m_missiles.size(); }
	void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
	void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;
	// Draw the bolt's (or impact's) drop shadow under `projection`: its ground silhouette offset by the live
	// flight elevation, so a high bolt's shadow trails along the sun/moon direction. No-op unless the active
	// effect casts a shadow (a light-emitting projectile makes light, not a shadow).
	void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
	                       const shadow_projection& projection) const;

	// Append every in-flight bolt's (and arriving impact's) light to `out`, at its current world position and
	// elevation, with the spell's tint/intensity overrides applied and the impact's intensity fading as its
	// burst ends. The in-game screen gathers these plus the preview effects' lights into the light pass.
	void collect_lights(std::vector<effect_player::live_light>& out) const;

private:
	// A spell's client-side construction (its "display" side). Authored in data/spells.json.
	struct spell_def
	{
		std::string id;
		std::string name;              // raw interim display text (server-authored names come later)
		std::string projectile_effect; // the flying effect; ITS OWN frames_per_direction (from effects.json)
		                               // says how it splits into facings - not a spell property
		double speed_tiles = 9.0;      // MOVEMENT speed in tiles/sec (how fast it crosses to the target tile);
		                               // flight time = distance / speed. Animation speed is the EFFECT's
		                               // frame_ms, not this.
		bool projectile_repeat = true; // loop the animation for the whole flight (true) vs play it once then
		                               // hold the last frame (false). Each cycle runs at the effect's frame_ms.
		std::optional<effect_player::blend_mode> projectile_blend; // OPTIONAL override; nullopt = effect default
		std::optional<color> projectile_light_tint;      // spell override of the projectile effect's light tint
		std::optional<float> projectile_light_intensity; // spell override of its light intensity (nullopt = effect)
		int count = 1;                 // how many projectiles the cast fires
		double spawn_x = 0.0;          // where they spawn on the caster's tile: px offset from the tile centre
		double spawn_y = 0.0;          // (negative y = higher up, e.g. from the torso rather than the feet)
		double spawn_interval = 0.08;  // seconds between successive shots when count > 1 (a volley)
		std::string impact_effect;     // the one-shot burst played on arrival (plays its window ONCE)
		int impact_start = 0;          // first frame of the impact window
		int impact_count = 1;          // frames in the impact window
		std::optional<effect_player::blend_mode> impact_blend; // OPTIONAL override; nullopt = effect default
		std::optional<color> impact_light_tint;      // spell override of the impact effect's light tint
		std::optional<float> impact_light_intensity; // spell override of its light intensity (nullopt = effect)
	};

	struct missile
	{
		const spell_def* def = nullptr; // into m_defs (stable; m_defs is filled once at load)
		int dir = 0;                    // 0-7, indexes the projectile sheet's directional block
		double from_x = 0.0;
		double from_y = 0.0;
		double to_x = 0.0;
		double to_y = 0.0;
		double flight_seconds = 0.0; // constant-speed travel time (distance / speed)
		double elapsed = 0.0;        // seconds since the CAST (shared across a volley)
		double delay = 0.0;          // this shot's launch delay within a volley (0 for the first)
		double launch_height = 0.0;  // px the bolt sits above the ground at the origin (draw-only; tapers to 0)
	};

	[[nodiscard]] double impact_seconds(const spell_def& def) const; // the impact burst's total play time

	effect_player& m_effects;
	std::unordered_map<std::string, spell_def> m_defs;
	std::vector<spell_entry> m_list; // authored order, for the spell book Magic tab
	std::vector<missile> m_missiles;
};

} // namespace hb::client
