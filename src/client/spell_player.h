#pragma once

#include "effect_player.h" // blend_mode + the baked effect blocks the spells compose

#include "shared/game/direction.h" // the 8-way facing (same one the player turns by)

#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hb::client
{

class asset_archives;
class camera;
class renderer;

// The client-side magic layer: data-driven spells (data/spells.json) that turn into moving projectiles and
// impact bursts built from the baked effect blocks (effect_player). A spell is a display_id - the CLIENT owns
// how it looks (which effects, direction frames, speed, impact window + repeats); the SERVER owns the game
// logic via the cache and will broadcast which spell + facing to play. For now it is 100% client-side: you
// arm a spell in the spell book and click a target tile. The travel direction is an INPUT (caller-supplied
// via direction_to(), the same facing the player turns by; server-broadcast later). See design/effects.md.
//
// A spell's projectile and impact are each a LIST of effect LAYERS: multiple effects composited together,
// each individually controlled (frames, blend, speed, spawn height, and a per-layer particle emitter that
// can spawn several scattered instances). A single-effect layer is the common case (one object = one layer).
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
	// launch_height raises a bolt visually off the ground at the origin (e.g. ~75% up the caster's body),
	// tapering to the ground by the target, WITHOUT changing its depth (a projectile layer may override it
	// with its own spawn_height). dir is supplied by the caller (server-broadcast later). No-op for an
	// unknown id.
	void cast(std::string_view spell_id, hb::shared::game::direction dir, double from_x, double from_y,
	          double to_x, double to_y, double launch_height);

	// Seconds the caster must stand still for `spell_id` - its cast time, derived from the volley jitter
	// (uniform = 0, instant). The in-game screen locks the player's movement this long after the cast. 0 for
	// an unknown id.
	[[nodiscard]] double cast_length(std::string_view spell_id) const;

	void update(double step_seconds);
	void clear() { m_live.clear(); }

	// World-layering seam (mirrors effect_player): each live effect instance is a world drawable the in-game
	// screen interleaves into its depth-sorted world pass, so a bolt/burst is occluded by nearer objects and
	// draws over farther ones. `anchor` gives an instance's CURRENT GROUND world point (its depth tile).
	[[nodiscard]] std::size_t world_sprite_count() const { return m_live.size(); }
	void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
	void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;
	// Draw an instance's drop shadow under `projection`: its ground silhouette offset by the live flight
	// elevation. No-op unless the effect casts a shadow (a light-emitting effect makes light, not a shadow).
	void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
	                       const shadow_projection& projection) const;

	// Append every live instance's light to `out`, at its current world position and elevation, with the
	// layer's tint/intensity overrides applied and the impact's intensity fading as its burst ends. The
	// in-game screen gathers these plus the preview effects' lights into the light pass.
	void collect_lights(std::vector<effect_player::live_light>& out) const;

