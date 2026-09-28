#pragma once

#include "renderer.h" // color (an effect's sprite colour-mod)
#include "shadow.h"   // shadow_projection + shadow_darkness (an effect's drop shadow)

#include "shared/game/sprite_sheet.h" // sprite_frame (frame rects the effect sheets carry)

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include "light_controller.h" // light_emitter - an effect declares one, it does not draw its own glow

#include <span>
#include <vector>

namespace hb::client
{

	class asset_archives;
	class renderer;
	class texture;
	class camera;
	struct loaded_sprite;

	// Data-driven playback of the baked spell/combat effects (effects.hba + data/effects.json). Each effect
	// is ONE sheet of frames; the player spawns short-lived instances at a world position, animates them at
	// the effect's frame rate, and draws each frame additively (or alpha-over) through the renderer. Today's
	// only consumer is the spell-book preview harness; the magic system will drive it later (.claude/design/effects.md).
	// Opaque handle to a LIVE one-shot instance (spawn_once), so a caller that owns a reason for the effect
	// can also end it - a cancelled spell wind-up, a caster who dies or leaves view mid-charge. 0 = no
	// instance: spawn_once returns it for an unknown id or a failed load, so a caller can hold and stop() it
	// unconditionally either way. Handles are minted from a monotonic counter and never reused, so a stale
	// handle (the instance already retired on its own) matches nothing and stop() is a harmless no-op.
	using effect_handle = std::uint32_t;
	constexpr effect_handle invalid_effect_handle = 0;

	class effect_player
	{
	public:
		// How the caster wants the effect drawn - the spell-book's Additive/Alpha buttons pick this per cast,
		// overriding the effect's own default.
		// THE LIGHT AN EFFECT EMITS, authored in effects.json, or absent. An effect declares ONE emitter and
		// the world lighting draws it exactly as it draws a lamp - beam and field tiers, the isometric ground
		// ellipse, a claim on nearby casters' shadows. That is the whole re-authoring: no effect-specific draw
		// tier, no atlas, no settings wiring (.claude/design/effects.md 11, which retired all of that).
		//
		// This is the AUTHORED-ELLIPSE form. .claude/design/effects.md 11a's derived shape - each frame's own bright
		// pixels blurred into a spill - is a later tier and deliberately not attempted first: it lights under
		// a third of the ellipse's width, needs a ground pool underneath it anyway, and its findings are only
		// worth spending once the plain version is tuned against the finished system.
		//
		// PUBLIC because a spell's layers are drawn by spell_player from ITS own instance list, and a spell
		// layer names an effect - so the light has to be reachable by effect id, not just from inside here.
		struct effect_light
		{
			bool present = false;
			// THE ONE KNOB: a source pixel counts toward the light when its brightness is at or above this.
			// Brightness is VALUE x ALPHA - effect art stores saturated RGB and carries its intensity in the
			// alpha channel, so a threshold on RGB alone counts every lit pixel at any setting (measured).
			double threshold = 0.5;
			// The second authored number: how much light a derived level of 1.0 actually means. The derivation
			// is normalised to the sheet's own brightest frame, so it says SHAPE and RELATIVE brightness but
			// cannot say how bright the effect should be against the world. That is this.
			double gain = 1.4;
			// THE CEILING ON THAT NUMBER, and it bounds a COST before it bounds a brightness. Every consumer
			// spends gain as repeated additive passes of a whole quad (effect_player.cpp's `spend`), so a
			// mistyped "gain": 400 does not come out 400 times too bright - it comes out as hundreds of
			// full-quad draws per lit instance per frame.
			// IT SITS BESIDE THE FIELD because gain reaches that draw through TWO DOORS, and bounding one of
			// them is bounding neither: effects.json authors this field (clamped in load()), while a spell
			// layer may override it with a number of its own (clamped in spell_player). Clamping only the
			// override was the half-fix - a spell that overrides nothing copies this whole struct across, so
			// an unbounded value authored on the effect still arrived at the same draw by the other route.
			// spell_player.cpp holds its own max_layer_light_gain at this same 8.0 for the override door; the
			// number is duplicated by hand today, and this is the definition to point that one at when that
			// file is next edited, so the two can never drift apart.
			static constexpr double max_gain = 8.0;
			// Optional. Omitted = derived, which is the point; this is for art whose own pixels are the wrong
			// colour for the light it should throw.
			std::optional<color> tint;
			double height = 0.0; // world px the source floats above its ground point (a fireball hangs)
			// Whether casters standing in this light drop shadows FROM it - false for something that should
			// light without re-aiming what is already there. NOT "casts_shadow": that name belongs to
			// effect_def below and asks the opposite question, whether the SPRITE blocks light.
			bool produces_shadows = true;
		};

