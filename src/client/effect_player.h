#pragma once

#include "renderer.h" // color (an effect's sprite colour-mod)
#include "shadow.h"   // shadow_projection + shadow_darkness (an effect's drop shadow)

#include "shared/game/sprite_sheet.h" // sprite_frame (frame rects the effect sheets carry)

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
// only consumer is the spell-book preview harness; the magic system will drive it later (design/effects.md).
class effect_player
{
public:
	// How the caster wants the effect drawn - the spell-book's Additive/Alpha buttons pick this per cast,
	// overriding the effect's own default.
	// THE LIGHT AN EFFECT EMITS, authored in effects.json, or absent. An effect declares ONE emitter and
	// the world lighting draws it exactly as it draws a lamp - beam and field tiers, the isometric ground
	// ellipse, a claim on nearby casters' shadows. That is the whole re-authoring: no effect-specific draw
	// tier, no atlas, no settings wiring (design/effects.md 11, which retired all of that).
	//
	// This is the AUTHORED-ELLIPSE form. design/effects.md 11a's derived shape - each frame's own bright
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
		// Optional. Omitted = derived, which is the point; this is for art whose own pixels are the wrong
		// colour for the light it should throw.
		std::optional<color> tint;
		double height = 0.0;      // world px the source floats above its ground point (a fireball hangs)
		bool casts_shadow = true; // false for something that should light without re-aiming shadows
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

	// Whether an effect draws a sun-directional drop shadow of its sprite. A property of the effect
	// (effects.json).
	[[nodiscard]] bool casts_shadow(std::string_view id) const;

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
	// Draw a live instance's drop shadow (no-op for a non-shadow effect) under `projection`: the sprite as a
	// dark silhouette on the ground, offset by the effect's elevation so the gap reads as height.
	// Call before draw_world_sprite so the shadow sits under the sprite.
	void draw_world_shadow(std::size_t index, renderer& target, const camera& view,
	                       const shadow_projection& projection) const;
	// The light a live instance emits right now, or false when its effect authors none. The caller pushes
	// it onto the frame's light_controller, so an effect is an emitter like any other rather than a thing
	// that draws its own glow - which is what the whole reset was for.
	// This is the emitter for the GROUND UNDERLAY and for shadow arbitration; the light the effect
	// actually throws is per-pixel, through draw_world_light.
	[[nodiscard]] bool world_sprite_light(std::size_t index, light_emitter& out) const;
	// PER-PIXEL LIGHT: blits the instance's current lightmap frame additively into the light layer, at the
	// sprite's own anchor and pivot, scaled by that frame's derived level and the authored gain. This is
	// the light - a fire column lights up its whole body because its own bright pixels are what light.
	// Call inside begin/end_light_layer. A no-op for an effect with no light.
	void draw_world_light(std::size_t index, renderer& target, const camera& view) const;
	// Whether this instance emits light - and so whether its SPRITE belongs in the post-composite pass
	// instead of the depth-sorted one. A thing that emits light must not be dimmed by the dark it is
	// lighting, and inside the light layer everything is a multiply, so nothing there can exceed the
	// brightness its art was painted at.
	[[nodiscard]] bool world_sprite_emits_light(std::size_t index) const;
	// Same, for a lightmap frame the caller has already resolved (spell_player owns its own instances).
	void draw_light_frame(std::string_view effect_id, const effect_light& resolved, int frame_index,
	                      double world_x, double world_y, renderer& target, const camera& view) const;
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
		bool casts_shadow = false;    // draw a sun-directional drop shadow of the sprite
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
	};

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
	// What share of an effect's light the GROUND POOL carries. The lightmap is the light; this is only the
	// underlay that stops the floor going black under something airborne (design/effects.md 11a).
	static constexpr double effect_pool_underlay_share = 0.35;
	// The height at which an effect counts as fully AIRBORNE and takes the whole underlay. Below it the
	// pool fades out, and at ground level there is none: art lying on the floor lights the floor itself.
	static constexpr double effect_pool_airborne_height = 48.0; // world px, ~1.5 tiles

	// Draw a single frame of a loaded effect at a world position with a blend (the shared blit both the
	// preview instances and the spell primitive route through). frame_index is clamped into the sheet.
	// tint_override replaces the def's sprite colour-mod for this draw (nullopt = the def's own).
	void draw_one(renderer& target, const camera& view, const loaded_effect& art, int frame_index,
	              double world_x, double world_y, blend_mode blend,
	              const std::optional<color>& tint_override = {}) const;

	// The absolute sheet frame a live instance shows right now (its loop position, or the held last frame
	// for a one-shot). Shared by the sprite blit and the shadow blit so they never disagree.
	[[nodiscard]] int current_frame(const instance& live) const;

	std::unordered_map<std::string, effect_def> m_defs;
	std::unordered_map<std::string, loaded_effect> m_art; // texture cache, keyed by effect id
	std::vector<std::string> m_ids;
	std::vector<instance> m_instances;
};

} // namespace hb::client
