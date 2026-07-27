#pragma once

#include "renderer.h" // color (an effect light's tint)
#include "shadow.h"   // shadow_projection + shadow_darkness (an effect's drop shadow)

#include "shared/game/sprite_sheet.h" // sprite_frame (frame rects the effect sheets carry)

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <span>
#include <vector>

namespace hb::client
{

class asset_archives;
class renderer;
class texture;
class camera;

// Data-driven playback of the baked spell/combat effects (effects.hba + data/effects.json). Each effect
// is ONE sheet of frames; the player spawns short-lived instances at a world position, animates them at
// the effect's frame rate, and draws each frame additively (or alpha-over) through the renderer. Today's
// only consumer is the spell-book preview harness; the magic system will drive it later (design/effects.md).
class effect_player
{
public:
	// How the caster wants the effect drawn - the spell-book's Additive/Alpha buttons pick this per cast,
	// overriding the effect's own default.
	enum class blend_mode
	{
		additive, // the 1999 glow look (SDL_BLENDMODE_ADD)
		alpha,    // alpha-over blend (the PNG's alpha channel, softened over the world)
		none      // draw the sheet as-is, no blend change (its raw RGBA / alpha, no modulation)
	};

	// A light an effect emits while it plays: an elliptical ground pool (radii in TILES, reusing the
	// light_emitters vocabulary) plus intensity, tint and flicker. The pool centres on the ground below the
	// effect; the emitter rides at the effect's draw height, so an elevated effect's altitude drives the
	// shadows it throws. A spell may OVERRIDE the tint and intensity per cast (nullopt = the effect's value).
	struct light_spec
	{
		bool enabled = false;
		float radius_x_tiles = 4.0f;
		float radius_y_tiles = 2.0f;
		float intensity = 1.0f; // brightness multiplier (1.0 = the reference lamp look)
		color tint{255, 255, 255, 255};
		float flicker = 0.0f; // fraction of intensity the light wobbles (+/-); 0 = steady
		// when true the emitter (and its pool) ride the CURRENT frame's brightest cluster instead of the
		// fixed ground anchor - the light chases the effect's hotspot and lifts with it. Default: anchored.
		bool follow_brightest_pixel = false;
	};

	// One live light in world space, gathered each frame for the light + shadow passes. emit_(x,y) is the
	// source (the effect's draw point, possibly elevated); ground_y is the ground line below it; altitude is
	// their gap (drives the dynamic shadow's stretch). intensity already folds in the effect's life fade.
	struct live_light
	{
		double emit_x = 0.0;
		double emit_y = 0.0;
		double ground_y = 0.0;
		double altitude = 0.0;
		float radius_x_tiles = 0.0f;
		float radius_y_tiles = 0.0f;
		float intensity = 0.0f;
		color tint{255, 255, 255, 255};
		float flicker = 0.0f;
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

	// Whether an effect draws a sun-directional drop shadow of its sprite (false for a light-emitting effect
	// - it makes light, it does not cast its own shadow). A property of the effect (effects.json).
	[[nodiscard]] bool casts_shadow(std::string_view id) const;
	// The light an effect emits (light_spec::enabled = false when it emits none).
	[[nodiscard]] const light_spec& light_of(std::string_view id) const;

	// Append every live preview instance's light to `out` (nothing for effects that emit none). The screen
	// gathers these plus the spell projectiles' lights into the one light + shadow pass.
	void collect_lights(std::vector<live_light>& out) const;

	// The effect ids in the manifest, sorted - the spell-book's list (ids are the descriptive names).
	[[nodiscard]] const std::vector<std::string>& ids() const { return m_ids; }

	// Start playing effect `id` centred on world pixel (world_x, world_y). override_blend FORCES a blend for
	// this cast (the spell-book Additive/Alpha buttons); nullopt uses the effect's own default_blend from
	// effects.json (the eventual source of truth). No-op for an unknown id. Loads the sheet on first use.
	void spawn(std::string_view id, double world_x, double world_y, std::optional<blend_mode> override_blend,
	           renderer& target, asset_archives& archives);

	// Play an effect ONCE (through its frames, then retire) at a world position, using its own default blend -
	// for a gameplay one-shot like the level-up burst, as opposed to the spell-book's looping preview.
	void spawn_once(std::string_view id, double world_x, double world_y, renderer& target,
	                asset_archives& archives);

	// Advance every live instance; retire ones that reach the preview cap.
	void update(double step_seconds);

	// World-layering seam: each live instance is a world drawable the in-game screen interleaves into its
	// depth-sorted world pass (so an effect is occluded by nearer objects and draws over farther ones)
	// instead of drawing as a flat overlay. `world_sprite_count` is the live instance count; `anchor` gives
	// an instance's world point (for the depth key); `draw_world_sprite` draws that one instance.
	[[nodiscard]] std::size_t world_sprite_count() const { return m_instances.size(); }
	void world_sprite_anchor(std::size_t index, double& world_x, double& world_y) const;
	void draw_world_sprite(std::size_t index, renderer& target, const camera& view) const;
	// Draw a live instance's drop shadow (no-op for a non-shadow or light effect) under `projection`: the
	// sprite as a dark silhouette on the ground, offset by the effect's elevation so the gap reads as height.
	// Call before draw_world_sprite so the shadow sits under the sprite.
	void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
	                       const shadow_projection& projection) const;