		// What the bake derived from one effect's sheet, at load. Matches the authoring tool step for step
		// (working/effects/effect_light_authoring.html) - if one changes, so must the other.
		struct derived_light
		{
			std::vector<float> frame_level;  // 0..1 per frame, normalised to the sheet's brightest
			color tint{255, 255, 255, 255};  // pooled across frames, level-weighted, at full saturation
			double radius_pixels = 0.0;      // the counted pixels' spread, widened by the blur
			// HOW HIGH THE SOURCE SITS above its ground point, from where the counted pixels actually are
			// relative to the frame's anchor. Not authored, because the art already knows: a burst painted
			// well above its anchor IS a light in the air. It matters beyond looks - shadow arbitration skips
			// an emitter with no height, since a light at ground level has no height to cast by, so a derived
			// 0 is why effect lights first cast no shadows at all.
			double height_pixels = 0.0;
		};

		enum class blend_mode
		{
			additive, // the 1999 glow look (SDL_BLENDMODE_ADD)
			alpha,    // alpha-over blend (the PNG's alpha channel, softened over the world)
			none      // draw the sheet as-is, no blend change (its raw RGBA / alpha, no modulation)
		};

		// One named span of an effect's frames - an ignition, a sustained burn, a die-down. Stages are INERT
		// metadata: nothing plays them unless a spell explicitly selects them by id, so an effect that grows
		// stages still plays exactly as it did. `repeat` marks the span a spell can hold for a duration.
		struct stage_def
		{
			std::string id;
			int frame_start = 0;   // absolute into the SHEET, like every other frame index here
			int frame_count = 1;
			bool repeat = false;
		};

		// Load data/effects.json from the archives (one record per effect). False if the manifest is absent.
		bool load(asset_archives& archives);

		// The effect ids in the manifest, sorted - the spell-book's list (ids are the descriptive names).
		[[nodiscard]] const std::vector<std::string>& ids() const { return m_ids; }

		// Start playing effect `id` centred on world pixel (world_x, world_y). override_blend FORCES a blend for
		// this cast (the spell-book Additive/Alpha buttons); nullopt uses the effect's own default_blend from
		// effects.json (the eventual source of truth). No-op for an unknown id. Loads the sheet on first use.
		void spawn(std::string_view id, double world_x, double world_y, std::optional<blend_mode> override_blend,
		           renderer& target, asset_archives& archives);

		// Play an effect ONCE (through its frames, then retire) at a world position, using its own default blend -
		// for a gameplay one-shot like the level-up burst, as opposed to the spell-book's looping preview.
		//
		// total_seconds > 0 PACES the whole animation to fill exactly that long, instead of running at the
		// effect's authored frame_ms: the caller owns a duration (a spell's cast time) and the art has to match
		// it, whatever it was authored at. 0 keeps the authored speed.
		//
		// ground_level draws it UNDER the entities on its tile rather than in the air over them - for an effect
		// playing at a character's own feet, which otherwise covers the character it belongs to.
		//
		// Returns a handle to the live instance (invalid_effect_handle when nothing spawned). A one-shot is
		// spawned for a REASON the caller owns - a spell wind-up, a channelled cast - and that reason can end
		// before the art does (the caster cancels, dies, warps, leaves view), so the caller has to be able to
		// end it too. Ignore the handle for a fire-and-forget burst; hold it for anything whose cause can stop.
		effect_handle spawn_once(std::string_view id, double world_x, double world_y, renderer& target,
		                         asset_archives& archives, double total_seconds = 0.0, bool ground_level = false);

		// Retire the live one-shot `handle` immediately. A no-op for invalid_effect_handle and for an instance
		// that has already finished (handles are never reused, so a stale one simply matches nothing) - so a
		// caller stops unconditionally rather than tracking whether the effect is still running.
		void stop(effect_handle handle);

		// Whether a live instance draws at ground level (under entities). Read by the world pass when it
		// assigns each renderable its co-located tie.
		[[nodiscard]] bool world_sprite_ground_level(std::size_t index) const;

		// Advance every live instance; retire ones that reach the preview cap.
		void update(double step_seconds);

