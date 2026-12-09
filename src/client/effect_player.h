#pragma once

#include "flash_spec.h"      // flash_spec - an overexposed burst an effect record can carry (HB-0438)
#include "puff_trail.h"      // puff_trail_spec - a display kind an effect record can carry
#include "light_controller.h" // light_emitter - an effect declares one, it does not draw its own glow
#include "renderer.h"         // color (an effect's sprite colour-mod)
#include "shadow.h"           // shadow_projection + shadow_darkness (an effect's drop shadow)
#include "lang.h"             // string_hash - the art cache's transparent hash

#include "shared/game/sprite_sheet.h" // sprite_frame (frame rects the effect sheets carry)

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hb::client
{

	class asset_archives;
	class texture;
	class camera;
	struct loaded_sprite;

	// Stop handle for a live one-shot (spawn_once). Minted from a monotonic counter and never reused, so a
	// stale handle matches nothing and stop() on it is a harmless no-op.
	using effect_handle = std::uint32_t;
	constexpr effect_handle invalid_effect_handle = 0;

	// Data-driven playback of the baked effects (effects.hba + data/effects.json): spawns short-lived
	// instances at a world point and draws each frame through the renderer (.claude/design/effects.md).
	class effect_player
	{
	public:
		// How an instance is drawn; the spell-book's Additive/Alpha buttons can override the effect's own.
		enum class blend_mode
		{
			additive, // the 1999 glow look (SDL_BLENDMODE_ADD)
			alpha,    // alpha-over blend (the PNG's alpha channel, softened over the world)
			none      // draw the sheet as-is, no blend change (its raw RGBA / alpha, no modulation)
		};

		// Which of the two light layers a light draw goes into; the split is derived in draw_light_frame.
		enum class light_tier
		{
			spill, // the multiply layer: illumination, bounded by the art's own painted colour
			core   // the over-expose layer: only what exceeds that ceiling, added over the composited world
		};

		// The light an effect emits, authored in effects.json (.claude/design/effects/effect-light.md).
		// Public because spell_player draws its own instances and reaches the light by effect id.
		struct effect_light
		{
			bool present = false;
			// THE ONE KNOB: a pixel counts when its brightness (VALUE x ALPHA, not RGB alone) reaches this.
			double threshold = 0.5;
			// How bright a derived level of 1.0 is against the world; the derivation only gives shape.
			double gain = 1.4;
			// Ceiling on gain from BOTH doors (effects.json here, a spell layer's override in spell_player):
			// every consumer spends gain as repeated full-quad passes, so it bounds a per-frame cost.
			static constexpr double max_gain = 8.0;
			// Optional; omitted = derived. For art whose own pixels are the wrong colour for its light.
			std::optional<color> tint;
			double height = 0.0; // world px the source floats above its ground point (a fireball hangs)
			// Whether casters in this light drop shadows FROM it. Not effect_def::casts_shadow, which asks
			// whether the SPRITE blocks light.
			bool produces_shadows = true;
		};

		// One named span of an effect's frames (ignite / burn / die). INERT until a spell selects it by id;
		// `repeat` marks the span a spell can hold for a duration.
		struct stage_def
		{
			std::string id;
			int frame_start = 0;   // absolute into the SHEET, like every other frame index here
			int frame_count = 1;
			bool repeat = false;
		};

		static constexpr std::uint8_t opaque_alpha = 255;
		static constexpr double channel_max = 255.0;                  // an 8-bit colour channel at full
		static constexpr color untinted = untinted_color; // a colour-mod that changes nothing
		static constexpr double default_frame_ms = 70.0; // an effect or layer that authors no frame_ms
		// travel_to speed: 1999 effect 81 moved 10 px per 40 ms frame tick (Game.cpp 14610 gate + GetPoint(..., 10)),
		// i.e. 250 px/s, then held on the target until its frames ended. effects.json has no key for a glide speed.
		static constexpr double glide_pixels_per_second = 250.0;
		static constexpr double min_frame_ms = 1.0;     // a frame delay is a divisor, so never zero
		static constexpr std::size_t rgb_channel_count = 3; // an authored [r, g, b] colour

		// --- the catalogue -------------------------------------------------------------------------------
		// Load data/effects.json from the archives (one record per effect). False if the manifest is absent.
		bool load(asset_archives& archives);
		// The effect id a code role is bound to (effects.json `bindings`), or empty when unbound. A missing
		// role logs once and returns empty; spawning an empty id draws nothing.
		[[nodiscard]] std::string_view binding(std::string_view role);
		// The effect ids in the manifest, sorted - the spell-book's list (ids are the descriptive names).
		[[nodiscard]] const std::vector<std::string>& ids() const { return m_ids; }
		// Ensure an effect's texture is loaded up front, so a per-frame draw is a pure lookup.
		void preload(std::string_view id, renderer& target, asset_archives& archives);
		// Bake every lit effect's lightmap. Call from the LOADING SCREEN, never on a first cast.
		void preload_lights(renderer& target, asset_archives& archives);

		// --- live instances ------------------------------------------------------------------------------
		// A looping preview of `id` at a world point (override_blend nullopt = the effect's own; unknown id no-ops).
		void spawn(std::string_view id, double world_x, double world_y, std::optional<blend_mode> override_blend,
		           renderer& target, asset_archives& archives);
		// Play an effect ONCE, then retire. total_seconds > 0 paces the whole animation to fill that long;
		// ground_level draws it under the entities on its tile. Hold the handle when the cause can stop.
		effect_handle spawn_once(std::string_view id, double world_x, double world_y, renderer& target,
		                         asset_archives& archives, double total_seconds = 0.0, bool ground_level = false);
		// Make a live one-shot glide from where it spawned to a world point at glide_pixels_per_second, then hold
		// there until it retires (HB-0861: the 1999 StormBlade did). No-op for a stale handle.
		void travel_to(effect_handle handle, double to_world_x, double to_world_y);
		// Retire a live one-shot now. A no-op for invalid_effect_handle and for a finished instance.
		void stop(effect_handle handle);
		// Advance every live instance; retire the finished ones.
		void update(double step_seconds);
		void clear() { m_instances.clear(); }

		// --- the world-pass seam: each live instance is a depth-sorted world drawable --------------------
		[[nodiscard]] std::size_t world_sprite_count() const { return m_instances.size(); }
		void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
		// Whether a live instance draws under the entities on its tile.
		[[nodiscard]] bool world_sprite_ground_level(std::size_t index) const;
		void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;
		// The instance's ground silhouette under `projection`; call before draw_world_sprite.
		void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
		                       const shadow_projection& projection) const;
		// draw_world_shadow's answer, available before the draw so the shadow pass spends nothing on it.
		[[nodiscard]] bool world_sprite_casts_shadow(std::size_t index) const;
		// Whether the instance emits light, and so draws in the post-composite pass rather than the sorted one.
		[[nodiscard]] bool world_sprite_emits_light(std::size_t index) const;
		// The ground-underlay emitter for this instance now, or false when its effect authors none.
		[[nodiscard]] bool world_sprite_light(std::size_t index, light_emitter& out) const;
		// PER-PIXEL LIGHT: the SPILL tier inside begin/end_light_layer, the CORE tier inside over-expose.
		void draw_world_light(std::size_t index, renderer& target, const camera& view, light_tier tier) const;

		// --- light by effect id (spell_player owns its own instances) ------------------------------------
		// The authored light of an effect, or nullptr.
		[[nodiscard]] const effect_light* light_for(std::string_view id) const;
		// The world-lighting emitter for one effect at one FRAME, placed at a ground point and elevation.
		// Shared so a spell layer and a preview cannot drift on how an effect's light is shaped.
		[[nodiscard]] bool light_emitter_for(std::string_view effect_id, const effect_light& resolved,
		                                     int frame_index, double world_x, double world_y,
		                                     double elevation, light_emitter& out) const;
		void draw_light_frame(std::string_view effect_id, const effect_light& resolved, int frame_index,
		                      double world_x, double world_y, renderer& target, const camera& view,
		                      light_tier tier) const;

		// --- catalogue queries and draw primitives for spell_player --------------------------------------
		// Safe defaults (default_frame_ms / additive / not directional) for an unknown id.
		[[nodiscard]] double frame_ms(std::string_view id) const;
		[[nodiscard]] blend_mode default_blend(std::string_view id) const;
		// Frames per facing of a DIRECTIONAL sheet (8 facings x this many); 0 = not directional.
		[[nodiscard]] int frames_per_direction(std::string_view id) const;
		// The named stage spans, or empty. Read at spell LOAD only - every lookup here allocates a string.
		[[nodiscard]] std::span<const stage_def> stages_of(std::string_view id) const;
		// Whether only one of this effect may occupy a tile. Read at spell load and cached on the layer.
		[[nodiscard]] bool one_per_tile(std::string_view id) const;
		// The effect's own frame window; leaves the caller's values alone for an unknown id.
		void window_of(std::string_view id, int& frame_start, int& frame_count) const;
		// Whether an effect draws a sprite drop shadow, with the light rule already applied at load.
		[[nodiscard]] bool casts_shadow(std::string_view id) const;
		// Half the widest frame of a PRELOADED effect - the yardstick for an emitter's scatter. 0 if not loaded.
		[[nodiscard]] double sprite_radius(std::string_view id) const;
		// The union of the window's frame boxes in ANCHOR space (screen-Y down, above = negative). The union,
		// because per-frame pivots ARE the animation path. False when not loaded or the window is empty.
		[[nodiscard]] bool frame_extent_y(std::string_view id, int frame_start, int frame_count, int& out_top,
		                                  int& out_bottom) const;
		[[nodiscard]] bool frame_extent_x(std::string_view id, int frame_start, int frame_count, int& out_left,
		                                  int& out_right) const;
		// The effect's puff-trail display (effects.json `puff_trail`), or nullptr when it is a plain effect.
		// Read when a status resolves its display, never per spawn - the lookup allocates a string.
		[[nodiscard]] const puff_trail_spec* puff_trail_of(std::string_view id) const;
		// The effect's flash block (effects.json `flash`), or nullptr. Read once and held; the lookup allocates.
		[[nodiscard]] const flash_spec* flash_of(std::string_view id) const;
		// Draw ONE frame of a PRELOADED effect scaled uniformly by `scale` and centred on the world point,
		// ignoring the frame's pivot (a puff is a cloud, not an animation path). NEAREST sampled, like every
		// effect texture. tint_override / alpha as draw_frame.
		void draw_frame_scaled(renderer& target, const camera& view, std::string_view id, int frame_index,
		                       double world_x, double world_y, double scale, blend_mode blend,
		                       const std::optional<color>& tint_override = {},
		                       std::uint8_t alpha = opaque_alpha) const;
		// Draw ONE absolute (clamped) frame of a PRELOADED effect. tint_override replaces the effect's own
		// colour-mod; `alpha` fades the whole blit (.claude/design/plans/partial/spells.md 4.79).
		void draw_frame(renderer& target, const camera& view, std::string_view id, int frame_index,
		                double world_x, double world_y, blend_mode blend,
		                const std::optional<color>& tint_override = {}, std::uint8_t alpha = opaque_alpha) const;
		// draw_frame flipped horizontally about the anchor (the pivot mirrors with it): one sheet read both ways.
		void draw_frame_mirrored(renderer& target, const camera& view, std::string_view id, int frame_index,
		                         double world_x, double world_y, blend_mode blend,
		                         const std::optional<color>& tint_override = {},
		                         std::uint8_t alpha = opaque_alpha) const;
		// draw_frame STRETCHED along the frame's own x axis and turned, so its pivot lands on `from` and the point
		// `native_length` px along that axis lands on `to`; the thickness stays native (God's Hand's ray only).
		void draw_frame_stretched(renderer& target, const camera& view, std::string_view id, int frame_index,
		                          double from_x, double from_y, double to_x, double to_y, double native_length,
		                          blend_mode blend, const std::optional<color>& tint_override = {},
		                          std::uint8_t alpha = opaque_alpha) const;
		// Any effect's frame as a ground drop shadow at the ground point + elevation * projection.
		void draw_effect_shadow(std::string_view id, int frame_index, double ground_x, double ground_y,
		                        double elevation, renderer& target, const camera& view,
		                        const shadow_projection& projection) const;

	private:
		// What the bake derived from one sheet. Matches the authoring tool step for step
		// (working/effects/effect_light_authoring.html) - change one, change both.
		struct derived_light
		{
			std::vector<float> frame_level;  // 0..1 per frame, normalised to the sheet's brightest
			color tint = untinted;           // pooled across frames, level-weighted, at full saturation
			double radius_pixels = 0.0;      // the counted pixels' spread, widened by the blur
			// Source height above the ground point, from where the counted pixels sit. Shadow arbitration
			// skips an emitter with no height, so this is what lets an effect light cast.
			double height_pixels = 0.0;
		};

		// One frame's counted pixels, while the bake walks the sheet.
		struct light_frame_stats
		{
			double mass = 0.0;
			double r = 0.0; // weighted colour sums
			double g = 0.0;
			double b = 0.0;
			double spread = 0.0;
			double height = 0.0; // the counted centroid's height above this frame's anchor
		};

		struct effect_def
		{
			std::string sheet;       // hba entry path (sprites/effects/<id>)
			int frame_start = 0;     // first SHEET frame; a shared sheet splits into several defs by range
			int frame_count = 1;     // how many frames from frame_start this effect plays
			double frame_ms = default_frame_ms;
			blend_mode default_blend = blend_mode::additive; // the spell-book may override it per cast
			int frames_per_direction = 0; // >0 = directional sheet (8 facings x this many); 0 = not directional
			// Authored as "shadow", FORCED FALSE at load when a light block is present - a thing that glows is
			// not an obstruction - so every reader of this flag gets the truth.
			bool casts_shadow = false;
			color tint = untinted; // sprite colour MULTIPLY - e.g. a green poison recolour, no re-bake
			std::vector<stage_def> stages; // empty = unstaged (the overwhelming majority)
			// A cast landing where one already plays refreshes it rather than stacking (a fire); off by
			// default because a momentary burst SHOULD stack.
			bool one_per_tile = false;
			effect_light light;
			// Set when the record carries a `puff_trail` block: a status naming it leaves fading puffs.
			std::optional<puff_trail_spec> puff_trail;
			// Set when the record carries a `flash` block: a burst drawn with no sheet (HB-0438).
			std::optional<flash_spec> flash;
		};

		// The GPU texture + frame rects, built lazily on the first spawn of an effect and cached.
		struct loaded_effect
		{
			std::unique_ptr<texture> tex;
			std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
			color tint = untinted; // the def's sprite colour-mod, copied here for the draw
			derived_light light;   // what its own pixels say about the light it throws
			// Sheet-sized greyscale weight map: it shares the sprite's own frame rects and pivots, so it needs
			// no atlas and no second frame table.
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
			bool one_shot = false;                      // true = play the frames ONCE then retire (no loop)
			// Per-frame delay for THIS instance (0 = the def's), so a caller can pace the art to its own
			// duration - a spell charge fitted to its cast time.
			double frame_ms_override = 0.0;
			// Draw under the entities on its tile. Per instance: one sheet can be a burst at the feet (ground)
			// or thrown at a target (air).
			bool ground_level = false;
			effect_handle handle = invalid_effect_handle; // 0 = nobody can stop it
			// travel_to: glide from the spawn point to this one over the one-shot's whole life
			bool travels = false;
			double start_x = 0.0;
			double start_y = 0.0;
			double end_x = 0.0;
			double end_y = 0.0;
		};

		static constexpr std::string_view manifest_path = "data/effects.json";
		// A preview LOOPS for this long so a short burst can be inspected (the spell-book harness spec).
		static constexpr double preview_seconds = 5.0;
		// Bounds on an authored light threshold, which the bake divides by (1 - threshold).
		static constexpr double min_light_threshold = 0.05;
		static constexpr double max_light_threshold = 0.98;
		static constexpr std::size_t alpha_offset = 3;     // the alpha byte within a pixel
		// The blur the RADIUS derivation still assumes - the underlay's reach past the counted core. The
		// lightmap itself is no longer blurred; see light_glow_steps.
		static constexpr int light_blur_passes = 8;
		static constexpr int light_blur_radius = 3;
		// THE GLOW, BUILT AT DRAW TIME: the weight map drawn this many times at growing size, each fainter
		// (user, 2026-07-30), so the light is not clipped to the sprite's bounding box.
		static constexpr int light_glow_steps = 6;
		// The steps' weights 1/(k+1) summed once, in the order the draw used to sum them per call (HB-0884)
		static constexpr double light_glow_weight_total = []
		{
			double total = 0.0;
			for (int step = 0; step < light_glow_steps; ++step)
			{
				total += 1.0 / (step + 1);
			}
			return total;
		}();
		// Extra reach per step in PIXELS on each side, not a fraction of the frame, so a tall sheet does not
		// send its glow up the screen.
		static constexpr float light_glow_spread = 9.0f;
		// Last-ditch cap on additive passes per `spend`, under the authored max_gain bound: a later route into
		// the number costs a wrong look, never unbounded per-frame work.
		static constexpr int max_light_passes = 16;
		// The ground pool under an airborne or lifted effect follows the shared lifted-pool rule (light_source.h).

		// The per-frame delay an instance plays at - the ONE place the override resolves.
		[[nodiscard]] static double instance_frame_ms(const instance& live)
		{
			return live.frame_ms_override > 0.0 ? live.frame_ms_override : live.def->frame_ms;
		}
		// An 8-bit channel from a 0..255 value, rounded and clamped.
		[[nodiscard]] static std::uint8_t to_channel(double value);

		const loaded_effect* ensure_loaded(const std::string& id, const effect_def& def, renderer& target,
		                                   asset_archives& archives);
		// The bake: one authored threshold in; the level curve, colour and reach out, plus `map_out`, the
		// sheet-sized RGBA lightmap.
		static derived_light derive_light(const loaded_sprite& sheet, const effect_light& light,
		                                  std::vector<std::uint8_t>& map_out);

		// The shared blit behind the preview instances and the spell primitive; frame_index is clamped.
		void draw_one(renderer& target, const camera& view, const loaded_effect& art, int frame_index,
		              double world_x, double world_y, blend_mode blend,
		              const std::optional<color>& tint_override = {}, std::uint8_t alpha = opaque_alpha) const;
		// The absolute sheet frame a live instance shows now. The sprite, shadow and light all read it.
		[[nodiscard]] int current_frame(const instance& live) const;

		std::unordered_map<std::string, effect_def> m_defs;
		// texture cache, keyed by effect id; transparent, so a string_view id finds its entry without allocating
		std::unordered_map<std::string, loaded_effect, lang::string_hash, std::equal_to<>> m_art;
		std::vector<std::string> m_ids;
		// effects.json `bindings`: role name -> effect id; roles already reported missing (log once)
		std::unordered_map<std::string, std::string> m_bindings;
		std::unordered_set<std::string> m_missing_bindings;
		std::vector<instance> m_instances;
		// MONOTONIC, never reused: a recycled id would let a late stop() kill whatever took the slot next.
		effect_handle m_next_handle = invalid_effect_handle;
	};

} // namespace hb::client
