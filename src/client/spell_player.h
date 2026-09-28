#pragma once

#include "bolt_geometry.h" // bolt_style + the path walk and draw a strike shares with the status static
#include "camera.h"        // world_point (a bolt's path is a list of them)
#include "effect_player.h" // blend_mode + the baked effect blocks the spells compose

#include "shared/game/direction.h"     // the 8-way facing (same one the player turns by)
#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING (the field-cell readout below)

#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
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
	// via direction_to(), the same facing the player turns by; server-broadcast later). See .claude/design/effects.md.
	//
	// A spell's projectile and impact are each a LIST of effect LAYERS: multiple effects composited together,
	// each individually controlled (frames, blend, speed, spawn height, and a per-layer particle emitter that
	// can spawn several scattered instances). A single-effect layer is the common case (one object = one layer).
	class spell_player
	{
	public:
		explicit spell_player(effect_player& effects) : m_effects(effects) {}

		// Where a cast's sounds go. Hooks rather than a sound_manager reference: the spell layer decides
		// WHEN a sound belongs (the cast, a shot leaving, a layer beginning, a field burning) and the screen
		// owns the mixer, so this keeps the two apart and leaves spell_player playable with no audio at all.
		// An empty id is a no-op and an unset hook is silence, so an unbound spell simply stays quiet.
		//
		// A LOOP is the one sound here with a lifetime - a ground field crackles from the first of its cells
		// this client sees until the last one goes (spells.md 4.82) - so starting one hands back a token the
		// spell layer keeps, moves and finally stops. The token is the mixer's own voice handle passed through
		// opaquely; no_sound_loop means nothing started.
		using sound_loop = std::uint32_t;
		static constexpr sound_loop no_sound_loop = 0;
		// WHAT A ONE-SHOT DOES AT ITS SOUND'S VOICE CAP, handed to the mixer with it (sound_manager's
		// voice_cap_policy, mirrored here so the spell layer needs none of the mixer's header). A spell's IMPACT
		// restarts its oldest copy, as 1999 restarted a busy buffer, so landings one after another are all
		// heard (Energy Strike, Mass Lightning Arrow); every other spell sound keeps the refusal.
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

		// Load data/spells.json (data-driven spell construction). False if the file is absent/empty.
		bool load(asset_archives& archives);
		// Preload the effects every spell composes (so each per-frame draw is a pure lookup). Call after load().
		void preload(renderer& target, asset_archives& archives);

		// A spell's identity in the display catalog: its display_id, and nothing else. The NAME used to sit
		// here as "raw interim text"; it is now server-authored content resolved through the content cache by
		// this same id ('spell.<id>.name' - .claude/design/plans/spells.md 4.2), so the interim field is gone rather
		// than left as a second answer nobody updates. The raw fallback for an undelivered string IS this id,
		// which is the localization rule working: an un-localized book reads `blizzard`.
		struct spell_entry
		{
			std::string id;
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

		// WHEN each beat of a server-resolved cast LANDS. `offsets_ms` is the resolve's beat offsets in wire
		// order; the returned seconds line up with it one for one. All zeroes for an unknown id or an empty
		// list.
		//
		// A WIRE OFFSET IS AN ARRIVAL, and the server computes the damage from it (spells.md 4.44). So a spell
		// that CAN hit that deadline is given it untouched: a shot launched from the caster has a flight to
		// stretch or shorten, and honouring the number exactly is what keeps the picture and the damage on the
		// same instant. Nothing is scaled and nothing is dithered on that path.
		//
		// A spell whose shots appear AT their own tile has no flight to spend, so its only shaping is still
		// the authored volley: the server owns the footprint and the ORDER the storm sweeps in, the authored
		// entry owns how long the whole thing takes and how ragged it is. For those the wire schedule is
		// SCALED - one factor over every offset, never a shift - until its span fits the volley's own jitter
		// span, and each beat takes an independent dither of up to one authored jitter step so tiles the
		// server timed to one instant stop landing as a hard rank. COMPRESSION ONLY: a wire schedule already
		// inside the authored window passes through, as does a spell that authors no volley rhythm at all.
		[[nodiscard]] std::vector<double> beat_delays(std::string_view spell_id,
		                                              const std::vector<int>& offsets_ms) const;

		// Play ONE beat of a SERVER-RESOLVED cast: one authored shot of `spell_id`, landing on the tile whose
		// centre is (to_x, to_y) `delay_seconds` from now, launched from (from_x, from_y). This is cast()'s
		// twin for the wire path - where cast() invents a footprint from def.count / def.spread, a resolved
		// cast already carries the tiles the damage actually landed on, so the FOOTPRINT is never invented
		// here - at the spell level OR at the layer level, which is the half that was missing until
		// 2026-09-08. Everything else about the shot is still the authored composition: an authored spread
		// scatters the landing point WITHIN the named tile (so a barrage rains rather than stamping a grid of
		// tile centres), and the layer groups pick per shot exactly as a local volley does.
		//
		// A LAYER'S TILE-SPACE EMITTER IS SUPPRESSED - `along_path`, `tiles`, and the `count` that is their
		// length - because a beat IS a tile and a pattern that names tiles would apply the footprint twice.
		// Earth Shock Wave named it: ten beats each replaying a ten-step run along the whole cast line drew
		// 200 sprites in place of 20 and read as one solid smear. Everything that positions art WITHIN the
		// named tile survives - the pixel `offsets` anchor, `scatter`, the emitter `jitter`, and a `count`
		// that is a cluster size on a layer stating no tile pattern. This is the same rule place_field_cell
		// applies to a streamed field cell, and it is not a rule cast_volley_beat wants: a one-beat resolve
		// means "the art is the whole picture", so it keeps every pattern it authored.
		//
		// `delay_seconds` is the beat's ARRIVAL - when the effect LANDS, not when the client starts drawing.
		// A shot that travels from the caster launches at once and flies for exactly that long; one that
		// appears at its own tile still begins there, because it has no travel to fill the wait with.
		//
		// `variant` is the beat's authored look (0 = default), applied as the layer groups' cast pick.
		// `play_launch_sound` marks the FIRST beat of a resolve so the throw sounds once, not once per tile.
		// `cast_id` is the resolve's own id (spell_cast_resolved.cast_id), the same on every beat of it: it is
		// what lets that cast's identical impact sounds landing together sound once (emit_impact_sound).
		// No-op for an unknown id.
		void cast_beat(std::string_view spell_id, hb::shared::game::direction dir, double from_x, double from_y,
		               double to_x, double to_y, double launch_height, double delay_seconds, int variant,
		               bool play_launch_sound, std::uint32_t cast_id);

		// Play a resolve that carries EXACTLY ONE BEAT as the spell's AUTHORED VOLLEY - `count` shots over the
		// authored `spread` - around the tile that beat named, arriving `delay_seconds` from now.
		//
		// WHY THIS EXISTS. On the wire, sprites equal beats: cast_beat() lays one shot per beat and ignores
		// def.count / def.spread outright, because a multi-beat resolve already carries the footprint the
		// damage landed on and inventing a second one on top of it would double the picture. That reasoning
		// holds for a sweep and fails for a single beat - a spell whose art multiplies itself (ice_strike's 21
		// shards, energy_strike's 8 strikes) then drew exactly ONE sprite, which is not the spell anyone
		// authored (user, 2026-09-06: "Ice Strike ... right now it only drops 1 ice sprite").
		//
		// THE RULE IS THE BEAT COUNT AND NOTHING ELSE: one beat means "the art is the whole picture", many
		// beats mean "the server owns the footprint". It needs no wire change and no new column, because the
		// distinction the two paths were built for is already on the wire.
		//
		// It is cast()'s footprint with cast_beat()'s CLOCK: `delay_seconds` is the beat's ARRIVAL (the moment
		// the server applies the damage), and the authored jitter rides on top of it, so the volley keeps its
		// own rhythm without drifting off the damage. `variant` and `play_launch_sound` mean what they mean on
		// cast_beat(); a variant of 0 composes the layer picks the way a local cast does, since a beat that
		// named no look is not a beat asking for layer 0. No-op for an unknown id.
		//
		// block_width_tiles / block_height_tiles are the SERVER'S damage footprint for this cast, in whole
		// tiles, and they SIZE the volley the same way they already size the climax (see cast_end_burst and
		// with_stated_footprint). Without them the authored `spread` decided where the shots landed while the
		// resolver harmed a box of its own, and the two were free to disagree: ice_strike's 21 shards drew a
		// 3.5 x 1.75 cloud inside a 5x5 the server damaged, which is precisely the "ice landing on people
		// standing outside the visible burst" that spells.md 4.33 exists to prevent. Pass 0 for either when
		// the server states none (a display-only cast with no world.db row) and the authored shape stands.
		//
		// `cast_id` is the resolve's id, exactly as on cast_beat().
		void cast_volley_beat(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
		                      double from_y, double to_x, double to_y, double launch_height,
		                      double delay_seconds, int variant, bool play_launch_sound,
		                      double block_width_tiles, double block_height_tiles, std::uint32_t cast_id);

		// Does `spell_id` author an `end_burst`? Asked by the caller before it goes looking for the aim point
		// a burst needs, so a spell without one costs nothing. False for an unknown id.
		[[nodiscard]] bool has_end_burst(std::string_view spell_id) const;

		// Play the CLIMAX of a server-resolved cast: the spell's authored `end_burst` volley, landing around
		// the AIM point (to_x, to_y) starting `delay_seconds` from now. Called once per resolve, after the
		// beats, because the beats describe a sweep and say nothing about where it ends up.
		//
		// The aim is the caller's to supply and is NOT the last beat: a beat schedule's farthest tile is the
		// corner of the area outcome, several tiles past what the player aimed at. No-op for an unknown id or
		// a spell that authors no burst.
		//
		// block_width_tiles / block_height_tiles are the SERVER'S footprint for this spell, in whole tiles,
		// and they override the authored block outright. Pass 0 for either when the server states none (a
		// display-only cast with no world.db row) and the authored default stands. The size is handed in
		// rather than authored because every other extent of a resolved cast is already the database's - the
		// beats carry it - and the climax is the one part with no beat behind it (spells.md 4.33).
		void cast_end_burst(std::string_view spell_id, hb::shared::game::direction dir, double from_x,
		                    double from_y, double to_x, double to_y, double launch_height,
		                    double delay_seconds, double block_width_tiles, double block_height_tiles);

		// Seconds the caster must stand still for `spell_id`: its authored `cast_seconds` when set, else
		// derived from how long its jitter chain streams for (no jitter = 0, instant). The in-game screen
		// locks the player's movement this long after the cast. 0 for an unknown id.
		[[nodiscard]] double cast_length(std::string_view spell_id) const;

		void update(double step_seconds);
		// Drop every live instance and every launch still queued behind a stagger, and STOP every field's
		// loop: a map change leaves those fields behind (the destination's cells stream in and start their
		// own), and leaving the world must not leave a crackle playing under the menu.
		void clear();

		// --- PERSISTENT GROUND FIELDS (.claude/design/plans/ground_fields.md 8) ---------------------------------
		//
		// A field cell is the first thing here that is NOT fire-and-forget. Everything else this class plays
		// is caused by a cast, lives for its own authored window and is never spoken of again; a field cell
		// is a world object the SERVER owns - it is streamed in long after the cast that made it, it outlives
		// that cast, and it is retired by a message rather than by running out. So it needs three things
		// nothing else here needed: a KEY the server can name it by, an entry point into the middle of a
		// repeating stage, and a way to retire ONE instance with or without its closing stage.
		//
		// ONE MESSAGE IS ONE TILE. The server owns the footprint, so a cell spawns exactly one instance per
		// authored impact LAYER, on the tile it names. The layer's emitter PATTERN - `tiles`, `count`,
		// `scatter`, `along_path` - is the LOCAL cast's footprint and is deliberately not replayed here: a
		// five-cell Fire Wall would otherwise draw twenty-five flames, and the authored pattern and the
		// server's cell list would be free to disagree about which tiles burn (spells.md 4.33). The pixel
		// `offsets` anchor still applies - it nudges the art on its tile and states no footprint at all.
		//
		// `age_ms` PICKS THE STAGE: 0 means placed NOW and plays the opening stage; anything else joins the
		// repeating stage MID-LOOP, which is what makes walking back into view of a burning wall correct
		// instead of replaying its ignition. `remaining_ms` is a DISPLAY HINT and is clamped, never trusted -
		// it is data the client did not author (.claude/design/effects/staged.md 10).
		//
		// A cell landing where the same effect already burns ADOPTS that instance rather than laying a second
		// one, exactly as a local cast does (staged.md 10a): the tile's fire belongs to whoever placed it
		// last, and it resumes at the same point in its loop so re-igniting stays invisible. A duplicate of a
		// cell already live is ignored outright - re-sending it must never restart the fire.
		void place_field_cell(std::uint32_t cell_id, std::uint32_t field_id, std::string_view spell_id,
		                      double world_x, double world_y, std::uint32_t age_ms,
		                      std::uint32_t remaining_ms);
		// Retire ONE cell. `play_outro` runs the layer's closing stage from the top of the loop it is in;
		// false drops the instance on the spot.
		//
		// THE CALLER'S CHOICE IS THE VANISH REASON AND NOTHING ELSE. An expiry (or an early removal) is the
		// hazard ENDING and plays the outro; leaving the interest area is the OBSERVER moving, and playing an
		// outro for that would show a wall dying while it is still burning. That distinction is why the
		// vanish carries a reason at all where a ground item's does not - an icon has no outro to suppress.
		void retire_field_cell(std::uint32_t cell_id, bool play_outro);
		// Is this cell currently alive here? False once it has been retired, including while its outro is
		// still drawing - the outro is a dying sprite, not a cell the server can still name.
		[[nodiscard]] bool has_field_cell(std::uint32_t cell_id) const;

#ifdef DEF_CLAUDE_TESTING
		// What a live field cell IS right now, for the agent bridge. A field's whole correctness is invisible
		// to a screenshot: "joined mid-loop rather than replaying the intro" and "still in its repeating
		// stage" are statements about WHICH FRAME of WHICH STAGE is showing, and a capture of a fire cannot
		// answer either. This reports the same numbers the draw reads, so a test asserts on them directly.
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

		// World-layering seam (mirrors effect_player): each live effect instance is a world drawable the in-game
		// screen interleaves into its depth-sorted world pass, so a bolt/burst is occluded by nearer objects and
		// draws over farther ones. `anchor` gives an instance's CURRENT GROUND world point (its depth tile).
		[[nodiscard]] std::size_t world_sprite_count() const { return m_live.size(); }
		void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
		// The authored layer index of a live instance - the world pass's tie-break so a multi-layer impact
		// draws in the order spells.json lists, whatever order the instances happen to sit in m_live.
		[[nodiscard]] int world_sprite_order(std::size_t index) const;
		// The light a live layer emits right now, or false when it emits none. Pushed onto the frame's
		// light_controller by the caller - a spell is an emitter like any other, not a thing that draws
		// its own glow.
		[[nodiscard]] bool world_sprite_light(std::size_t index, light_emitter& out) const;
		// This instance's bolt channel, or empty when it is not a beam. The caller copies it into the light
		// controller's own point buffer (light_controller::set_path) so the emitter stays a sortable value -
		// which is why the geometry is exposed rather than the emitter carrying it.
		[[nodiscard]] std::span<const world_point> world_sprite_path(std::size_t index) const;
		// PER-PIXEL LIGHT: blits this layer's baked lightmap frame into the light layer at the sprite's own
		// position. Call the SPILL tier inside begin/end_light_layer, the CORE tier inside the over-expose
		// layer - the split between them is derived in effect_player::draw_light_frame.
		//
		// A BEAM LAYER DRAWS NOTHING HERE, in either tier: it has no lightmap, and the channel already reaches
		// the light layer through world_sprite_emits_light + draw_world_sprite. Doing it here as well would
		// simply draw the same bolt twice a frame.
		void draw_world_light(std::size_t index, renderer& target, const camera& view,
		                      effect_player::light_tier tier) const;
		// Whether this layer emits light - and so whether its sprite belongs in the post-composite pass
		// rather than the depth-sorted one, so the dark it lights cannot dim it.
		[[nodiscard]] bool world_sprite_emits_light(std::size_t index) const;
		void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;
		// Draw an instance's drop shadow under `projection`: its ground silhouette offset by the live flight
		// elevation. No-op unless the effect casts a shadow.
		void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
		                       const shadow_projection& projection) const;
		// Whether a live layer will draw a sprite drop shadow AT ALL - draw_world_shadow's answer, available
		// BEFORE the draw, and the spell-side twin of effect_player::world_sprite_casts_shadow. The shadow pass
		// holds instance indices rather than effect ids, and it has to know in advance: an instance handed a
		// shadow source it never draws for still makes in_game_screen::has_shadow_casters answer true for
		// whichever lamp claimed it, and that lamp then pays begin_light_merge, begin_shadow_mask and the whole
		// masked-pool round trip, every frame, for a mask that can only ever come out empty.
		//
		// It answers the LAYER, not this instant: draw_world_shadow's timing tests are deliberately not repeated
		// here, so the answer holds for an instance's whole life and cannot disagree with the draw about what
		// the layer IS. That leaves it conservative in ONE direction only - it can say true on a frame whose
		// draw happens to skip (an impact still waiting on whatever causes it), which costs no more than the
		// empty pass the caller pays today; it cannot say false for a frame that does draw, which would
		// silently drop a real shadow.
		[[nodiscard]] bool world_sprite_casts_shadow(std::size_t index) const;

		// A BOLT NO LONGER LIGHTS ANYTHING. The channel glow (a wide soft ribbon laid along each bolt's own
		// jagged path, in the light layer, plus its post-composite kicker) was deleted with the rest of the
		// bespoke emitters - .claude/design/plans/partial/lighting-rework.md 1a. The bolt itself still draws exactly as it
		// did; only its emission is gone, and it comes back as a contributor to the one field.

	private:
		// A random spread applied to an emitter's spawn points, as a FRACTION of the effect's own sprite radius
		// (so it scales with the sprite). Elliptical (2:1) so the spread lands ACROSS the isometric ground.
		struct scatter_spec
		{
			bool enabled = false;
			double min_fraction = 0.0; // inner radius (0 = fills to the centre); fraction of the sprite radius
			double max_fraction = 0.0; // outer radius; e.g. 2.0 = out to double the sprite radius
		};

		// How a set of timed items is spread over TIME. Used at TWO levels: on a spell it staggers the
		// VOLLEY's `count` shots; on an emitter (emitter_position) it staggers that layer's instances, so a
		// firework's fountains go off one after another instead of together. Authored as either
		//   0.25                 - an EVEN step: item k fires at k * step (rhythmic, deterministic)
		//   {"min": a, "max": b} - RANDOM: each item draws its own delay in [a, b] (organic)
		// Either way the FIRST item fires at the window's start (0, or an authored min), so a cast always
		// begins the instant it is cast rather than waiting out a random draw.
		// Timing is deliberately separate from the caster's movement lock - see spell_def::cast_seconds.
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

		// A volley-wide re-aim of the TARGET: each of the spell's `count` shots gets its OWN ground point.
		// A shot's projectile and its impact share that point, so the missiles fan out and each one bursts
		// where it lands - an area barrage (a Mass volley). Distinct from an emitter's scatter_spec, which
		// spreads the instances of ONE shot in place, and from emitter_position::tiles, which patterns an
		// impact around a single aim point WITHOUT re-aiming the missile that caused it.
		//
		// Shape, in priority order: a `tiles` pattern (deterministic), else width+height (a rectangle), else
		// radius (a disk). The random shapes suit a barrage whose footprint the player is not meant to learn;
		// the tile pattern suits one they are - a three-bolt fan lands on exactly three tiles, every cast.
		struct spread_spec
		{
			bool enabled = false;
			// > 0 selects the PATH shape: a random point anywhere on the caster->target line, spread up to
			// this many tiles sideways. The other shapes all cluster around the aim point; this one covers
			// the whole way there, which is how the 1999 Blizzard rained ice down the length of its cast
			// instead of dropping it all on the target. Takes priority over the disk and the rectangle.
			//
			// Authored as `path_width`, NOT `along_path`: the width is what it measures, matching its
			// siblings above, and `position.along_path` is a different key of a different type in a
			// different block. .claude/design/effects.md section 10d exists because two identically named keys
			// across those two blocks had already caused exactly that confusion once.
			double path_width_tiles = 0.0;
			double radius_tiles = 0.0; // disk radius (tiles) - used when width/height are 0
			double width_tiles = 0.0;  // rectangle width in tiles (x); > 0 with height selects a rectangle
			double height_tiles = 0.0; // rectangle depth in tiles (y, floor-squashed like the disk case)
			// Whole-tile aim points, one per shot: shot k takes entry k (wrapping). Read in facing space when
			// `facing_space` is set, exactly like emitter_position::tiles - so [[0,-1],[0,0],[0,1]] is a line
			// of three ACROSS the cast direction whichever way the caster faces.
			std::vector<std::pair<int, int>> tiles;
			bool facing_space = false;
		};

		// THE CLIMAX of a cast: one extra volley fired at the AIM END, after the schedule that led to it.
		// Authored as `end_burst`, and the whole reason it exists is that a resolved cast has no way to say
		// "this part is the end" - every beat is one tile, timed by its distance, and a shot lands on each
		// identically. So a corridor spell has no arrival: the storm simply stops. This states the arrival.
		//
		// It is a VOLLEY, not a new kind of thing: `count` shots over `jitter`, scattered by `spread` around
		// the aim point, fired through the spell's OWN projectile and impact groups. So the burst is made of
		// the same falling ice as the rest of the cast and needs no second set of layers authored for it.
		//
		// It adds no FOOTPRINT: the beats still say where the cast landed and the burst lands inside them,
		// so nothing here draws on a tile the resolver never touched. Its size is a LOOK, deliberately
		// independent of the damage area (Blizzard's is the 1999 client's own +-60 px on both axes,
		// working/reference/original/Client/Game.cpp:15292, which is 3.75 tiles across at 32 px per tile).
		struct burst_spec
		{
			bool enabled = false;
			int count = 1;       // shots the climax fires
			jitter_spec jitter;  // how they spread over TIME (absent = all at once)
			spread_spec spread;  // where each one lands around the aim (empty = all on the aim point)
		};

		// The two points every cast knows. Used for both ends of a beam and for where a projectile layer
		// spawns, so the two never drift apart on what "the target" means.
		enum class cast_anchor
		{
			caster, // where the cast came from
			target, // the aimed point (this SHOT's own point, when the volley spreads)
		};

		// One end of a beam: which of the cast's two known points it hangs off, plus a pixel offset. BOTH
		// ends are always authored, so the same bolt serves a sky strike (target + a large negative y) and
		// a bolt thrown from the hands (caster + a small lift). Screen +y is DOWN, so "up" is negative.
		struct beam_end
		{
			cast_anchor anchor = cast_anchor::target;
			double offset_x = 0.0;
			double offset_y = 0.0;
		};

		// A PROCEDURAL lightning bolt - geometry, not a sprite sheet, because it must re-shape every flicker
		// and span an arbitrary distance. The path is a midpoint-displacement walk from `from` to `to`
		// (recursively split each span and push the midpoint sideways by a halving amount), redrawn on a new
		// random shape every flicker step and fading out over the whole life. Each segment draws as a few
		// stacked quads: a wide dim glow under a thin bright core.
		struct beam_spec
		{
			bool enabled = false;
			beam_end from;
			beam_end to;
			int splits = 5;             // subdivision levels; the path gets 2^splits segments
			// px the FIRST midpoint may wander sideways, scaled by roughness at each finer level. Named
			// `wander` and not `jitter` because it is a DISTANCE - the jitter elsewhere in this schema is a
			// time (jitter_ms), and a schema-wide edit once conflated the two and silently flattened a bolt.
			double wander = 18.0;
			double roughness = 0.62;    // how much wander each finer level keeps (0.5 = smooth ribbon,
			                            // higher = the sharp small kinks a real bolt has)
			int forks = 0;              // extra branches that peel off the path and die out early
			// HOW THE CHANNEL IS LIT - the core and glow widths and colours, what a lit segment burns toward
			// (`hot`, `hot_mix`, `hot_width_gain`: the cold blue burns out near-white and the channel swells, so
			// the surge reads as heat racing up rather than a brightness step), and how dim the groping leader
			// is (`leader_alpha`). Held as the shared bolt_style (bolt_geometry.h) so the one draw both
			// lightning consumers go through takes it whole. The spells.json keys are unchanged and still sit
			// flat in the beam block; only where the parsed values land moved.
			bolt_style look;
			// A strike runs in four phases, mirroring how real lightning reads:
			//   LEADER  - the channel gropes downward, re-rolling its shape every flicker and drawn dim
			//   SURGE   - contact: the return stroke races back UP the channel from the impact, the shape
			//             LOCKS (no more re-rolling) and everything the front has passed snaps to full
			//   HOLD    - the whole solidified channel burns at peak
			//   FADE    - it dies away, shape still frozen
			double flicker_seconds = 0.012; // one leader shape's dwell before it re-rolls
			int flashes = 5;                // leader shapes; flicker * flashes = the leader phase
			                                // (how dim that leader burns is look.leader_alpha)
			double surge_seconds = 0.045;   // the return stroke's climb up the channel
			double hold_seconds = 0.05;     // the solid channel at full brightness
			double fade_seconds = 0.22;     // the die-away
			// A bolt's ONE authored light intensity, BACK now that the bolt is a field contributor again -
			// which is exactly the condition .claude/design/plans/partial/lighting-rework.md 1a set for its return.
			//
			// path_light is what the CHANNEL throws, and it is the spell's own tuning knob for its light: the
			// bolt is procedural, so there is no effects.json entry to author against and this is where the
			// intent already lives (user: "it is tuned by the spell not the effect"). It is only ONE factor of
			// what the channel finally declares - the layer's light gain multiplies it - so the ceiling that
			// bounds the light is on the product, not on this (spell_player.cpp, max_beam_light_intensity).
			//
			// There was a second intensity here, `peak_light`, "the intensity AT THE IMPACT". It was
			// defaulted, parsed, clamped and stored, and read by nothing - which its own comment admitted. A
			// strike's impact is already a separate authored effect layer with its own light block, so a
			// second intensity on the beam had nothing left to mean, and giving it one would mean a second
			// bespoke emitter. Removed rather than left standing as a promise the code does not keep.
			double path_light = 1.0;
		};

		// Where a layer's instances spawn around the origin: explicit offset points, a total instance count
		// (cycling the offsets), an optional random scatter added to each, and an optional jitter that
		// spreads them over TIME (so a firework's fountains fire one after another, not all at once).
		struct emitter_position
		{
			std::vector<std::pair<double, double>> offsets{{0.0, 0.0}}; // [x, y] px anchors from the origin
			int count = 0;                                             // total instances; 0 = one per offset
			// Land the instances on whole TILES relative to the aim point, as an explicit ordered pattern of
			// [dx, dy] tile steps - e.g. {{0,0},{0,-1},{1,0},{0,1},{-1,0}} is the aimed tile plus N/E/S/W.
			// Instance k takes entry k (wrapping), so the pattern is FULLY DETERMINISTIC: a player can learn
			// exactly which tiles a spell covers, and the server can mirror the same list when it owns the
			// damage. Empty = off (free pixel offsets). Composes with `scatter`, which then jitters each
			// instance WITHIN its tile. Distinct from spread_spec, which re-aims whole SHOTS.
			std::vector<std::pair<int, int>> tiles;
			// When true the tile pattern is read in FACING space instead of world space: each [a, b] means
			// a steps forward plus b steps right of the cast direction, so one authored pattern rotates with
			// the aim. A wall is then [0,-2]..[0,+2] - a line across the caster's facing, whichever way they
			// face. World space (the default) is right for a pattern that must not rotate, like a square
			// block: rotating that 45 degrees would turn it into a diamond.
			//
			// The facing used is the same cardinal-biased one right-click turning uses, so a wall lies square
			// to the direction the player's own body snaps to under that cursor. NOTE this governs `tiles`
			// only - the pixel `offsets` above stay world-locked.
			bool facing_space = false;
			// Spread this layer's instances evenly along the CASTER->TARGET line instead of around the aim
			// point: instance 0 at the caster's feet, the last one on the target, the rest stepped between.
			// It spans the cast's REAL distance, which an authored `tiles` line cannot - that is a fixed
			// number of steps back from the aim point, so a short cast puts its far end behind the caster
			// and a diagonal facing stretches every step by half again. Ordered and evenly spaced, so two
			// layers sharing it stay welded together (an earth wave's rock and its dust are one eruption).
			bool along_path = false;
			// How far out from the caster a path run begins, in tiles - a wave that tears the ground open
			// should not do it underfoot. Aiming CLOSER than this is the player choosing to stand in their
			// own spell, so the standoff is waived and the run starts at their feet: the same bargain the
			// volley spread strikes. It cannot be authored as a pivot, because a pivot shifts every
			// instance alike and would carry the far end off the target with it.
			double start_tiles = 0.0;
			scatter_spec scatter;
			jitter_spec jitter; // per-instance start delay; shifts the WHOLE instance (projectile + impact)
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
		// One resolved step of a layer's playback: an absolute frame window and how long it runs for. A
		// repeating step holds its window on a loop for `seconds`; a plain one plays it once, so its seconds
		// are just frames x frame_ms. Built at load - see effect_layer::plan.
		struct playback_stage
		{
			int frame_start = 0;
			int frame_count = 1;
			bool repeat = false;
			double seconds = 0.0;
		};

		struct effect_layer
		{
			std::string effect;                             // the baked effect id (empty = an invisible timing layer)
			int frame_start = 0;                            // first frame of the (impact) window
			int frames = 1;                                 // impact: window length; projectile: uses the sheet's own
			                                                // directional frames, so this is unused there
			std::optional<double> frame_ms;                 // animation-speed override (nullopt = the effect's own)
			// `frame_ms` resolved against the effect at LOAD. Four consumers read the per-frame delay every
			// frame, and the catalogue lookup behind it builds a std::string to hash - the same cost `plan`
			// and `one_per_tile` are cached here to avoid.
			double frame_ms_resolved = 70.0;
			// THE LIGHT this layer emits, resolved at LOAD. The EFFECT's own authored block is always the
			// default (user, 2026-07-29) and a spell overrides only the keys it names - the same relationship
			// blend, tint and frame_ms already have, so a shared effect can light differently per spell
			// without a second copy of the art. Cached here for frame_ms_resolved's reason: the per-frame
			// path must not do a catalogue lookup that allocates a string to hash.
			effect_player::effect_light light_resolved;
			std::optional<effect_player::blend_mode> blend; // draw-blend override (nullopt = effect default)
			std::optional<color> tint;                      // sprite colour-mod override (nullopt = the effect's own)
			double spawn_height = 0.0;                       // px the effect is lifted off the ground (0 = on it).
			                                                // A projectile layer >0 overrides the cast launch height.
			// Seconds this layer takes to fall from spawn_height to the ground under constant acceleration.
			// 0 = the old behaviour: a projectile's lift tapers LINEARLY across its flight, an impact holds
			// its lift for its whole life.
			//
			// On a PROJECTILE this is the ice-falls-from-the-sky case: the drop is timed on its own rather
			// than stretched over the flight, so ice falls at the same rate whether it lands two tiles away
			// or twelve - and it accelerates, so it hangs and then plummets instead of gliding down. It
			// belongs on the projectile and not the impact because falling is the TRAVEL phase and the
			// shatter on the ground is the impact; the server binds damage to the impact, so a fall modelled
			// as an impact would land damage the moment the ice appeared overhead.
			double fall_seconds = 0.0;
			// HOW LONG THE LAST FRAME IS HELD once the window has played out ("hold_last_ms"). 0 = the old
			// behaviour, which is what every layer but one does: the instance is retired the frame after its
			// last, so a sheet whose final pose is a RESTING one pops out of existence at the moment it
			// settles. Earthworm Strike is the case that named it (the user, 2026-09-08: "it closes its mouth
			// and then disappears instantly and does not look flattering") - the worm's twelfth frame IS the
			// closed mouth, so what the animation reads as is a beat that is never given.
			//
			// AUTHORED PER LAYER, IN spells.json, and not per effect: the layers of one impact finish
			// together today, and holding the sparks and the slash arcs as long as the worm would make the
			// whole burst outstay it. It sits beside frame_ms / blend / tint for that reason - all four are
			// "how THIS spell plays that shared sheet".
			//
			// IT IS A HOLD, NOT AN EXTRA LOOP. The frame walk clamps to the last frame across the tail rather
			// than cycling, so a longer hold can never turn a one-shot into a stutter - see layer_frame_at.
			double hold_last_seconds = 0.0;
			// PROJECTILE only: where the layer spawns. `caster` (the default, and what every projectile did
			// before this) launches from the caster and travels to the aimed point. `target` spawns it at
			// its OWN landing point instead, so it does not cross the ground at all - paired with
			// spawn_height + fall_seconds that is ice appearing overhead and dropping straight down. The
			// spread that scattered the shot still decides WHERE it lands; this only changes where it
			// starts. Room to grow: a ring or a line of launch points are further values of this enum, not
			// a second mechanism.
			cast_anchor spawn_from = cast_anchor::caster;
			bool repeat = true;                             // projectile: loop the anim vs play-once-then-hold
			emitter_position position;                       // how many instances spawn, and where
			beam_spec beam; // when enabled the layer draws a procedural bolt INSTEAD of `effect`'s sprite
			// Cached from the EFFECT (effects.json), not authored per spell - see effect_player::one_per_tile.
			// It has to be the effect's property: instances are matched by effect, so two spells sharing one
			// effect must agree, or "which spell cast it second" would decide whether they stack.
			bool one_per_tile = false;

			// The layer's playback, resolved ONCE at load from the effect's named stages plus this layer's
			// authored selection. Empty = unstaged: the layer plays frame_start/frames straight through, which
			// is what every existing spell does and what the code did before stages existed.
			//
			// Resolving here rather than per frame matters twice over: every catalogue lookup allocates a
			// string, and four consumers read this each frame - so a live lookup would allocate four times per
			// instance per frame AND let those consumers disagree if any one of them resolved differently.
			std::vector<playback_stage> plan;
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
			// MOVEMENT speed (tiles/sec) of something CROSSING THE GROUND, and that is the only thing it
			// describes. What a shot does with it depends on what the spell puts in the air (spawn_shot):
			//   travels  - the flight (distance / speed), and the impact's wait. A wire beat ignores it and
			//              fits the flight to the server's deadline instead.
			//   falls    - a FLOOR under the authored fall_ms, so a long cast cannot outlast its own drop.
			//              This is why the four falling spells author 500: it keeps arrival == fall_ms at
			//              every range. Do not "tidy" it away.
			//   neither  - INERT. A spell with no projectile group waits exactly 0 whatever this says.
			double speed_tiles = 9.0;
			int count = 1;                 // volley: how many shots the cast fires
			jitter_spec jitter;            // how those shots spread over TIME (absent = all at once)
			// Seconds the caster is rooted. ABSENT = derived from the longest jitter chain, so a streamed
			// volley holds the caster through it by default; SET overrides that outright - 0 frees the caster
			// entirely (a celebratory spell you can cast on the move), and a larger value is the seam a
			// channelled spell will use to hold the caster past its own visuals.
			std::optional<double> cast_seconds;
			spread_spec spread;            // area barrage: scatter each shot's TARGET (empty = single aim point)
			burst_spec end_burst;          // the climax fired at the aim end (empty = the cast just stops)
			layer_group projectile;        // flying layers (empty = no projectile)
			layer_group impact;            // burst layers played at the target on arrival
		};

		// One LIVE effect instance a cast spawns - the flat unit the world pass draws. A layer's emitter may
		// spawn several of these (scattered); a volley spawns a set per shot. Projectile instances fly and
		// retire on arrival; an impact instance is held back by its start_delay until whatever causes it has
		// arrived, and then plays its window once.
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
			// A PROJECTILE'S travel time, and only a projectile reads it. An impact used to be handed the same
			// wait here that its start_delay already carried: it did not move the art, but both light paths
			// gated on it, so a burst lit a whole flight after it appeared and a burst shorter than that flight
			// never lit at all. Impacts spawn with 0 (see cast()).
			double flight_seconds = 0.0;
			double start_delay = 0.0;    // volley stagger (seconds after the cast this instance begins)
			double elapsed = 0.0;        // seconds since the CAST
			// The SPELL's impact sound, carried on the instance rather than looked up when it fires: by then
			// only the layer is in hand, and a layer does not know which spell spawned it. Empty on a
			// projectile - only the impact phase sounds - and empty when the spell binds no impact.
			std::string impact_sound;
			// The CAST this instance belongs to, so that cast's identical impact sounds beginning together sound
			// once (emit_impact_sound). A wire resolve's cast_id, a local cast's own key (local_cast_key_base and
			// up), and 0 for an instance no cast groups - a field cell, a climax shot - which is never folded.
			std::uint64_t cast_key = 0;
			std::uint32_t seed = 0;      // per-instance shape seed (a beam re-rolls from seed ^ flicker step)
			int layer_order = 0;         // this layer's index in its authored group; the world pass's tie-break
			// --- a persistent GROUND FIELD cell, and 0 on everything else ---------------------------------
			// The server's key for this tile of the hazard, and the field it belongs to. It is what makes a
			// field instance addressable at all: every other instance here is spawned and forgotten, and the
			// only way to reach one again is to name it. Carried ON THE INSTANCE rather than in a side map so
			// there is no second container for update()'s erase to invalidate - the same reason
			// refresh_tile_instance scans rather than indexes.
			std::uint32_t field_cell_id = 0;
			std::uint32_t field_id = 0;
			// HOW LONG THE REPEATING STAGE HOLDS, when the wire said so instead of the author. Negative means
			// "the layer's own authored plan stands", which is every instance that is not a field cell.
			//
			// It has to be per INSTANCE and not per layer: the layer is shared configuration (one
			// `effect_layer` serves every cell of every cast of that spell), and two cells of the same wall
			// legitimately hold for different lengths - the server jitters each cell's expiry so a wall dies
			// raggedly. Writing it onto the layer would make the last cell placed re-time all the others.
			double hold_override = -1.0;
			// Suppress this instance's begin-edge sounds. A field is ONE event however many tiles it covers,
			// and a cell streamed in was already burning before we could see it - replaying its ignition
			// sound on arrival is the audible half of replaying its ignition frames.
			bool silent = false;
			// Whether this instance has passed its start_delay. The begin edge fires once, on this flag, and not
			// on "was waiting before the step and is not after it": an instance spawned with NO delay is never
			// waiting, so that edge never fired for it - which silenced every spell without a projectile
			// (spells.md 4.82). Set whether or not the instance is silent.
			bool begun = false;
			// THE BOLT'S GEOMETRY, BUILT ONCE PER FRAME AND READ TWICE - by the light that runs along the
			// channel, and by the draw. It used to be rebuilt inside the draw from a seeded RNG and kept
			// nowhere, which meant the light declaration (which runs first) could not see it at all; that is
			// why a bolt lit a disc at its feet instead of its own length. Building it twice would also be a
			// standing chance for the two to disagree about where the bolt is - the same drift m_draw_items is
			// built once to avoid. Empty for any layer that is not a beam.
			std::vector<world_point> bolt_path;
			std::vector<std::vector<world_point>> bolt_forks;
		};

		// --- one description of an impact layer's playback, used by EVERY consumer -----------------------
		// Retirement, the sprite draw and the shadow draw each used to re-derive "how long does this run"
		// and "which frame is it on" from their own arithmetic. That only agreed because a window was
		// always exactly one linear pass; anything else (a looping stage) would have them disagree, and the
		// failure mode is an instance retired mid-draw or drawn past its end. These three are now the single
		// source of truth - do not re-derive playback anywhere else.
		//
		// The layer's total on-screen play time.
		//
		// `hold_override` replaces the AUTHORED length of the repeating stage with one the wire supplied (a
		// ground field's; see live_fx::hold_override). Negative keeps the authored plan, which is every
		// caller that is not a field cell. It is an explicit argument at every call site rather than a
		// default, because the four playback consumers must never be able to answer this differently: a
		// consumer that silently took the authored 30 s while its neighbours took the wire's 6 s would draw
		// past the end or retire mid-draw, which is the exact failure this trio exists to prevent.
		[[nodiscard]] double layer_total_seconds(const effect_layer& layer, double hold_override) const;
		// How far through its flight an instance is, 0 at launch and 1 on arrival (1 for anything that
		// does not travel). The one place that decides it, so the ground position and the height can
		// never disagree about where in its travel the instance currently is.
		[[nodiscard]] static double flight_fraction(const live_fx& fx, double life);
		// How high off the ground an instance draws, `life` seconds into its playback. A layer authored
		// with a fall descends under constant acceleration on its OWN clock and stays down once it lands;
		// otherwise a projectile's lift tapers away across its flight and an impact holds it. Everything
		// it needs is on the instance, so the sprite, the shadow and the light cannot disagree about how
		// high the effect currently is - the pair to instance_ground.
		[[nodiscard]] double instance_elevation(const live_fx& fx, double life) const;
		// The absolute sheet frame this layer shows at `life` seconds, or nullopt once it has finished.
		// `hold_override` means what it means on layer_total_seconds.
		[[nodiscard]] std::optional<int> layer_frame_at(const effect_layer& layer, double life,
		                                                double hold_override) const;
#ifdef DEF_CLAUDE_TESTING
		// Which stage of the plan `life` sits in, and whether that stage is the repeating one. -1 when the
		// layer is unstaged or the plan has already run out. A READOUT, not a fifth playback consumer: the
		// draw asks layer_frame_at, which walks the same plan by the same rule.
		[[nodiscard]] int layer_stage_at(const effect_layer& layer, double life, double hold_override,
		                                 bool& repeating) const;
#endif
		// The layer's repeating stage, if it has one: where that stage begins in the plan and how long one
		// loop of it lasts. False when nothing repeats (or the cycle is degenerate). Shared by the two
		// places that need it - reading an instance's loop phase, and restoring that phase on a refresh -
		// so the two can never disagree about where the loop starts.
		[[nodiscard]] bool repeating_cycle(const effect_layer& layer, double& stage_start, double& cycle) const;
		// How far into its repeating stage's current cycle an instance at `life` sits.
		[[nodiscard]] double burn_cycle_offset(const effect_layer& layer, double life) const;
		// Round `seconds` UP to a whole number of `cycle`s. The authored hold is rounded the same way at load
		// (see resolve_plan), so the closing stage always takes over from the TOP of a loop rather than
		// part-way through a frame - and the time-based total can never disagree with the frame-based walk.
		// A wire-supplied hold has to obey the same rule or a streamed-in fire would die mid-flicker.
		[[nodiscard]] static double round_up_to_cycles(double seconds, double cycle);
		// The live instance of `layer`'s EFFECT already playing on that tile, or nullptr. Matched on the
		// effect and not the layer, so a Fire Wall landing across a Fire Pillar finds it - what shares a tile
		// is the fire itself, whichever spell laid it. Shared by the local one_per_tile refresh and by a
		// field cell's placement, so the two can never disagree about what "already burning here" means.
		[[nodiscard]] live_fx* find_tile_instance(const effect_layer& layer, double world_x, double world_y);
		// For a one_per_tile layer: if this effect is already burning on that tile, hand it to THIS layer
		// with a full life again and report true, so the caller spawns nothing. The tile's fire belongs to
		// whoever placed it last - it adopts that spell's duration and look - but resumes at the same point
		// in its loop, so it does not visibly restart.
		[[nodiscard]] bool refresh_tile_instance(const effect_layer& layer, int layer_order, double world_x,
		                                        double world_y);
		// Re-point a live instance at `layer` and resume it at the same point in its loop, returning the
		// loop phase it resumed at. The whole of "the tile's fire belongs to whoever placed it last" -
		// refresh_tile_instance is this plus the tile search, and a field cell needs the phase back so it can
		// size its own hold from it.
		double adopt_instance(live_fx& fx, const effect_layer& layer, int layer_order) const;
		// Resolve one [a, b] whole-tile step to a ground-pixel offset. World space (facing_space false) takes
		// the step as-is; facing space reads it as `a` steps FORWARD plus `b` steps RIGHT of `dir`. Shared by
		// the emitter pattern (which places an impact around one aim point) and the volley spread (which
		// re-aims whole shots), so the two can never drift apart on what "two tiles right" means.
		static void tile_step_offset(const std::pair<int, int>& step, hb::shared::game::direction dir,
		                             bool facing_space, double& off_x, double& off_y);
		// A layer's per-frame delay (ms): its own override if set, else the effect's frame_ms.
		[[nodiscard]] double resolved_frame_ms(const effect_layer& layer) const;
		// Whether a layer produces anything at all. An empty `effect` is usually a pure timing layer, but a
		// beam draws geometry rather than a sprite, so it spawns on an empty effect too.
		[[nodiscard]] static bool layer_spawns(const effect_layer& layer);
		// Does this spell CROSS THE GROUND? True when any projectile layer launches at the caster, which is
		// the one shape that owns a flight it can fit to a deadline. Ice that appears over its own tile and
		// falls (spawn_from target), a bolt that strikes with no projectile at all, and a pure impact all
		// answer false: they have nothing to spend a wait on, and back-dating them would start a storm before
		// the cast that threw it (spells.md 4.44). Asked of the whole GROUP, not of one shot's pick, so
		// beat_delays - which has no shot to ask about - and spawn_shot cannot disagree.
		[[nodiscard]] static bool travels_from_caster(const spell_def& def);
		// Does this layer's emitter place instances on OTHER TILES? True for `along_path` and for a `tiles`
		// pattern, and false for everything else an emitter can say. That is the whole test behind
		// `server_owns_footprint` (see spawn_layer_instances), and it is a test on the PLACEMENT RULE rather
		// than on the number of instances: `offsets` are pixels and `scatter` is a fraction of the effect's
		// own sprite radius, so both nudge the art around the point it was given and neither claims a tile the
		// server did not name. `tiles` and `along_path` are the two that measure in TILES, and they are
		// therefore the two a resolved cast has already had decided for it.
		[[nodiscard]] static bool layer_states_footprint(const effect_layer& layer)
		{
			return layer.position.along_path || !layer.position.tiles.empty();
		}
		// How many instances a layer's emitter produces: one per authored anchor, or one per TILE when a
		// pattern is given, unless `count` overrides - capped at max_emitter_instances.
		//
		// `server_owns_footprint` collapses a FOOTPRINT layer to its anchors alone, and the `count` goes with
		// the pattern rather than surviving it: on a layer that states `along_path` or `tiles`, `count` IS the
		// pattern's length ("ten instances stepped along the cast line"), so honouring it with the placement
		// rule suppressed would stack ten identical sprites on one point instead of spreading them over ten.
		// A layer that states no footprint keeps its `count` untouched, because there the number is a cluster
		// size - blizzard's two sparkles, ice_strike's three ground marks - and a cluster is a look, not a
		// footprint.
		//
		// Shared deliberately. The spawn path and the derived cast lock both need this number, and when they
		// each carried their own copy the two drifted: the lock's copy missed the cap and treated a beam-only
		// layer as spawning nothing, so a mistyped count over-rooted the caster and a bolt's jitter never
		// reached the lock at all. The LOCK asks for the authored number (the default) - it is the movement
		// lock the player pays for casting, decided from spells.json before any resolve exists to narrow it.
		[[nodiscard]] static int layer_instance_count(const effect_layer& layer,
		                                              bool server_owns_footprint = false);
		// The longest the whole cast streams for: the volley's jitter span plus the widest emitter jitter span
		// any of its layers adds on top. This is what cast_length falls back to when cast_seconds is absent.
		[[nodiscard]] static double jitter_total_span(const spell_def& def);
		// The absolute sheet frame a flying projectile LAYER shows at `life` seconds: a directional sheet walks
		// its dir block; a plain (non-directional) layer animates its frame_start/frames window, so a glow overlay
		// can ride the missile. Loops unless the layer is play-once (then it holds the last frame).
		[[nodiscard]] int projectile_frame(const effect_layer& layer, int dir, double life) const;
		// The active layer(s) of a group for volley shot `shot_index`, per the group's mode. `cast_pick` is the
		// layer index chosen ONCE for the whole cast (order / random_cast); `random` re-rolls each shot.
		[[nodiscard]] std::vector<const effect_layer*> active_layers(const layer_group& group, int shot_index,
		                                                             int cast_pick) const;
		// --- procedural bolts -------------------------------------------------------------------------
		// The shared beam strip, built on first use (it needs a renderer, so not in the constructor).
		void ensure_beam_texture(renderer& target) const;
		// Resolves one authored beam end to a world point for this instance.
		[[nodiscard]] static world_point beam_point(const beam_end& end, const live_fx& fx);
		// The GROUND point an instance occupies `life` seconds in - the ONE place that decides it, because
		// the depth sort, the sprite, the shadow and the light must all agree on where it is. A projectile
		// crosses from where it launched to where it lands, its emitter offset tapering out as it closes.
		void instance_ground(const live_fx& fx, double life, double& ground_x, double& ground_y) const;
		// (A path's SHAPE and its DRAW are the free build_bolt_path / draw_bolt_path in bolt_geometry.h, shared
		// with the electrocuted status's static electricity. What stays here is what only a strike has: its
		// anchors, its forks and its four-phase clock.)
		// A strike's phase readout at `life` seconds: how bright it is, how much of the channel the return
		// stroke has lit, and whether the shape has locked (contact made).
		struct beam_phase
		{
			bool alive = false;
			bool locked = false;    // the return stroke has connected: stop re-rolling the shape
			double alpha = 0.0;     // 0..1 brightness of the channel
			double lit_fraction = 0.0;
			int shape_step = 0;     // which leader shape to draw (ignored once locked)
		};
		[[nodiscard]] static beam_phase beam_phase_at(const beam_spec& spec, double life);
		[[nodiscard]] static double beam_total_seconds(const beam_spec& spec);
		// The whole bolt for one live instance at `life` seconds: the main path plus its forks.
		void draw_beam(const live_fx& fx, renderer& target, const camera& view, double life) const;
		// Rebuilds one bolt's channel and forks into the instance, from the same seed the draw used to roll
		// inline. Called once per frame from update(), before anything reads the geometry.
		static void rebuild_bolt_geometry(live_fx& fx, double life);

		// The `variant` that means "NOBODY NAMED A LOOK - compose the picks here". A local cast passes it, and
		// so does a beat whose variant is the default 0, because pinning every layer group to index 0 is a
		// choice and a beat that named nothing has not made one. Negative so it can never collide with a real
		// layer index the wire might carry.
		static constexpr int volley_variant_compose = -1;

		// Where LOCAL cast keys start (live_fx::cast_key): one past the largest 32-bit wire cast_id, so a dev
		// Magic page cast can never be grouped with a server resolve that happens to share its number.
		static constexpr std::uint64_t local_cast_key_base = std::uint64_t{1} << 32;

		// The authored volley itself: `count` shots re-aimed over the authored `spread`, each handed to
		// spawn_shot. ONE implementation behind both cast() and cast_volley_beat(), so a wire-driven volley
		// cannot drift from the locally composed one the dev Magic page draws - which is exactly the oracle a
		// one-beat resolve is supposed to match.
		//
		// `base_delay` is added to every shot's authored jitter, and `delay_is_arrival` says which end of the
		// flight all of that describes (see spawn_shot). `journal_id` is the def's own key, used only by the
		// testing journal - the caller already holds it from the lookup, so this does not repeat the find.
		//
		// block_width_tiles / block_height_tiles are the server's damage footprint in whole tiles, or 0 when
		// there is none. A local cast passes 0 and keeps the authored numbers outright, which is what makes
		// the dev Magic page the oracle a wire cast is checked against (spells.md 4.33a).
		//
		// `cast_key` groups every shot's impact sound under the one cast (live_fx::cast_key).
		void play_volley(const spell_def& def, const std::string& journal_id, std::string_view spell_id,
		                 hb::shared::game::direction dir, double from_x, double from_y, double to_x,
		                 double to_y, double launch_height, double base_delay, int variant,
		                 bool delay_is_arrival, bool play_launch_sound, double block_width_tiles,
		                 double block_height_tiles, std::uint64_t cast_key);

		// Lay ONE shot of a cast: its projectile layers, then the impact layers they cause, with all the
		// timing that sits between the two (flight, a falling layer's own clock, a beam's contact moment).
		// Shared by cast() - which calls it once per volley shot at a point it scattered itself - and by
		// cast_beat(), which calls it once at a point the SERVER chose. Extracting it is what keeps those two
		// paths identical below the aim: everything about how a shot is timed and layered is decided here and
		// only here, so a wire-driven cast cannot drift from a locally composed one.
		//
		// `reaim` faces the missile along its OWN path rather than the cast direction (a scattered shot would
		// otherwise fly sideways); `proj_pick` / `impact_pick` are the already-resolved layer choices for the
		// two groups.
		//
		// WHAT `delay` MEANS IS THE CALLER'S TO SAY, and the two callers say different things. cast() passes a
		// LAUNCH STAGGER - the volley's own rhythm, "this shot begins now" - and gets the old behaviour with
		// `delay_is_arrival` false. cast_beat() passes an ARRIVAL the server committed to, and sets the flag:
		// the shot then launches immediately and its flight is stretched to fill the window, so the impact and
		// the server's damage land on the same instant instead of a whole flight apart (spells.md 4.44).
		// Inverting that unconditionally would silently re-time every local cast, which is why it is a flag
		// and not a rule.
		//
		// `server_owns_footprint` is the OTHER half of the wire path and it is a separate flag on purpose:
		// `delay_is_arrival` is also set by cast_volley_beat, which composes a whole authored volley and must
		// keep every emitter pattern it authored. Only cast_beat passes this one (see spawn_layer_instances).
		//
		// `launch_sound` is THIS SHOT's own launch (sound_bindings shot_launch / burst_launch), heard from the
		// caster at the moment the shot leaves - `delay` on a staggered local volley, zero on a wire beat whose
		// flight is fitted to its arrival. Empty for a spell that launches once per cast instead.
		//
		// `cast_key` is the cast this shot's impact sound is grouped under (live_fx::cast_key); 0 groups nothing.
		void spawn_shot(const spell_def& def, int shot_index, hb::shared::game::direction dir, double from_x,
		                double from_y, double shot_to_x, double shot_to_y, bool reaim, double delay,
		                double launch_height, int proj_pick, int impact_pick, std::string_view impact_sound,
		                std::string_view launch_sound, std::uint64_t cast_key, bool delay_is_arrival = false,
		                bool server_owns_footprint = false);

		// Where shot `index` of a CLUSTER spread lands, as a ground-pixel offset from the aim point: an
		// authored tile pattern, else a width x height rectangle, else a `radius` disk - the same priority
		// order and the same shapes a volley spread uses. `path_width` is deliberately not among them: a band
		// runs the length of a cast and a cluster sits at one point of it, so the key states nothing here (the
		// loader warns rather than silently reading it as something else).
		void cluster_offset(const spread_spec& spread, int index, hb::shared::game::direction dir,
		                    double& off_x, double& off_y);

		// The SERVER'S footprint substituted for whatever shape the spell authored: `block_width_tiles` x
		// `block_height_tiles` whole tiles, world axes, centred on the aim. Both places a stated size reaches
		// - the authored volley and the climax - hand their spread through here, so the two can never drift
		// on what a stated size means.
		//
		// WHY IT REPLACES THE SHAPE RATHER THAN SCALING IT. The disk case is ELLIPTICAL (ground_ring_offset
		// squashes y by ground_ellipse_squash so a scatter lies on the floor), and no ellipse of that fixed
		// 2:1 ratio covers a square box without spilling far outside it: a 5x5 would need a 5.6-tile radius,
		// drawing 11 tiles wide. The squash belongs to a scatter AROUND A POINT, which is a look; a stated
		// footprint is a MEASUREMENT IN TILES, which is the server's, and squashing a measurement is what made
		// the drawn cloud half as deep as the damaged box in the first place. cluster_offset's rectangle is
		// already un-squashed and already world-axis, for exactly that reason, so it is the shape a stated
		// size becomes.
		//
		// The shot COUNT is untouched - that is the art's, and only where the shots land moves. A size of 0 on
		// either axis hands the authored spread straight back.
		[[nodiscard]] static spread_spec with_stated_footprint(const spread_spec& authored,
		                                                       double block_width_tiles,
		                                                       double block_height_tiles);

		// Spawn one layer's emitter instances (its position offsets x count, each + scatter) into m_live, as
		// projectile or impact. `start_delay` is when the instance begins - for an impact that is the whole of
		// its wait - and `flight` is a PROJECTILE's travel time, which an impact passes as 0 (see cast()).
		// sound_on_first is stamped onto the FIRST instance this call lays and no other: an emitter can lay a
		// dozen instances of one event, and they should sound once between them.
		//
		// `server_owns_footprint` SUPPRESSES THE TILE-SPACE PLACEMENT - `along_path` and `tiles`, and the
		// `count` that was their length - and is the same rule place_field_cell already applies for the same
		// reason: a wire beat names ONE TILE the server has already decided on, so replaying a pattern that
		// names tiles of its own applies the footprint twice, once by the server's beats and once by the art.
		// Earth Shock Wave is what named it (user, 2026-09-08): its two impact layers each step TEN instances
		// along the whole caster-to-target line, so a ten-beat corridor drew ten overlapping corridors - 200
		// sprites fused into a solid white smear, against the 20 the schedule asked for. A local cast of the
		// same spell has no beats and looks right, which is precisely the comparison that isolates it.
		//
		// WHAT SURVIVES IS THE LOOK, and that is deliberate rather than a half-measure: the pixel `offsets`
		// anchor, the `scatter` (a fraction of the effect's OWN sprite radius, so it stays on the tile it was
		// given), the emitter `jitter`, and a `count` that is a cluster size rather than a pattern length. So
		// blizzard still lays its two sparkles and three ground marks on every beat, and ice_strike its three
		// footprints per shard - those describe what one impact LOOKS like where it lands, which is the half
		// of the authored entry a resolved cast has always kept (spells.md 4.33).
		void spawn_layer_instances(const effect_layer& layer, int layer_order, bool is_projectile,
		                           hb::shared::game::direction dir,
		                           double from_x, double from_y, double to_x, double to_y, double flight,
		                           double start_delay, double cast_launch_height,
		                           std::string_view sound_on_first = {}, bool server_owns_footprint = false,
		                           std::uint64_t cast_key = 0);

		// Hand `sound_id` to the sink at a world point, if there is a sink and an id. The one place that
		// checks both, so no caller has to. `overlap` is what it does at its voice cap (sound_overlap).
		void emit_sound(std::string_view sound_id, double world_x, double world_y,
		                sound_overlap overlap = sound_overlap::refuse_at_cap) const
		{
			if (m_sound_hooks.play && !sound_id.empty())
			{
				m_sound_hooks.play(sound_id, world_x, world_y, overlap);
			}
		}

		// A cast's IMPACT sound, raised as its impact instance begins. Identical impact sounds of ONE cast that
		// begin within coincident_impact_window_seconds of each other are one landing to the ear and sound once
		// (user, 2026-09-10: "Fire Strike plays 3 of the fire ball sounds at once"); the window CHAINS, so a
		// cluster whose strikes land a distance-ramp step apart folds into its first. A landing that begins
		// later sounds on its own and restarts the oldest copy at the cap, so strikes landing one after
		// another are each heard (sound_overlap).
		void emit_impact_sound(const live_fx& fx, double world_x, double world_y);

		// emit_sound, `delay_seconds` from now: at once when that is not in the future, else queued and
		// counted down by update(). What a volley shot's launch needs, since the shot leaves on its own
		// stagger rather than when the cast that queued it resolved.
		void emit_sound_after(std::string_view sound_id, double delay_seconds, double world_x, double world_y);

		// Re-derive ground field `field_id`'s loop from the cells alive NOW: stop it when none remain, else
		// move it to their centre. The one place a field's voice follows its cells, so a vanish, an adoption
		// and a cell burning out on its own clock cannot disagree about whether a field is still alight.
		void refresh_field_loop(std::uint32_t field_id);

		// A DISPLAY ID THAT RESOLVES TO NOTHING IS AUTHORED-BUT-INERT, AND IT IS NOW SAID OUT LOUD (hard rule
		// 9: invalid authored data is logged and disabled, never silently accepted). All four cast entry
		// points used to `return` on an unresolved id with a bare "harmless no-op" comment, so a world.db
		// spell row naming a display_id that data/spells.json does not carry drew nothing AND reported
		// nothing - and the two failures are indistinguishable on screen from a spell whose art is simply
		// subtle. It is not hypothetical: world.db 0101 seeded seven display ids with its own header noting
		// that none of them was verified to exist.
		//
		// ONCE PER ID, not once per cast: a mis-seeded spell is cast repeatedly and a per-cast warning would
		// be a scroll of one line, which trains the reader to ignore the log.
		void warn_unknown_display_id(std::string_view spell_id) const;

		effect_player& m_effects;
		sound_hooks m_sound_hooks;
		// A one-shot due LATER than the moment it was decided (see emit_sound_after), counted down by
		// update() and dropped by clear() with the shots it belonged to.
		struct pending_sound
		{
			double seconds_left = 0.0;
			std::string sound_id;
			double world_x = 0.0;
			double world_y = 0.0;
		};
		std::vector<pending_sound> m_pending_sounds;
		// The impact sounds begun recently, per cast, for emit_impact_sound's coincidence window. update() prunes
		// anything older than the window, so this only ever holds the last few landings.
		struct recent_impact_sound
		{
			std::uint64_t cast_key = 0;
			std::string sound_id;
			double at_seconds = 0.0;
		};
		std::vector<recent_impact_sound> m_recent_impact_sounds;
		// Seconds of update() since this player was built: the clock the coincidence window reads. Every
		// instance counts its own elapsed time, so nothing else in the spell layer needs one.
		double m_clock_seconds = 0.0;
		// The key the next LOCAL cast (the dev Magic page) groups its impact sounds under (live_fx::cast_key).
		std::uint64_t m_next_local_cast_key = local_cast_key_base;
		// ONE looping voice per GROUND FIELD, keyed on its field_id - never one per cell, since a field is one
		// fire however many tiles it covers. See refresh_field_loop.
		std::unordered_map<std::uint32_t, sound_loop> m_field_loops;
		// Which unresolved display ids have already been reported. `mutable` because the warning is emitted
		// from const-ish cast paths and is a logging concern, not state a cast reads.
		mutable std::unordered_set<std::string> m_warned_unknown_ids;
		mutable std::unique_ptr<texture> m_beam_texture; // the shared beam strip, built on first bolt
		std::unordered_map<std::string, spell_def> m_defs;
		std::vector<spell_entry> m_list; // authored order, for the spell book Magic tab
		std::vector<live_fx> m_live;
		// Shared by every random draw a cast makes: emitter scatter, volley target spread, random/random_cast
		// layer picks, and both jitter levels. All cosmetic. The fixed seed makes a SESSION reproducible, but
		// consumption is data-dependent - authoring a new random draw into one spell shifts every later draw,
		// so other spells' scatter and layer picks move too.
		mutable std::mt19937 m_rng{0x5ca77e7u};
	};

} // namespace hb::client