		// World-layering seam: each live instance is a world drawable the in-game screen interleaves into its
		// depth-sorted world pass (so an effect is occluded by nearer objects and draws over farther ones)
		// instead of drawing as a flat overlay. `world_sprite_count` is the live instance count; `anchor` gives
		// an instance's world point (for the depth key); `draw_world_sprite` draws that one instance.
		[[nodiscard]] std::size_t world_sprite_count() const { return m_instances.size(); }
		void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
		void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;
		// Draw a live instance's drop shadow (no-op for a non-shadow effect) under `projection`: the sprite as a
		// dark silhouette on the ground, offset by the effect's elevation so the gap reads as height.
		// Call before draw_world_sprite so the shadow sits under the sprite.
		void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
		                       const shadow_projection& projection) const;
		// Whether a LIVE instance will draw a sprite drop shadow at all - draw_world_shadow's answer, available
		// BEFORE the draw. The shadow pass holds indices rather than ids, and it needs to know in advance:
		// assigning a shadow source to an effect that draws nothing spends a light claim and a mask scratch on
		// an empty draw. True/false here is exactly effect_def::casts_shadow, which load() has already folded
		// the "a thing that glows is not an obstruction" rule into.
		[[nodiscard]] bool world_sprite_casts_shadow(std::size_t index) const;
		// The light a live instance emits right now, or false when its effect authors none. The caller pushes
		// it onto the frame's light_controller, so an effect is an emitter like any other rather than a thing
		// that draws its own glow - which is what the whole reset was for.
		// This is the emitter for the GROUND UNDERLAY and for shadow arbitration; the light the effect
		// actually throws is per-pixel, through draw_world_light.
		[[nodiscard]] bool world_sprite_light(std::size_t index, light_emitter& out) const;
		// WHICH OF THE TWO LIGHT LAYERS a light draw is going into. The same lightmap feeds both, and the split
		// between them is DERIVED from the light's own level x gain rather than authored - see draw_light_frame.
		enum class light_tier
		{
			spill, // the multiply layer: illumination, bounded by the art's own painted colour
			core   // the over-expose layer: only what exceeds that ceiling, added over the composited world
		};
		// PER-PIXEL LIGHT: blits the instance's current lightmap frame additively into the light layer, at the
		// sprite's own anchor and pivot, scaled by that frame's derived level and the authored gain. This is
		// the light - a fire column lights up its whole body because its own bright pixels are what light.
		// Call the SPILL tier inside begin/end_light_layer and the CORE tier inside the over-expose layer.
		// A no-op for an effect with no light.
		void draw_world_light(std::size_t index, renderer& target, const camera& view, light_tier tier) const;
		// Whether this instance emits light - and so whether its SPRITE belongs in the post-composite pass
		// instead of the depth-sorted one. A thing that emits light must not be dimmed by the dark it is
		// lighting, and inside the light layer everything is a multiply, so nothing there can exceed the
		// brightness its art was painted at.
		[[nodiscard]] bool world_sprite_emits_light(std::size_t index) const;
		// Same, for a lightmap frame the caller has already resolved (spell_player owns its own instances).
		void draw_light_frame(std::string_view effect_id, const effect_light& resolved, int frame_index,
		                      double world_x, double world_y, renderer& target, const camera& view,
		                      light_tier tier) const;
		// Bakes every lit effect's lightmap up front. Call from the LOADING SCREEN: the bake scans every pixel
		// of every frame and blurs it eight times, which must not happen on the first cast of a fight.
		void preload_lights(renderer& target, asset_archives& archives);
		// The authored light of an effect by id, or nullptr. For spell_player, whose layers name effects but
		// whose instances it owns itself.
		[[nodiscard]] const effect_light* light_for(std::string_view id) const;
		// Builds the world-lighting emitter for one effect at one FRAME - the derived level, tint and radius
		// of that frame, placed at a ground point and elevation. Shared so a spell layer and a preview
		// instance cannot drift on how an effect's light is shaped; only WHERE it is differs between them.
		// False when the effect emits nothing, or is not loaded, or that frame is dark.
		[[nodiscard]] bool light_emitter_for(std::string_view effect_id, const effect_light& resolved,
		                                     int frame_index, double world_x, double world_y,
		                                     double elevation, light_emitter& out) const;