	// Draw ANY effect's frame as a ground drop shadow (the primitive spell projectiles/impacts share): the
	// sprite silhouette in black at `shadow_darkness`, at the ground point + elevation * projection. No-op if
	// the effect is not preloaded, does not cast a shadow, or emits light.
	void draw_effect_shadow(std::string_view id, int frame_index, double ground_x, double ground_y,
	                        double elevation, renderer& target, const camera& view,
	                        const shadow_projection& projection) const;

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
	// The anchor->bright-core offset (view px) for a follow_brightest_pixel light on `frame_index` of a
	// PRELOADED effect - where the light rides relative to the effect's world anchor, tracking that frame's
	// brightest cluster. False (dx/dy untouched) when the effect isn't loaded or its light does not follow.
	// A spell reads this so its impact light chases the hotspot exactly like a standalone preview does.
	[[nodiscard]] bool light_follow_offset(std::string_view id, int frame_index, double& dx, double& dy) const;
	// Half the widest frame of a PRELOADED effect (its "sprite radius"), in view px - the yardstick a
	// spell emitter's scatter is a fraction of, so a spread scales with the effect's own size. 0 when the
	// effect is not loaded (the caller then applies no scatter).
	[[nodiscard]] double sprite_radius(std::string_view id) const;
	// Draw ONE absolute frame of a PRELOADED effect at a world position with a blend - the primitive a
	// spell builds projectiles/impacts from. Silent no-op if the effect isn't loaded. frame_index is
	// absolute into the sheet (a directional effect picks dir * frames_per_direction + step); it is clamped
	// into range. tint_override replaces the effect's own sprite colour-mod (a spell layer's per-spell
	// tint over a shared effect; nullopt = the effect's own).
	void draw_frame(renderer& target, const camera& view, std::string_view id, int frame_index,
	                double world_x, double world_y, blend_mode blend,
	                const std::optional<color>& tint_override = {}) const;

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
		bool casts_shadow = false;    // draw a sun-directional drop shadow of the sprite (light effects don't)
		color tint{255, 255, 255, 255}; // sprite colour MULTIPLY (white = unchanged) - e.g. a green poison recolour
		                                // of a shared sheet, no re-bake; applied at draw as a texture colour-mod
		light_spec light;             // the light it emits (light.enabled = false -> none)
		std::vector<stage_def> stages; // empty = unstaged (the overwhelming majority)
		// Only ONE of this effect may burn on a tile: a cast landing where one already plays refreshes
		// it rather than stacking a second. For a sustained ground effect (a fire) two on one tile is
		// physically one fire, and stacking doubles the light as well as the sprite. Off by default,
		// because a momentary burst SHOULD stack - two explosions on a tile read as two hits.
		bool one_per_tile = false;
	};

	// Anchor-relative draw offset (view px) of a frame's bright core, precomputed for a
	// follow_brightest_pixel light so the per-frame render lookup is a plain index.
	struct frame_offset
	{
		double x = 0.0;
		double y = 0.0;
	};

	// The GPU texture + frame rects, built lazily on the first spawn of an effect and cached.
	struct loaded_effect
	{
		std::unique_ptr<texture> tex;
		std::vector<hb::shared::sprite_sheet::sprite_frame> frames;
		std::vector<frame_offset> brightest_offsets; // per sheet frame; empty unless the light follows the core
		color tint{255, 255, 255, 255};              // the def's sprite colour-mod, copied here for the draw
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
	};

	const loaded_effect* ensure_loaded(const std::string& id, const effect_def& def, renderer& target,
	                                   asset_archives& archives);

	// Draw a single frame of a loaded effect at a world position with a blend (the shared blit both the
	// preview instances and the spell primitive route through). frame_index is clamped into the sheet.
	// tint_override replaces the def's sprite colour-mod for this draw (nullopt = the def's own).
	void draw_one(renderer& target, const camera& view, const loaded_effect& art, int frame_index,
	              double world_x, double world_y, blend_mode blend,
	              const std::optional<color>& tint_override = {}) const;

	// The absolute sheet frame a live instance shows right now (its loop position, or the held last frame
	// for a one-shot). Shared by the sprite blit and the follow-the-core light so they never disagree.
	[[nodiscard]] int current_frame(const instance& live) const;

	std::unordered_map<std::string, effect_def> m_defs;
	std::unordered_map<std::string, loaded_effect> m_art; // texture cache, keyed by effect id
	std::vector<std::string> m_ids;
	std::vector<instance> m_instances;
};

} // namespace hb::client
