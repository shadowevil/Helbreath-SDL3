#pragma once

#include "bolt_geometry.h" // bolt_style + the path walk and draw a strike shares with the status static
#include "camera.h"        // world_point (a bolt's path is a list of them)
#include "effect_player.h" // blend_mode + the baked effect blocks the spells compose

#include "shared/game/animation.h"      // ms_per_second
#include "shared/game/direction.h"      // the 8-way facing (same one the player turns by)
#include "shared/game/tile_geometry.h"  // tile_pixels
#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING (the field-cell readout below)

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// The client-side magic layer: data-driven spells (data/spells.json) composing the baked effects into
	// projectiles, impacts and bolts. The client owns how a spell looks; the server owns what it does
	// (schema: .claude/design/effects/schema.md).
	class spell_player
	{
	public:
		explicit spell_player(effect_player& effects) : m_effects(effects) {}

		// --- sound: hooks, so the spell layer decides WHEN and the screen owns the mixer -----------------
		// An empty id is a no-op and an unset hook is silence. A LOOP (a ground field's crackle,
		// .claude/design/plans/spells.md 4.82) hands back the mixer's own voice handle.
		using sound_loop = std::uint32_t;
		static constexpr sound_loop no_sound_loop = 0;
		// What a one-shot does at its voice cap (mirrors sound_manager's voice_cap_policy). An IMPACT restarts
		// its oldest copy, as 1999 did, so landings in sequence are all heard.
		enum class sound_overlap : std::uint8_t
		{
			refuse_at_cap,
			restart_oldest_at_cap,
		};
		struct sound_hooks
		{
			std::function<void(std::string_view sound_id, double world_x, double world_y, sound_overlap overlap)>
				play;
			std::function<sound_loop(std::string_view sound_id, double world_x, double world_y)> start_loop;
			std::function<void(sound_loop loop, double world_x, double world_y)> move_loop;
			std::function<void(sound_loop loop)> stop_loop;
		};
		void set_sound_hooks(sound_hooks hooks) { m_sound_hooks = std::move(hooks); }

		// --- the catalogue -------------------------------------------------------------------------------
		// A spell's display_id and nothing else: its NAME is server content resolved through the content
		// cache by this id (spells.md 4.2), so an un-localized book reads the raw id.
		struct spell_entry
		{
			std::string id;
		};
		// The parsed data/spells.json, kept by the session so a new screen does not parse it again.
		struct catalog;
		// Takes the spells from `shared`, parsing data/spells.json into it on first use. False if the file is
		// absent/empty.
		bool load(asset_archives& archives, catalog& shared);
		// Preload the effects every spell composes (so each per-frame draw is a pure lookup). Call after load().
		void preload(renderer& target, asset_archives& archives);
		[[nodiscard]] const std::vector<spell_entry>& spells() const { return m_list; }
		// Seconds the caster stands still: the authored `cast_ms`, else the jitter chain's span. 0 if unknown.
		[[nodiscard]] double cast_length(std::string_view spell_id) const;
		// Does `spell_id` author an `end_burst`? False for an unknown id.
		[[nodiscard]] bool has_end_burst(std::string_view spell_id) const;

		// --- casting -------------------------------------------------------------------------------------
		// A LOCAL cast from ground point `from` toward `to`, facing `dir`. launch_height lifts a bolt off the
		// ground at the origin, tapering to the target, without changing its depth.
		void cast(std::string_view spell_id, hb::shared::game::direction dir, double from_x, double from_y,
		          double to_x, double to_y, double launch_height);
		// When each beat of a server-resolved cast LANDS, one for one with `offsets_ms`. A travelling spell
		// keeps the wire's arrivals exactly (spells.md 4.44); one that appears at its tile is compressed
		// (scale only, never shift) into its authored volley span and dithered by one jitter step.
		[[nodiscard]] std::vector<double> beat_delays(std::string_view spell_id,
		                                              const std::vector<int>& offsets_ms) const;
		// ONE beat of a server-resolved cast: one authored shot landing on the tile at (to_x, to_y)
		// `delay_seconds` from now (an ARRIVAL). The server owns the footprint, so the spell's count/spread
		// and every layer's tile-space emitter (`along_path`, `tiles`) are suppressed; what places art WITHIN
		// the tile survives (schema.md 6). `variant` is the beat's look; `play_launch_sound` marks the first
		// beat; `cast_id` folds that cast's coincident impact sounds.
		void cast_beat(std::string_view spell_id, hb::shared::game::direction dir, double from_x, double from_y,
		               double to_x, double to_y, double launch_height, double delay_seconds, int variant,
		               bool play_launch_sound, std::uint32_t cast_id);
		// A resolve of EXACTLY ONE BEAT plays the full AUTHORED VOLLEY around it: one beat means "the art is
		// the whole picture" (user, 2026-09-06). cast()'s footprint on cast_beat()'s clock. block_*_tiles
		// size it to the server's damage footprint (spells.md 4.33); 0 keeps the authored spread.
		void cast_volley_beat(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
		                      double from_y, double to_x, double to_y, double launch_height,
		                      double delay_seconds, int variant, bool play_launch_sound,
		                      double block_width_tiles, double block_height_tiles, std::uint32_t cast_id);
		// The CLIMAX of a resolved cast: its `end_burst` around the AIM point (not the last beat, which is the
		// area's far corner). block_*_tiles override the authored block (spells.md 4.33); 0 keeps it.
		void cast_end_burst(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
		                    double from_y, double to_x, double to_y, double launch_height,
		                    double delay_seconds, double block_width_tiles, double block_height_tiles);

		void update(double step_seconds);
		// Drop every live instance and queued launch, and STOP every field's loop, so a map change or a
		// return to the menu leaves no crackle playing.
		void clear();

		// --- persistent ground fields (.claude/design/plans/ground_fields.md 8) --------------------------
		// A server-owned cell: ONE message is ONE tile, one instance per impact layer; the layer's own tile
		// pattern is not replayed (spells.md 4.33). `age_ms` 0 plays the opening stage, else it joins the
		// repeating stage mid-loop; `remaining_ms` is a clamped DISPLAY HINT (staged.md 10). A cell on a tile
		// already burning that effect ADOPTS it (staged.md 10a); a duplicate cell id is ignored.
		void place_field_cell(std::uint32_t cell_id, std::uint32_t field_id, std::string_view spell_id,
		                      double world_x, double world_y, std::uint32_t age_ms,
		                      std::uint32_t remaining_ms);
		// Retire ONE cell. `play_outro` is the vanish reason: expiry plays the closing stage, leaving the
		// interest area drops it on the spot (the wall is still burning).
		void retire_field_cell(std::uint32_t cell_id, bool play_outro);
		// False once retired, including while its outro still draws.
		[[nodiscard]] bool has_field_cell(std::uint32_t cell_id) const;

#ifdef DEF_CLAUDE_TESTING
		// What a live field cell shows right now, for the agent bridge: which frame of which stage, which a
		// screenshot of a fire cannot answer.
		struct field_cell_report
		{
			std::uint32_t cell_id = 0;
			std::uint32_t field_id = 0;
			std::string effect;      // the baked effect this cell draws
			int tile_x = 0;
			int tile_y = 0;
			int frame = -1;          // the absolute sheet frame showing now (-1 = not begun / finished)
			int stage_index = -1;    // which plan stage it sits in (0 = the opening one); -1 = unstaged
			bool repeating = false;  // true while it is inside the stage that holds
			double life_seconds = 0.0;
			double hold_seconds = 0.0; // the repeating stage's effective length (from the wire, clamped)
		};
		[[nodiscard]] std::vector<field_cell_report> field_cells() const;
#endif

		// --- the world-pass seam (mirrors effect_player) -------------------------------------------------
		[[nodiscard]] std::size_t world_sprite_count() const { return m_live.size(); }
		// An instance's CURRENT GROUND world point (its depth tile).
		void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
		// The authored layer index - the tie-break that keeps a multi-layer impact in spells.json order.
		[[nodiscard]] int world_sprite_order(std::size_t index) const;
		// The light a live layer emits now, or false.
		[[nodiscard]] bool world_sprite_light(std::size_t index, light_emitter& out) const;
		// This instance's bolt channel (empty when not a beam), for light_controller::set_path.
		[[nodiscard]] std::span<const world_point> world_sprite_path(std::size_t index) const;
		// PER-PIXEL LIGHT, split as effect_player::draw_light_frame. A beam draws nothing here: its channel
		// reaches the light layer through world_sprite_emits_light + draw_world_sprite.
		void draw_world_light(std::size_t index, renderer& target, const camera& view,
		                      effect_player::light_tier tier) const;
		// Whether this layer emits light, and so draws in the post-composite pass.
		[[nodiscard]] bool world_sprite_emits_light(std::size_t index) const;
		void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;
		// The ground silhouette, offset by the live flight elevation; no-op unless the effect casts a shadow.
		void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
		                       const shadow_projection& projection) const;
		// draw_world_shadow's answer for the LAYER, before the draw, so a lamp is not billed a whole masked
		// pass for an empty mask. May say true on a frame the draw skips; never false on one it draws.
		[[nodiscard]] bool world_sprite_casts_shadow(std::size_t index) const;

	private:
		// --- constants -----------------------------------------------------------------------------------
		static constexpr std::string_view manifest_path = "data/spells.json";
		static constexpr int tile_pixels = hb::shared::game::tile_pixels;         // shorthand
		static constexpr double ms_per_second = hb::shared::game::ms_per_second;  // shorthand
		static constexpr std::uint32_t rng_seed = 0x5ca77e7u; // a SESSION is reproducible, not a spell

		static constexpr double default_speed_tiles = 9.0;
		static constexpr double min_speed_tiles = 0.1;
		static constexpr double min_flight_seconds = 0.05;   // a same-tile cast still shows a brief travel
		static constexpr double ground_ellipse_squash = 0.5; // scatter y vs x: 2:1 so it lands on the floor
		// Two landings of one cast beginning this close sound as one: ~where two onsets fuse for the ear.
		static constexpr double coincident_impact_window_seconds = 0.05;
		// "The authored plan stands" for live_fx::hold_override.
		static constexpr double no_hold_override = -1.0;
		// The 8-way facing enum is clockwise, so a quarter turn is two of its steps.
		static constexpr int facing_quarter_turn_steps = 2;

		// Ceilings on authored values, each bounding what a typo can cost.
		static constexpr int max_emitter_instances = 64;         // each instance is a draw, a shadow and a light
		static constexpr double max_stage_duration_ms = 60000.0; // a repeating stage; 1999 fire ran 30 s
		static constexpr double max_jitter_ms = 30000.0;
		static constexpr double max_cast_ms = 10000.0;           // tighter: it roots the player
		static constexpr double max_fall_ms = 5000.0;
		static constexpr double max_hold_last_ms = 3000.0;       // a tail is a beat; persistence is a stage

		// Path geometry (staged.md 10f).
		static constexpr double min_path_run_tiles = 1.0; // a cast at the feet still lays a line out
		static constexpr double self_standoff_tiles = 2.0; // a path band's near end stands off the caster...
		static constexpr double self_risk_radius_tiles = 3.0; // ...unless aimed this close, at their own risk

		// Bolt shape and phases.
		static constexpr int max_bolt_forks = 6;
		static constexpr double fork_alpha = 0.6;         // branches are dimmer than the main channel
		static constexpr double fork_reach = 0.45;        // how far down the remaining drop a branch gets
		static constexpr double fork_spread = 60.0;       // px a branch may wander sideways from straight down
		static constexpr int fork_split_reduction = 2;    // a branch is two subdivision levels coarser
		static constexpr double fork_wander_scale = 0.5;  // ...and wanders half as far
		static constexpr std::uint32_t locked_shape_salt = 0x10c1eu; // the frozen post-contact shape's seed mix
		static constexpr std::uint32_t shape_step_hash = 2654435761u; // Knuth's multiplicative hash
		static constexpr double min_phase_seconds = 0.001; // a phase length is a divisor
		static constexpr double min_beam_flicker_ms = 1.0; // a flicker divides the leader phase
		static constexpr double max_beam_flicker_ms = 1000.0;
		static constexpr double max_beam_surge_ms = 2000.0;
		static constexpr double max_beam_hold_ms = 2000.0;
		static constexpr double max_beam_fade_ms = 4000.0;
		static constexpr int max_beam_flashes = 60;
		static constexpr double min_beam_roughness = 0.3;
		static constexpr double max_beam_roughness = 0.9;
		static constexpr double min_beam_width = 0.5;
		static constexpr double min_beam_hot_width_gain = 1.0; // 1 = the channel does not swell
		static constexpr double max_beam_hot_width_gain = 4.0;

		// Bolt light. A bolt that authors none lights anyway, just above 1.0 so only its excess over-exposes.
		static constexpr double beam_default_light_gain = 1.4;
		// A sanity limit on the authored path_light knob; the bound that holds is max_beam_light_intensity.
		static constexpr double max_beam_path_light = 8.0;
		// The ceiling on the finished channel intensity: every pass past 1.0 is drawn per spine segment.
		static constexpr double max_beam_light_intensity = 8.0;
		// A channel's lit half-width as a multiple of its drawn glow width.
		static constexpr double beam_light_width_gain = 5.0;
		static constexpr double max_beam_light_width = 160.0; // a safety against an absurd glow_width
		// The narrowest lit half-width; tightened from master's 200 px full width so the light hugs the bolt.
		static constexpr double beam_min_channel_half_width = 38.0;
		// Never wider than this share of the run it lights, or a short fork becomes a blob.
		static constexpr double max_beam_light_width_per_length = 0.4;
		static constexpr double min_beam_light_height = 1.0; // a bolt is in the air; it needs height to cast by

		// A `variant` meaning "nobody named a look - compose the picks here". Negative, so no wire index hits it.
		static constexpr int volley_variant_compose = -1;
		// Where LOCAL cast keys start: past every 32-bit wire cast_id, so the two never group together.
		static constexpr std::uint64_t local_cast_key_base = std::uint64_t{1} << 32;

		// --- authored data -------------------------------------------------------------------------------
		// A random spread of an emitter's spawn points, as a FRACTION of the effect's own sprite radius.
		// Elliptical (2:1) so it lands ACROSS the isometric ground.
		struct scatter_spec
		{
			bool enabled = false;
			double min_fraction = 0.0; // inner radius (0 = fills to the centre); fraction of the sprite radius
			double max_fraction = 0.0; // outer radius; e.g. 2.0 = out to double the sprite radius
		};

		// How timed items spread over TIME - a spell's volley shots, or an emitter's instances. Authored as a
		// step (item k at k * step) or {"min", "max"} (a random draw each); item 0 always fires at the start.
		struct jitter_spec
		{
			bool enabled = false;
			bool even = false;  // true = fixed `step` per item; false = a random draw in [min, max]
			double step = 0.0;  // even mode: the gap between consecutive items
			double min = 0.0;   // random mode: window start
			double max = 0.0;   // random mode: window end

			// The delay of item `index` (rng only consumed in random mode).
			[[nodiscard]] double delay_of(int index, std::mt19937& rng) const;
			// The LONGEST delay `count` items can take - the basis of the derived cast lock.
			[[nodiscard]] double span(int count) const;
		};

		// A volley-wide re-aim: each shot gets its OWN ground point, shared by its projectile and impact
		// (staged.md 10d). Shape priority: path band, `tiles` pattern, width x height, radius disk.
		struct spread_spec
		{
			bool enabled = false;
			// > 0: a random point anywhere on the caster->target line, up to this many tiles sideways - how
			// 1999 Blizzard rained down the length of its cast. Named `path_width`, not `along_path` (10d).
			double path_width_tiles = 0.0;
			double radius_tiles = 0.0; // disk radius (tiles) - used when width/height are 0
			double width_tiles = 0.0;  // rectangle width in tiles (x); > 0 with height selects a rectangle
			double height_tiles = 0.0; // rectangle depth in tiles (y)
			// Whole-tile aim points, shot k takes entry k (wrapping); read in facing space when set.
			std::vector<std::pair<int, int>> tiles;
			bool facing_space = false;
		};

		// THE CLIMAX (`end_burst`): one extra volley at the AIM END, through the spell's own layers. It adds
		// no footprint; its size is a LOOK (Blizzard's is 1999's +-60 px, Game.cpp:15292).
		struct burst_spec
		{
			bool enabled = false;
			int count = 1;       // shots the climax fires
			jitter_spec jitter;  // how they spread over TIME (absent = all at once)
			spread_spec spread;  // where each one lands around the aim (empty = all on the aim point)
		};

		// The two points every cast knows - both ends of a beam, and where a projectile layer spawns.
		enum class cast_anchor
		{
			caster, // where the cast came from
			target, // the aimed point (this SHOT's own point, when the volley spreads)
		};

		// One end of a beam: an anchor plus a pixel offset. Screen +y is DOWN, so "up" is negative.
		struct beam_end
		{
			cast_anchor anchor = cast_anchor::target;
			double offset_x = 0.0;
			double offset_y = 0.0;
		};

		// A PROCEDURAL lightning bolt: a midpoint-displacement path re-rolled every leader flicker, drawn as a
		// dim glow under a bright core.
		struct beam_spec
		{
			bool enabled = false;
			beam_end from;
			beam_end to;
			int splits = 5;             // subdivision levels; the path gets 2^splits segments
			// px the first midpoint may wander sideways. A DISTANCE, so not `jitter` (which is a time).
			double wander = 18.0;
			double roughness = 0.62;    // how much wander each finer level keeps (0.5 = smooth ribbon,
			                            // higher = the sharp small kinks a real bolt has)
			int forks = 0;              // extra branches that peel off the path and die out early
			// Widths, colours, the surge's heat and the leader's dimness, shared with the status static; the
			// spells.json keys still sit flat in the beam block.
			bolt_style look;
			// Four phases: LEADER (gropes, re-rolls, dim), SURGE (return stroke races up, shape LOCKS), HOLD
			// (full), FADE.
			double flicker_seconds = 0.012; // one leader shape's dwell before it re-rolls
			int flashes = 5;                // leader shapes; flicker * flashes = the leader phase
			double surge_seconds = 0.045;   // the return stroke's climb up the channel
			double hold_seconds = 0.05;     // the solid channel at full brightness
			double fade_seconds = 0.22;     // the die-away
			// The channel's light, tuned by the spell (user: "it is tuned by the spell not the effect"); one
			// factor of the product max_beam_light_intensity bounds.
			double path_light = 1.0;
		};

		// Where a layer's instances spawn around the origin: offsets, a count, a scatter, and a time jitter.
		struct emitter_position
		{
			std::vector<std::pair<double, double>> offsets{{0.0, 0.0}}; // [x, y] px anchors from the origin
			int count = 0;                                             // total instances; 0 = one per offset
			// An ordered [dx, dy] whole-tile pattern around the aim; instance k takes entry k (wrapping), so a
			// player can learn it and the server can mirror it. Empty = off.
			std::vector<std::pair<int, int>> tiles;
			// Read `tiles` in FACING space ([forward, right]) so one pattern rotates with the aim
			// (staged.md 10c). The pixel `offsets` stay world-locked.
			bool facing_space = false;
			// Spread the instances evenly caster->target over the cast's REAL distance (staged.md 10f).
			bool along_path = false;
			// How far out a path run begins, in tiles; waived when the cast is aimed closer than this.
			double start_tiles = 0.0;
			scatter_spec scatter;
			jitter_spec jitter; // per-instance start delay; shifts the WHOLE instance (projectile + impact)
		};

		// How a cast picks among a group's layers:
		//   all - every layer together; single - the first; order - round-robin across casts;
		//   random - an independent pick per shot; random_cast - one random pick for the whole cast
		enum class layer_mode
		{
			all,
			single,
			order,
			random,
			random_cast,
		};

		// One resolved step of a layer's playback: an absolute frame window and how long it runs. A repeating
		// step loops for `seconds`. Built at load - see effect_layer::plan.
		struct playback_stage
		{
			int frame_start = 0;
			int frame_count = 1;
			bool repeat = false;
			double seconds = 0.0;
		};

		// One effect layer of a spell's projectile or impact - a full, individually-controlled effect block.
		struct effect_layer
		{
			std::string effect;                             // the baked effect id (empty = an invisible timing layer)
			int frame_start = 0;                            // first frame of the (impact) window
			int frames = 1;                                 // impact: window length; projectile: uses the sheet's own
			                                                // directional frames, so this is unused there
			std::optional<double> frame_ms;                 // animation-speed override (nullopt = the effect's own)
			// `frame_ms` resolved against the effect at LOAD: the catalogue lookup allocates a string.
			double frame_ms_resolved = effect_player::default_frame_ms;
			// The effect's own light with this spell's overrides applied, resolved at LOAD.
			effect_player::effect_light light_resolved;
			std::optional<effect_player::blend_mode> blend; // draw-blend override (nullopt = effect default)
			std::optional<color> tint;                      // sprite colour-mod override (nullopt = the effect's own)
			double spawn_height = 0.0;                       // px the effect is lifted off the ground (0 = on it).
			                                                // A projectile layer >0 overrides the cast launch height.
			// Seconds to fall from spawn_height under constant acceleration, on its own clock (staged.md 10f).
			// 0 = a projectile's lift tapers across its flight and an impact holds it.
			double fall_seconds = 0.0;
			// How long the LAST frame is held once the window has played ("hold_last_ms") - Earthworm Strike's
			// closed mouth (user, 2026-09-08). Per layer, so the rest of the burst does not outstay it.
			double hold_last_seconds = 0.0;
			// PROJECTILE only: launch from the caster, or appear over its own landing point (`target`).
			cast_anchor spawn_from = cast_anchor::caster;
			bool repeat = true;                             // projectile: loop the anim vs play-once-then-hold
			emitter_position position;                       // how many instances spawn, and where
			beam_spec beam; // when enabled the layer draws a procedural bolt INSTEAD of `effect`'s sprite
			// Cached from the EFFECT: instances match by effect, so two spells sharing one must agree.
			bool one_per_tile = false;
			// The playback, resolved ONCE at load from the effect's stages and this layer's selection. Empty =
			// unstaged (frame_start/frames straight through).
			std::vector<playback_stage> plan;
		};

		// A projectile's or impact's layers plus how a cast selects among them (see layer_mode).
		struct layer_group
		{
			layer_mode mode = layer_mode::all;
			std::vector<effect_layer> layers;
			mutable int order_next = 0; // 'order' mode: index of the layer the next cast will use
		};

		// A spell's client-side construction (its "display" side), authored in data/spells.json.
		struct spell_def
		{
			std::string id;
			// Tiles/sec of something CROSSING THE GROUND: the flight, a floor under a fall, or inert
			// (schema.md 6). The falling spells' 500 is load-bearing.
			double speed_tiles = default_speed_tiles;
			int count = 1;                 // volley: how many shots the cast fires
			jitter_spec jitter;            // how those shots spread over TIME (absent = all at once)
			// Seconds the caster is rooted: absent = the longest jitter chain; set overrides (0 = free).
			std::optional<double> cast_seconds;
			spread_spec spread;            // area barrage: scatter each shot's TARGET (empty = single aim point)
			burst_spec end_burst;          // the climax fired at the aim end (empty = the cast just stops)
			layer_group projectile;        // flying layers (empty = no projectile)
			layer_group impact;            // burst layers played at the target on arrival
		};

		// --- live state ----------------------------------------------------------------------------------
		// One LIVE effect instance - the flat unit the world pass draws. A projectile retires on arrival; an
		// impact waits out its start_delay, then plays its window once.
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
			// A PROJECTILE's travel time; an impact carries 0 - its whole wait is start_delay.
			double flight_seconds = 0.0;
			double start_delay = 0.0;    // volley stagger (seconds after the cast this instance begins)
			double elapsed = 0.0;        // seconds since the CAST
			// The spell's impact sound, carried here because a layer does not know its spell. Empty on a
			// projectile and when the spell binds none.
			std::string impact_sound;
			// The cast this belongs to, for folding its impact sounds: a wire cast_id, a local key, or 0.
			std::uint64_t cast_key = 0;
			std::uint32_t seed = 0;      // per-instance shape seed (a beam re-rolls from seed ^ flicker step)
			int layer_order = 0;         // this layer's index in its authored group; the world pass's tie-break
			// A ground field's cell and field ids (0 on everything else), carried on the instance so there is
			// no side map for update()'s erase to invalidate.
			std::uint32_t field_cell_id = 0;
			std::uint32_t field_id = 0;
			// The wire's length for the repeating stage (no_hold_override = the authored plan). Per instance:
			// the server jitters each cell's expiry.
			double hold_override = no_hold_override;
			// Suppress the begin-edge sounds - a streamed-in field cell was already burning.
			bool silent = false;
			// Passed its start_delay; the begin edge fires once on this flag (spells.md 4.82).
			bool begun = false;
			// The bolt's geometry, built once per frame in update() and read by both the light and the draw.
			std::vector<world_point> bolt_path;
			std::vector<std::vector<world_point>> bolt_forks;
		};

		// A strike's phase at a moment: brightness, how much of the channel is lit, whether the shape locked.
		struct beam_phase
		{
			bool alive = false;
			bool locked = false;    // the return stroke has connected: stop re-rolling the shape
			double alpha = 0.0;     // 0..1 brightness of the channel
			double lit_fraction = 0.0;
			int shape_step = 0;     // which leader shape to draw (ignored once locked)
		};

		// A one-shot due later than the moment it was decided (emit_sound_after).
		struct pending_sound
		{
			double seconds_left = 0.0;
			std::string sound_id;
			double world_x = 0.0;
			double world_y = 0.0;
		};

		// An impact sound begun recently, for emit_impact_sound's coincidence window.
		struct recent_impact_sound
		{
			std::uint64_t cast_key = 0;
			std::string sound_id;
			double at_seconds = 0.0;
		};

		// --- playback: the ONE description every consumer reads (staged.md 10) ---------------------------
		// The layer's total on-screen time. `hold_override` (negative = authored) is explicit at every call
		// so no consumer can answer differently.
		[[nodiscard]] double layer_total_seconds(const effect_layer& layer, double hold_override) const;
		// The absolute sheet frame at `life`, or nullopt once finished.
		[[nodiscard]] std::optional<int> layer_frame_at(const effect_layer& layer, double life,
		                                                double hold_override) const;