		// Draw ANY effect's frame as a ground drop shadow (the primitive spell projectiles/impacts share): the
		// sprite silhouette in black at `shadow_darkness`, at the ground point + elevation * projection. No-op if
		// the effect is not preloaded or does not cast a shadow.
		void draw_effect_shadow(std::string_view id, int frame_index, double ground_x, double ground_y,
		                        double elevation, renderer& target, const camera& view,
		                        const shadow_projection& projection) const;
		// Whether an effect draws a sprite drop shadow at all: the authored `shadow` flag AFTER the light rule
		// has been applied to it at load, so a light-emitting effect answers false here exactly as it behaves
		// in draw_effect_shadow. Ask this instead of re-deriving the rule - that is the whole point of it being
		// resolved once, in load(). False for an unknown id.
		[[nodiscard]] bool casts_shadow(std::string_view id) const;

		void clear() { m_instances.clear(); }

		// --- reuse hooks for the magic system (spell_player composes effects into spells) --------------
		// Ensure an effect's texture is loaded up front, so a spell's per-frame draw is a pure lookup. No-op
		// for an unknown id.
		void preload(std::string_view id, renderer& target, asset_archives& archives);
		// Per-frame delay (ms) and default blend of an effect (from effects.json) - a spell reads these to time
		// and blend the effect blocks it drives. Safe defaults (70ms / additive) for an unknown id.
		[[nodiscard]] double frame_ms(std::string_view id) const;
		// The named stage spans of an effect, or an empty span when it has none / is unknown. Read ONCE at
		// spell load to resolve a playback plan - never per frame (every lookup here allocates a string).
		[[nodiscard]] std::span<const stage_def> stages_of(std::string_view id) const;
		// Whether only one of this effect may occupy a tile (see effect_def::one_per_tile). Read at spell
		// load and cached on the layer - never per spawn.
		[[nodiscard]] bool one_per_tile(std::string_view id) const;
		// The effect's own frame window, for a layer that authors neither `frames` nor a usable stage list.
		// Falling back to this makes a stage-resolution failure play the whole effect once rather than a
		// single frame, which is what a bare `frames` default of 1 would otherwise give.
		void window_of(std::string_view id, int& frame_start, int& frame_count) const;
		[[nodiscard]] blend_mode default_blend(std::string_view id) const;
		// Frames per facing for a DIRECTIONAL effect (a missile sheet is 8 facings x this many frames); 0 = the
		// effect is not directional. A property of the EFFECT (not the spell): a directional projectile picks its
		// frame window as dir * frames_per_direction + step.
		[[nodiscard]] int frames_per_direction(std::string_view id) const;
		// Half the widest frame of a PRELOADED effect (its "sprite radius"), in view px - the yardstick a
		// spell emitter's scatter is a fraction of, so a spread scales with the effect's own size. 0 when the
		// effect is not loaded (the caller then applies no scatter).
		[[nodiscard]] double sprite_radius(std::string_view id) const;
		// The VERTICAL EXTENT of a PRELOADED effect's ink over the frame window [frame_start, +frame_count),
		// as the UNION of those frames' boxes in ANCHOR space - pivot-relative, screen-Y down, so "above the
		// anchor" is negative. out_top is the topmost ink row, out_bottom the row just past the lowest.
		// The union, not per frame, because per-frame pivots ARE an effect's animation path: a caller placing
		// a sheet must move the whole animation as one object or it flattens the motion out of it.
		// False when the effect is not loaded or its window is empty - the caller then applies no placement.
		[[nodiscard]] bool frame_extent_y(std::string_view id, int frame_start, int frame_count, int& out_top,
		                                  int& out_bottom) const;
		// The HORIZONTAL extent of the same window, on the same terms: the union of the frames' boxes in
		// ANCHOR space, out_left the leftmost ink column and out_right the column just past the rightmost.
		// Kept a separate call rather than folded into frame_extent_y because the two axes answer different
		// placement questions and every caller so far wants exactly one of them.
		[[nodiscard]] bool frame_extent_x(std::string_view id, int frame_start, int frame_count, int& out_left,
		                                  int& out_right) const;
		// Draw ONE absolute frame of a PRELOADED effect at a world position with a blend - the primitive a
		// spell builds projectiles/impacts from. Silent no-op if the effect isn't loaded. frame_index is
		// absolute into the sheet (a directional effect picks dir * frames_per_direction + step); it is clamped
		// into range. tint_override replaces the effect's own sprite colour-mod (a spell layer's per-spell
		// tint over a shared effect; nullopt = the effect's own). `alpha` fades the whole blit - a status ring on a
		// body that is itself dissolving (.claude/design/plans/spells.md 4.79) - and stays opaque_alpha, untouched, for
		// every caller that does not ask.
		static constexpr std::uint8_t opaque_alpha = 255;
		void draw_frame(renderer& target, const camera& view, std::string_view id, int frame_index,
		                double world_x, double world_y, blend_mode blend,
		                const std::optional<color>& tint_override = {}, std::uint8_t alpha = opaque_alpha) const;

