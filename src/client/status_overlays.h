#pragma once

#include "renderer.h"           // color
#include "static_electricity.h" // static_spec - a record's "static" block

#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// THE CLIENT'S PER-STATUS PRESENTATION RECORD - `data/statuses.json` inside `effects.hba`
	// (.claude/design/plans/spells.md 4.43 aura, 4.47 tint). Carries two facts the server has no
	// column for: the BODY TREATMENT (chilled turns cold, poisoned green, etc - status_tint_model,
	// five models because 1999 itself used four and one flattened model matched none of them) and
	// the AURA'S ANCHOR (status_aura_anchor: whether display_id's sheet hangs at the feet or the
	// head - presentation, not gameplay). Also carries two additions that are neither: a LIGHT a
	// treatment throws (status_light) and STATIC ELECTRICITY over the body (static_spec).
	//
	// DELIBERATELY CLIENT-SIDE: migration 0065 declined a tint column as presentation-only, and
	// display_id already means the aura sheet and cannot double as this. Keyed on
	// status_effects.internal_name, the same key the client's localization strings already use.

	// WHICH END OF THE ENTITY a status's aura sheet hangs at. Cannot be derived from the art itself
	// (two auras' ink ranges can nest with no geometric tell apart - only the MEANING differs), so it
	// is authored per record rather than measured.
	enum class status_aura_anchor
	{
		ground,   // the default: floored on to the entity's tile, drawn under it (ward rings)
		overhead, // pinned to the top of the entity's silhouette, drawn over it (poison's cloud)
		body      // placed as `ground` but drawn OVER the entity - sparks/flames happening TO the body
	};

	// HOW A STATUS IS DRAWN ON TO THE ENTITY - the "blend" field of a statuses.json record. Distinct
	// from `tint_blend` (a renderer BLIT MODE): this is the DRAW MODEL the entity path builds out of
	// those blits. 1999 used four separate mechanisms for this (working/reference/original/Client/
	// Game.cpp :8622, :9669, :8615, :42148), and a first pass that flattened them onto one model
	// matched none of them - see RATIONALE TO FILE for the four call sites and the magnitude tuning
	// note (user, 2026-09-08). Every record's channel DIRECTIONS copy 1999; the STRENGTHS are ours
	// and live in data, because they are exactly the dial that gets retuned after seeing it in motion.
	enum class status_tint_model
	{
		// A flat colour over the entity's footprint, proportional to alpha. Legacy default - a record
		// authored before the other four existed keeps the pixels it had.
		alpha,
		// A flat colour ADDED to the footprint; only ever brightens, leaving the art's own contrast
		// shifted rather than painted over. Legacy.
		additive,
		// 1999's FROZEN: a signed per-channel offset on the entity's own pixels, no colour laid on at
		// all (offset_r/g/b below). Clamps at both ends, which is the model's artefact - flattening
		// shadows while midtones shift, the right look for something being taken away.
		replace,
		// 1999's BERSERK: the entity's own art drawn a second time over itself, additively, scaled per
		// channel - amplifies the art's own contrast rather than painting over it (the "holographic"
		// look). Guards itself: pushed too far it saturates back into a silhouette.
		composite,
		// 1999's INVISIBILITY: no colour at all - a translucent body draw, nothing else. The only model
		// that LAYERS with another (spells.md 4.76 - see status_body_layer below), because it touches no
		// colour channel to fight a treatment over.
		translucent
	};
	// A body drawn exactly as it always was: the default, meaning "this record adds no translucency".
	inline constexpr std::uint8_t opaque_body_alpha = 255;

	// WHICH LAYER OF THE BODY a record resolves on. Exactly two, because exactly one status model
	// (translucent) blends with another (spells.md 4.76, user: "Invisibility is the only status that
	// blends other status visuals"); every colour model competes for the other layer by `priority`,
	// one winner, because several treatments over one another read as none of them. The MODEL decides
	// the layer, never the status name (a name-keyed table is the exact fault the status key audit
	// exists to catch). See in_game_screen::resolve_status_body for how the two layers combine.
	enum class status_body_layer
	{
		treatment,
		veil
	};

	// THE RIPPLE - an invisible body's rows shifted sideways by the tree sway's own wave function
	// (spells.md 4.80), replacing an alpha shimmer that read as the body fading in and out however it
	// was tuned (user: "Invisibility should be a steady fade... the on/off switch turns the ripple
	// on/off"). Reuses in_game_screen.cpp's band_sway_offset shape but pinned at the feet rather than
	// a trunk, so the phase travels foot-to-head instead of bending as one crown. Rides the veil's
	// fade, so it grows in only as the body dissolves; the Graphics toggle
	// (graphics_settings::invisibility_ripple) turns it off without touching translucency.
	struct status_ripple
	{
		float pixels = 0.0f; // peak sideways shift in art px, reached when both waves crest together; 0 = off
		float speed = 1.0f;  // multiple of the tree sway's own wave rate (1 = the trees' pace)
		float waves = 1.0f;  // wavelengths spanning the body, feet to head; 0 = a single phase (slides, not ripples)

		[[nodiscard]] bool enabled() const
		{
			return pixels > 0.0f;
		}
	};

	// THE LIGHT A BODY TREATMENT THROWS - a record's "light" block (user, 2026-09-10: the world light
	// layer multiplies the finished frame, so at night no glow strength can push a pixel past what the
	// light over it allows; a light raises that ceiling locally instead). An emitter like any other
	// (light_controller.h), declared per frame per treated body by in_game_screen::gather_status_lights,
	// riding the treatment's fade and belonging to whichever record wins ITS layer - the veil does not
	// dim it, since the pool lights the ground round the body rather than the body itself.
	struct status_light
	{
		bool enabled = false;
		color tint{255, 255, 255, 255};
		double intensity = 1.0;       // the pool's strength; above 1 is spent as extra passes, so the hue holds
		double radius = 0.0;          // world px, the wide (screen x) axis
		double radius_y = 0.0;        // world px, the tall axis - a body is lit round, not foreshortened
		double lift = 0.0;            // px above the foot the pool is centred on - the body's middle, not its boots
		double flicker = 0.0;         // the +- fraction of intensity it breathes by (flame_noise); 0 = steady
		double flicker_seconds = 0.5; // the breathing's base period
	};

	// One status's authored presentation.
	struct status_overlay
	{
		// WHICH OF THE FIVE DRAW MODELS this record uses - see status_tint_model.
		status_tint_model model = status_tint_model::alpha;
		// THE COLOUR CHANNELS; meaning depends on `model`. alpha/additive: a flat colour, alpha is
		// strength. composite: a per-channel MULTIPLIER on the entity's own texels (255 = x1.0), alpha
		// is the added pass's intensity - author the triple peaking at 255 so alpha alone means
		// strength. replace: unused except alpha, the strength offset_r/g/b are scaled by.
		// translucent: unused, by design. Alpha 0 = no colour laid on, which the draw path already
		// reads as "no overlay" for a record that authors only an aura anchor.
		color overlay{0, 0, 0, 0};
		// THE SIGNED PER-CHANNEL OFFSET the `replace` model applies, scaled by `overlay.a` and the fade
		// level - 1999's PutSpriteRGB argument triple. Frozen's own numbers, worked out from the
		// original's table (Game.cpp:711-724): red pulled down hard, green a little, blue nudged up -
		// see RATIONALE TO FILE. Applied through the footprint (one additive pass, one subtractive) so
		// it reproduces src + offset with the same clamping without re-drawing the layers.
		int offset_r = 0;
		int offset_g = 0;
		int offset_b = 0;
		// HOW SOLID THE ENTITY ITSELF IS DRAWN while this status holds; 255 = untouched (every status
		// authored before this existed). NOT the overlay's alpha - that is how strongly a colour lays
		// on, this is how much of the entity is there to lay it on (Invisibility wants both, at once,
		// which is why they are two numbers). Ramps with the same fade `level` the colour rides.
		std::uint8_t body_alpha = opaque_body_alpha;
		// THE RIPPLE - see status_ripple. Only a `translucent` record may author one (the loader refuses
		// it on any other model); replaced the body_alpha shimmer as of spells.md 4.80.
		status_ripple ripple;
		// WHICH RECORD WINS when several statuses overlay one entity at once, WITHIN ONE LAYER
		// (status_body_layer) - not blended, since N flat colours averaged read as none of them. The
		// veil never competes with a treatment (structural, not priority). Ties resolve to server
		// order. A field rather than file order, so an insertion cannot silently re-rank the catalogue.
		int priority = 0;
		// HOW LONG THE COLOUR TAKES TO BLOOM ON / EBB OFF (user, 2026-09-06: tints should fade, not snap
		// instantly). Authored with the colour rather than in code, since the right fade is part of the
		// LOOK. Both floor at one frame - "no fade" is not expressible and does not need to be.
		double fade_in_seconds = 0.0;
		double fade_out_seconds = 0.0;
		// WHERE THIS STATUS'S AURA HANGS - see status_aura_anchor. Ground by default, so a status
		// authored before this field existed keeps the ring-at-the-feet placement it already had.
		status_aura_anchor aura_anchor = status_aura_anchor::ground;
		// WHICH SHEET THE AURA IS, for a status the server names none for (an effects.json id, empty for
		// every status whose sheet arrives on the wire). status_effects.display_id REMAINS
		// AUTHORITATIVE - read only when that column is empty. Exists because SQL deliberately left
		// display_id '' on several holds/burns rather than borrow a ward's ring and imply protection
		// (spells.md 4.53: "whether anything authored can serve is a client question"). An effects.json
		// id, not a sheet path, so an additive alias on an existing sheet needs no new art.
		std::string aura_effect;
		// A PER-CHANNEL COLOUR-MOD ON THE AURA SHEET, for two statuses that correctly SHARE one sheet
		// and must still read apart (user, 2026-09-08: Absolute Magic Protection tints Magic
		// Protection's aura blue-ish rather than re-baking a second sheet). Uses
		// effect_player::draw_frame's existing tint_override. NOT the same as `overlay`, which treats
		// the entity's own pixels rather than the ring at its feet.
		bool has_aura_tint = false;
		color aura_tint{255, 255, 255, 255};
		// DOES THE ENTITY STILL CAST ITS PROJECTED SHADOW while this status holds? 1999 skips the
		// shadow for an invisible body (Game.cpp:8615) - a half-dissolved body with a crisp black shadow
		// reads as a rendering fault. Authored rather than implied by `model`, so a future record can
		// diverge either way.
		bool casts_shadow = true;
		// THE LIGHT THIS TREATMENT THROWS - see status_light. Disabled on every record but berserk's;
		// the loader refuses one on a record with no body treatment (it would have no fade to ride).
		status_light light;
		// STATIC ELECTRICITY OVER THE BODY - see static_electricity.h. Neither a body treatment nor an
		// aura: does not compete on priority, takes no draw_item, and draws after the light layer so it
		// reads by day and by night without a light of its own.
		bool has_static = false;
		static_spec static_charge;

		// DOES THIS RECORD TOUCH THE ENTITY'S OWN PIXELS AT ALL? One predicate for the five ways it
		// could (colour, offset, translucency, ripple, shadow) rather than five tests spelled out at
		// every call site, since a site checking only colour would drop every `replace` and
		// `translucent` record.
		[[nodiscard]] bool treats_body() const
		{
			return overlay.a != 0 || body_alpha < opaque_body_alpha || ripple.enabled() || offset_r != 0 ||
			       offset_g != 0 || offset_b != 0 || !casts_shadow;
		}

		// WHICH LAYER THIS RECORD RESOLVES ON - see status_body_layer. The model alone decides it.
		[[nodiscard]] status_body_layer layer() const
		{
			return model == status_tint_model::translucent ? status_body_layer::veil : status_body_layer::treatment;
		}

		// THE replace OFFSETS AT A GIVEN STRENGTH - the authored triple scaled by overlay.a and by
		// `level` (the fade), kept beside the numbers it means so the three channels cannot drift apart.
		void scaled_offsets(float level, int& out_r, int& out_g, int& out_b) const
		{
			const float scale = level * static_cast<float>(overlay.a) / 255.0f;
			out_r = static_cast<int>(std::lround(static_cast<float>(offset_r) * scale));
			out_g = static_cast<int>(std::lround(static_cast<float>(offset_g) * scale));
			out_b = static_cast<int>(std::lround(static_cast<float>(offset_b) * scale));
		}
	};

	// The parsed `data/statuses.json` (inside `effects.hba`): internal_name -> the authored presentation.
	class status_overlays
	{
	public:
		// Reads the manifest out of the mounted archives. A missing or malformed file is NOT fatal - every
		// status simply draws no overlay, exactly as before this existed - but it is logged, because a
		// catalogue that silently empties is a feature that looks unbuilt.
		bool load(asset_archives& archives);

		// The record authored for `internal_name`, or nullptr when that status has none (the common case).
		// Takes a string_view and looks up transparently, so the per-frame draw path allocates nothing.
		[[nodiscard]] const status_overlay* find(std::string_view internal_name) const;

		// EVERY KEY IN THE FILE, for the boot-time audit that checks each one against the status cache - a
		// record whose key matches no status is SILENTLY INERT and `find` can never catch it, only an
		// enumeration can (this has shipped a bug once already - see RATIONALE TO FILE). Views borrow the
		// map's own strings, valid for the object's whole run; the audit reads them once and drops them.
		[[nodiscard]] std::vector<std::string_view> authored_keys() const;

		[[nodiscard]] std::size_t size() const
		{
			return m_overlays.size();
		}

	private:
		// std::map with a transparent comparator, not unordered_map: the catalogue is a handful of entries,
		// and this is what lets a std::string_view key reach it without building a std::string per lookup.
		std::map<std::string, status_overlay, std::less<>> m_overlays;
	};

} // namespace hb::client