#ifdef DEF_CLAUDE_TESTING
		// Which plan stage `life` sits in (-1 = unstaged or finished) - a readout walking the same rule.
		[[nodiscard]] int layer_stage_at(const effect_layer& layer, double life, double hold_override,
		                                 bool& repeating) const;
#endif
		// 0 at launch, 1 on arrival (1 for anything that does not travel).
		[[nodiscard]] static double flight_fraction(const live_fx& fx, double life);
		// Height off the ground at `life`: a fall accelerates on its own clock, otherwise a projectile's lift
		// tapers and an impact holds it. The pair to instance_ground.
		[[nodiscard]] double instance_elevation(const live_fx& fx, double life) const;
		// The GROUND point at `life` - the one answer the depth sort, sprite, shadow and light all share.
		void instance_ground(const live_fx& fx, double life, double& ground_x, double& ground_y) const;
		// A flying projectile LAYER's frame: a directional sheet walks its dir block, a plain one its window.
		[[nodiscard]] int projectile_frame(const effect_layer& layer, int dir, double life) const;
		// The repeating stage's start in the plan and one loop's length; false when nothing repeats.
		[[nodiscard]] bool repeating_cycle(const effect_layer& layer, double& stage_start, double& cycle) const;
		// How far into its repeating stage's current cycle an instance at `life` sits.
		[[nodiscard]] double burn_cycle_offset(const effect_layer& layer, double life) const;
		// `seconds` rounded UP to whole cycles, so a closing stage always takes over from the top of a loop.
		[[nodiscard]] static double round_up_to_cycles(double seconds, double cycle);

		// --- one per tile (staged.md 10a) ----------------------------------------------------------------
		// The live instance of `layer`'s EFFECT on that tile, or nullptr - matched on the effect, so a Fire
		// Wall across a Fire Pillar finds it.
		[[nodiscard]] live_fx* find_tile_instance(const effect_layer& layer, double world_x, double world_y);
		// If this effect already burns on that tile, hand it to THIS layer and report true (spawn nothing).
		[[nodiscard]] bool refresh_tile_instance(const effect_layer& layer, int layer_order, double world_x,
		                                        double world_y);
		// Re-point a live instance at `layer`, resuming at the same loop phase; returns that phase.
		double adopt_instance(live_fx& fx, const effect_layer& layer, int layer_order) const;
		// Matches the live instance(s) of one field cell.
		[[nodiscard]] static auto field_cell_matcher(std::uint32_t cell_id)
		{
			return [cell_id](const live_fx& fx) { return fx.field_cell_id == cell_id; };
		}

		// --- placement -----------------------------------------------------------------------------------
		// One [a, b] whole-tile step as ground pixels: as-is in world space, `a` forward + `b` right in facing
		// space. Shared by the emitter pattern and the volley spread.
		static void tile_step_offset(const std::pair<int, int>& step, hb::shared::game::direction dir,
		                             bool facing_space, double& off_x, double& off_y);
		// An area-uniform random point in a 2:1 elliptical ground ring; radii in PIXELS (inner 0 = a disk).
		static void ground_ring_offset(std::mt19937& rng, double inner, double outer, double& dx, double& dy);
		// Where shot `index` of a CLUSTER lands: tiles, else a world-axis rectangle, else a disk. No
		// `path_width` - a cluster sits at one point.
		void cluster_offset(const spread_spec& spread, int index, hb::shared::game::direction dir,
		                    double& off_x, double& off_y);
		// The SERVER'S footprint in place of the authored shape: an un-squashed world-axis rectangle (a
		// fixed 2:1 disk cannot cover a square box). 0 on either axis returns the authored spread.
		[[nodiscard]] static spread_spec with_stated_footprint(const spread_spec& authored,
		                                                       double block_width_tiles,
		                                                       double block_height_tiles);
		// Whether a layer produces anything: an effect sprite, or a beam on an empty effect.
		[[nodiscard]] static bool layer_spawns(const effect_layer& layer);
		// Does the spell CROSS THE GROUND (a projectile launched at the caster)? Only then can a wait be spent
		// as flight (spells.md 4.44). Asked of the whole group so beat_delays and spawn_shot agree.
		[[nodiscard]] static bool travels_from_caster(const spell_def& def);
		// Does this layer place instances on OTHER TILES (`along_path` or `tiles`)? Those measure in tiles and
		// are the server's on a resolved cast; `offsets` and `scatter` only nudge art within its tile.
		[[nodiscard]] static bool layer_states_footprint(const effect_layer& layer)
		{
			return layer.position.along_path || !layer.position.tiles.empty();
		}
		// Instances a layer's emitter lays: one per anchor, or per tile of a pattern, unless `count` says
		// otherwise; capped. With server_owns_footprint a footprint layer's count goes with its pattern. The
		// spawn path and the cast lock share it so they cannot drift.
		[[nodiscard]] static int layer_instance_count(const effect_layer& layer,
		                                              bool server_owns_footprint = false);
		// The longest the cast streams: the volley jitter span plus the widest reachable emitter span.
		[[nodiscard]] static double jitter_total_span(const spell_def& def);
		// The active layer(s) of a group per its mode; `cast_pick` is the once-per-cast index.
		[[nodiscard]] std::vector<const effect_layer*> active_layers(const layer_group& group, int cast_pick) const;
		[[nodiscard]] static std::vector<const effect_layer*> all_layers(const layer_group& group);

		// --- composing a cast ----------------------------------------------------------------------------
		// The authored volley: `count` shots over the spread, each through spawn_shot. The one implementation
		// behind cast() and cast_volley_beat(), so the dev Magic page stays the oracle (spells.md 4.33a).
		void play_volley(const spell_def& def, const std::string& journal_id, std::string_view spell_id,
		                 hb::shared::game::direction dir, double from_x, double from_y, double to_x,
		                 double to_y, double launch_height, double base_delay, int variant,
		                 bool delay_is_arrival, bool play_launch_sound, double block_width_tiles,
		                 double block_height_tiles, std::uint64_t cast_key);
		// Lay ONE shot: its projectile layers, then the impacts they cause, with all the timing between. Used
		// by every cast path so none can drift below the aim. `delay` is a launch stagger, or an ARRIVAL when
		// delay_is_arrival (the flight is then fitted to it, spells.md 4.44); server_owns_footprint (cast_beat
		// only) suppresses the layers' tile patterns.
		void spawn_shot(const spell_def& def, int shot_index, hb::shared::game::direction dir, double from_x,
		                double from_y, double shot_to_x, double shot_to_y, bool reaim, double delay,
		                double launch_height, int proj_pick, int impact_pick, std::string_view impact_sound,
		                std::string_view launch_sound, std::uint64_t cast_key, bool delay_is_arrival = false,
		                bool server_owns_footprint = false);
		// Spawn one layer's emitter instances into m_live. `flight` is a projectile's travel (0 for an
		// impact); sound_on_first goes on the first instance only. server_owns_footprint suppresses the
		// tile-space placement (Earth Shock Wave: 200 sprites for 20 beats, user 2026-09-08) and keeps the
		// look - offsets, scatter, jitter, a cluster count (spells.md 4.33).
		void spawn_layer_instances(const effect_layer& layer, int layer_order, bool is_projectile,
		                           hb::shared::game::direction dir,
		                           double from_x, double from_y, double to_x, double to_y, double flight,
		                           double start_delay, double cast_launch_height,
		                           std::string_view sound_on_first = {}, bool server_owns_footprint = false,
		                           std::uint64_t cast_key = 0);
		// An unresolved display id is logged ONCE per id (hard rule 9): invalid data is said out loud.
		void warn_unknown_display_id(std::string_view spell_id) const;

		// --- procedural bolts ----------------------------------------------------------------------------
		// The shared beam strip, built on first use (it needs a renderer, so not in the constructor).
		void ensure_beam_texture(renderer& target) const;
		// Resolves one authored beam end to a world point for this instance.
		[[nodiscard]] static world_point beam_point(const beam_end& end, const live_fx& fx);
		[[nodiscard]] static beam_phase beam_phase_at(const beam_spec& spec, double life);
		[[nodiscard]] static double beam_total_seconds(const beam_spec& spec);
		// Rebuilds one bolt's channel and forks into the instance; called once per frame from update().
		static void rebuild_bolt_geometry(live_fx& fx, double life);
		// The whole bolt for one live instance at `life` seconds: the main path plus its forks.
		void draw_beam(const live_fx& fx, renderer& target, const camera& view, double life) const;

		// --- sound ---------------------------------------------------------------------------------------
		// Hand `sound_id` to the sink at a world point, if there is a sink and an id.
		void emit_sound(std::string_view sound_id, double world_x, double world_y,
		                sound_overlap overlap = sound_overlap::refuse_at_cap) const
		{
			if (m_sound_hooks.play && !sound_id.empty())
			{
				m_sound_hooks.play(sound_id, world_x, world_y, overlap);
			}
		}
		// A cast's IMPACT sound as its instance begins. Identical sounds of one cast within the coincidence
		// window sound once and the window CHAINS (user, 2026-09-10); a later landing restarts the oldest copy.
		void emit_impact_sound(const live_fx& fx, double world_x, double world_y);
		// emit_sound, `delay_seconds` from now (queued and counted down by update()).
		void emit_sound_after(std::string_view sound_id, double delay_seconds, double world_x, double world_y);
		// Re-derive a field's loop from its cells alive NOW: stop it when none remain, else move it to their
		// centre.
		void refresh_field_loop(std::uint32_t field_id);

		effect_player& m_effects;
		sound_hooks m_sound_hooks;
		std::vector<pending_sound> m_pending_sounds;
		std::vector<recent_impact_sound> m_recent_impact_sounds; // pruned to the coincidence window
		double m_clock_seconds = 0.0; // seconds of update() so far: the coincidence window's clock
		std::uint64_t m_next_local_cast_key = local_cast_key_base;
		// ONE looping voice per ground field, keyed on field_id - a field is one fire however many tiles.
		std::unordered_map<std::uint32_t, sound_loop> m_field_loops;
		// Display ids already reported; mutable because the warning is a logging concern.
		mutable std::unordered_set<std::string> m_warned_unknown_ids;
		mutable std::unique_ptr<texture> m_beam_texture; // the shared beam strip, built on first bolt
		std::unordered_map<std::string, spell_def> m_defs;
		std::vector<spell_entry> m_list; // authored order, for the spell book Magic tab
		std::vector<live_fx> m_live;
		// Every cosmetic random draw. Consumption is data-dependent, so a new draw in one spell shifts others.
		mutable std::mt19937 m_rng{rng_seed};

		// Parses data/spells.json into `out`; false if the file is absent, broken or lists no spell.
		[[nodiscard]] bool parse_manifest(asset_archives& archives, catalog& out);

	public:
		struct catalog
		{
			std::unordered_map<std::string, spell_def> defs;
			std::vector<spell_entry> list; // authored order
			bool parsed = false;           // attempted once, whatever the outcome
			bool usable = false;
		};
	};

} // namespace hb::client