	private:
		struct effect_def
		{
			std::string sheet;       // hba entry path (sprites/effects/<id>)
			int frame_start = 0;     // first frame in the SHEET this effect uses (a multi-effect sheet is split
			                         // into several defs by frame range - all sharing one sheet, no re-bake)
			int frame_count = 1;     // how many frames from frame_start this effect plays (its animation length)
			double frame_ms = 70.0;  // per-frame delay (matches the original m_dwFrameTime later)
			blend_mode default_blend = blend_mode::additive; // from effects.json (the source of truth); the
			                                                 // spell-book can OVERRIDE it per cast for testing
			int frames_per_direction = 0; // >0 = directional sheet (8 facings x this many); 0 = not directional
			// Draw a sun-directional drop shadow of the sprite. Authored as "shadow", but FORCED FALSE at load
			// when a light block is present - a thing that glows is not an obstruction, and resolving that
			// there rather than in the draw is what lets everyone read this flag and get the truth.
			bool casts_shadow = false;
			color tint{255, 255, 255, 255}; // sprite colour MULTIPLY (white = unchanged) - e.g. a green poison recolour
			                                // of a shared sheet, no re-bake; applied at draw as a texture colour-mod
			std::vector<stage_def> stages; // empty = unstaged (the overwhelming majority)
			// Only ONE of this effect may burn on a tile: a cast landing where one already plays refreshes
			// it rather than stacking a second. For a sustained ground effect (a fire) two on one tile is
			// physically one fire, and stacking doubles the sprite. Off by default, because a momentary burst
			// SHOULD stack - two explosions on a tile read as two hits.
			bool one_per_tile = false;
			effect_light light;
		};

		// The GPU texture + frame rects, built lazily on the first spawn of an effect and cached.
		struct loaded_effect
		{
			std::unique_ptr<texture> tex;
			std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
			color tint{255, 255, 255, 255}; // the def's sprite colour-mod, copied here for the draw
			derived_light light;            // what its own pixels say about the light it throws
			// THE LIGHTMAP: the blurred field of every frame, in the derived tint, written into a buffer the
			// size of the SOURCE SHEET so it shares the sprite's own frame table. Same rects, same pivots,
			// same blit - which is why this needs no atlas and no second frame table to keep in step.
			std::unique_ptr<texture> light_map;
		};

		struct instance
		{
			const effect_def* def = nullptr;
			const loaded_effect* art = nullptr;
			std::string id;                             // the effect id (for the shadow-sheet lookup)
			double world_x = 0.0;
			double world_y = 0.0;
			double elapsed = 0.0;                       // seconds since spawn
			blend_mode blend = blend_mode::additive;    // the caster's chosen blend for this instance
			bool one_shot = false;                      // true = play the frames ONCE then retire (no 5s loop)
			// Per-frame delay for THIS instance, overriding the effect's authored frame_ms. 0 = use the def's.
			// Set when a caller needs the animation to fill a duration it owns rather than the one the art was
			// authored at - a spell charge paces its feet effect to the cast time, so the same sheet reads as a
			// 2s wind-up or a fast one without a second copy of the art.
			double frame_ms_override = 0.0;
			// Draw this instance at GROUND level - under the entities on its tile - instead of in the air over
			// them. An effect playing at a caster's own feet is the case: in the air it covers the very
			// character it belongs to, and the glow reads as being in front of them rather than around them.
			// Per-INSTANCE and not per-effect, because the same sheet can legitimately be both: a burst at the
			// feet is ground, the same burst thrown at a target is in the air.
			bool ground_level = false;
			// This instance's stop handle, or 0 for one nobody can stop (every looping preview, and a
			// fire-and-forget one-shot whose caller dropped the handle). Minted from m_next_handle.
			effect_handle handle = invalid_effect_handle;
		};

		// The per-frame delay an instance actually plays at. The ONE place that resolves the override, because
		// two consumers read it (the retire test and the current-frame index) and they must not disagree about
		// how fast an instance is running.
		[[nodiscard]] static double instance_frame_ms(const instance& live)
		{
			return live.frame_ms_override > 0.0 ? live.frame_ms_override : live.def->frame_ms;
		}