private:
	// A random spread applied to an emitter's spawn points, as a FRACTION of the effect's own sprite radius
	// (so it scales with the sprite). Elliptical (2:1) so the spread lands ACROSS the isometric ground.
	struct scatter_spec
	{
		bool enabled = false;
		double min_fraction = 0.0; // inner radius (0 = fills to the centre); fraction of the sprite radius
		double max_fraction = 0.0; // outer radius; e.g. 2.0 = out to double the sprite radius
	};

	// How a VOLLEY's `count` shots are spread over TIME - and, since a streamed cast holds the caster in
	// place, this also sets the spell's cast_length. `uniform` launches every shot at once (instant cast);
	// the jitter levels give each shot a random delay within a window that grows with the level, so the
	// missiles stream out one after another over a longer, slower cast the player must stand through.
	enum class jitter_mode
	{
		uniform,       // all shots at once - instant, no stationary hold
		small_jitter,  // a short, snappy stream
		medium_jitter, // a moderate stream
		large_jitter,  // a long, drawn-out stream
	};

	// A volley-wide spread of the TARGET: each of the spell's `count` shots aims at its OWN random ground
	// point in a `radius`-tile disk OR a `width` x `height`-tile rectangle around the aim spot (on the floor).
	// A shot's projectile and its impact share that point, so the missiles fan out and each one bursts where
	// it lands - an area barrage (a Mass volley). Distinct from an emitter's scatter_spec, which spreads the
	// instances of ONE shot in place. Shape: width+height (both > 0) selects a rectangle; else radius a disk.
	struct spread_spec
	{
		bool enabled = false;
		double radius_tiles = 0.0; // disk radius (tiles) - used when width/height are 0
		double width_tiles = 0.0;  // rectangle width in tiles (x); > 0 with height selects a rectangle
		double height_tiles = 0.0; // rectangle depth in tiles (y, floor-squashed like the disk case)
	};

	// Where a layer's instances spawn around the origin: explicit offset points, a total instance count
	// (cycling the offsets), and an optional random scatter added to each.
	struct emitter_position
	{
		std::vector<std::pair<double, double>> offsets{{0.0, 0.0}}; // [x, y] px anchors from the origin
		int count = 0;                                             // total instances; 0 = one per offset
		scatter_spec scatter;
	};

	// When a projectile/impact holds MULTIPLE layers, how a cast picks which one(s) fire:
	//   all         - every layer plays together (composited) - e.g. two fountains at once
	//   single      - always the first layer
	//   order       - cycle to the next layer each cast (round-robin across casts)
	//   random      - an INDEPENDENT random layer for EACH shot of the volley (per count)
	//   random_cast - one random layer, shared by every shot of the whole cast
	enum class layer_mode
	{
		all,
		single,
		order,
		random,
		random_cast,
	};

	// One effect layer of a spell's projectile or impact - a full, individually-controlled effect block.
	struct effect_layer
	{
		std::string effect;                             // the baked effect id (empty = an invisible timing layer)
		int frame_start = 0;                            // first frame of the (impact) window
		int frames = 1;                                 // impact: window length; projectile: uses the sheet's own
		                                                // directional frames, so this is unused there
		std::optional<double> frame_ms;                 // animation-speed override (nullopt = the effect's own)
		std::optional<effect_player::blend_mode> blend; // draw-blend override (nullopt = effect default)
		double spawn_height = 0.0;                       // px the effect is lifted off the ground (0 = on it).
		                                                // A projectile layer >0 overrides the cast launch height.
		bool repeat = true;                             // projectile: loop the anim vs play-once-then-hold
		emitter_position position;                       // how many instances spawn, and where
		std::optional<color> light_tint;                 // spell override of the effect light's tint
		std::optional<float> light_intensity;            // spell override of the effect light's intensity
	};

	// A projectile's or impact's layers plus how a cast selects among them (see layer_mode). A single
	// authored object is a one-layer group (mode all); a bare array is a multi-layer group (mode all).
	struct layer_group
	{
		layer_mode mode = layer_mode::all;
		std::vector<effect_layer> layers;
		mutable int order_next = 0; // 'order' mode: index of the layer the next cast will use
	};

	// A spell's client-side construction (its "display" side). Authored in data/spells.json.
	struct spell_def
	{
		std::string id;
		std::string name;              // raw interim display text (server-authored names come later)
		double speed_tiles = 9.0;      // MOVEMENT speed (tiles/sec): projectiles cross the gap at this, and
		                               // impacts wait this long to fire (flight = distance / speed).
		int count = 1;                 // volley: how many shots the cast fires
		jitter_mode jitter = jitter_mode::uniform; // how those shots spread over time (and the cast_length)
		spread_spec spread;            // area barrage: scatter each shot's TARGET (empty = single aim point)
		layer_group projectile;        // flying layers (empty = no projectile)
		layer_group impact;            // burst layers played at the target on arrival
	};

	// One LIVE effect instance a cast spawns - the flat unit the world pass draws. A layer's emitter may
	// spawn several of these (scattered); a volley spawns a set per shot. Projectile instances fly and
	// retire on arrival; impact instances wait out the flight, then play their window once.
	struct live_fx
	{
		const effect_layer* layer = nullptr; // config (stable; into m_defs)
		bool is_projectile = false;
		int dir = 0;                 // 0-7, indexes the projectile sheet's directional block
		double from_x = 0.0;         // projectile launch ground point
		double from_y = 0.0;
		double to_x = 0.0;           // target ground point (impact plays here; projectile flies to it)
		double to_y = 0.0;
		double off_x = 0.0;          // this instance's emitter offset (ground px, added to the spawn/target)
		double off_y = 0.0;
		double elevation = 0.0;      // px lifted off the ground (projectile: launch height, tapers to 0)
		double flight_seconds = 0.0; // projectile travel time; also the impact's wait-before-play
		double start_delay = 0.0;    // volley stagger (seconds after the cast this instance begins)
		double elapsed = 0.0;        // seconds since the CAST
	};

	// The total on-screen play time of one impact instance's window (one pass, at its resolved frame rate).
	[[nodiscard]] double impact_seconds(const effect_layer& layer) const;
	// A layer's per-frame delay (ms): its own override if set, else the effect's frame_ms.
	[[nodiscard]] double resolved_frame_ms(const effect_layer& layer) const;
	// The time window (seconds) a jitter level spreads a volley's shots over - and the spell's cast_length.
	[[nodiscard]] static double jitter_window(jitter_mode mode);
	// The absolute sheet frame a flying projectile LAYER shows at `life` seconds: a directional sheet walks
	// its dir block; a plain (non-directional) layer animates its frame_start/frames window, so a glow overlay
	// can ride the missile. Loops unless the layer is play-once (then it holds the last frame).
	[[nodiscard]] int projectile_frame(const effect_layer& layer, int dir, double life) const;
	// The active layer(s) of a group for volley shot `shot_index`, per the group's mode. `cast_pick` is the
	// layer index chosen ONCE for the whole cast (order / random_cast); `random` re-rolls each shot.
	[[nodiscard]] std::vector<const effect_layer*> active_layers(const layer_group& group, int shot_index,
	                                                             int cast_pick) const;
	// Spawn one layer's emitter instances (its position offsets x count, each + scatter) into m_live, as
	// projectile or impact, timed by start_delay + flight.
	void spawn_layer_instances(const effect_layer& layer, bool is_projectile, hb::shared::game::direction dir,
	                           double from_x, double from_y, double to_x, double to_y, double flight,
	                           double start_delay, double cast_launch_height);

	effect_player& m_effects;
	std::unordered_map<std::string, spell_def> m_defs;
	std::vector<spell_entry> m_list; // authored order, for the spell book Magic tab
	std::vector<live_fx> m_live;
	mutable std::mt19937 m_rng{0x5ca77e7u}; // emitter scatter (cosmetic, per-cast; fixed seed = reproducible)
};

} // namespace hb::client