		const loaded_effect* ensure_loaded(const std::string& id, const effect_def& def, renderer& target,
		                                   asset_archives& archives);

		// The bake: one authored threshold in, the level curve / colour / reach out, plus `map_out` - the
		// sheet-sized RGBA lightmap that becomes the per-pixel light. See the .cpp.
		static derived_light derive_light(const loaded_sprite& sheet, const effect_light& light,
		                                  std::vector<std::uint8_t>& map_out);
		// How far the blur carries the counted core outward - the reach beyond the core's own spread. Kept
		// beside the bake because the authoring tool blurs by exactly these numbers.
		// The blur the RADIUS derivation still assumes - the underlay pool's reach past the counted core. The
		// lightmap itself is no longer blurred at bake time; see light_glow_steps.
		static constexpr int light_blur_passes = 8;
		static constexpr int light_blur_radius = 3;
		// THE GLOW, BUILT AT DRAW TIME. The bake stops at the weight map, and the spread comes from drawing it
		// this many times at growing size, each step fainter (user, 2026-07-30). Blurring at bake time meant
		// blurring inside the frame's buffer, which clipped the light to the sprite's bounding box; a quad can
		// be drawn as large as it likes, so this has no bound at all.
		static constexpr int light_glow_steps = 6;
		// Extra reach per step, in PIXELS on each side - not a fraction of the frame. A proportional grow makes
		// the spread inherit the art's aspect, so a tall sheet (circle_berserk carries the rune plus the column
		// rising off it) sends its glow up the screen instead of out along the ground.
		static constexpr float light_glow_spread = 9.0f;
		// A LAST-DITCH CAP on how many additive passes one `spend` may draw, layered UNDER the authored bound
		// rather than replacing it. Nothing today can reach it: an authored gain is clamped to
		// effect_light::max_gain where it is parsed, and a frame's derived level is normalised to the sheet's
		// brightest frame so it never exceeds 1.0 - which leaves the core tier at most max_gain - 1.0 to spend,
		// and the spill tier splits at most 1.0 between its steps, so no single step asks for more than one.
		// The two bounds are not redundant. The parse clamp is the one an author is told about and can go and
		// fix; this one only guarantees that no LATER route into the same number - a content-cache refresh, a
		// new override, an arithmetic slip - can turn this loop into unbounded per-frame work unnoticed. Past
		// the cap the light saturates toward white instead (each pass then takes a share above 1.0, and the
		// per-channel tint clamps at 255): a wrong look at a bounded price, rather than a frame that stops.
		static constexpr int max_light_passes = 16;
		// What share of an effect's light the GROUND POOL carries. The lightmap is the light; this is only the
		// underlay that stops the floor going black under something airborne (.claude/design/effects.md 11a).
		static constexpr double effect_pool_underlay_share = 0.35;
		// The height at which an effect counts as fully AIRBORNE and takes the whole underlay. Below it the
		// pool fades out, and at ground level there is none: art lying on the floor lights the floor itself.
		static constexpr double effect_pool_airborne_height = 48.0; // world px, ~1.5 tiles

		// Draw a single frame of a loaded effect at a world position with a blend (the shared blit both the
		// preview instances and the spell primitive route through). frame_index is clamped into the sheet.
		// tint_override replaces the def's sprite colour-mod for this draw (nullopt = the def's own); alpha fades
		// the blit (draw_frame).
		void draw_one(renderer& target, const camera& view, const loaded_effect& art, int frame_index,
		              double world_x, double world_y, blend_mode blend,
		              const std::optional<color>& tint_override = {}, std::uint8_t alpha = opaque_alpha) const;

		// The absolute sheet frame a live instance shows right now (its loop position, or the held last frame
		// for a one-shot). Shared by the sprite blit and the shadow blit so they never disagree.
		[[nodiscard]] int current_frame(const instance& live) const;

		std::unordered_map<std::string, effect_def> m_defs;
		std::unordered_map<std::string, loaded_effect> m_art; // texture cache, keyed by effect id
		std::vector<std::string> m_ids;
		std::vector<instance> m_instances;
		// The stop-handle counter. MONOTONIC and never reused, so a handle held past its instance's own
		// retirement can only ever match nothing - a recycled id would make a late stop() kill whatever
		// happened to land in the slot next.
		effect_handle m_next_handle = invalid_effect_handle;
	};

} // namespace hb::client
