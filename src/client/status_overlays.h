#pragma once

#include "renderer.h"           // color
#include "static_electricity.h" // static_spec - a record's "static" block
#include "world_colors.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	class asset_archives;

	// The client's per-status presentation (`data/statuses.json` in `effects.hba`), keyed on
	// status_effects.internal_name; client-side because the server has no column for it (see decisions/status-record.md).

	// Which end of the entity a status's aura sheet hangs at; authored, since the art cannot tell.
	enum class status_aura_anchor
	{
		ground,   // the default: floored on to the entity's tile, drawn under it (ward rings)
		overhead, // pinned to the top of the entity's silhouette, drawn over it (poison's cloud)
		body      // placed as `ground` but drawn OVER the entity - sparks/flames happening TO the body
	};

	// The draw model a record's "blend" names (not a tint_blend blit mode). Directions copy 1999's four
	// mechanisms; the strengths are ours and live in data (see decisions/status-display.md).
	enum class status_tint_model
	{
		alpha,      // a flat colour over the footprint, proportional to alpha (the legacy default)
		additive,   // a flat colour ADDED to the footprint; only ever brightens (legacy)
		replace,    // 1999's frozen: a signed per-channel offset on the entity's own pixels (offset_r/g/b)
		composite,  // 1999's berserk: the art drawn again over itself, additively, scaled per channel
		translucent // 1999's invisibility: a translucent body draw, no colour; the only model that layers
	};

	inline constexpr std::uint8_t opaque_body_alpha = 255; // a body drawn as it always was: no translucency
	inline constexpr float channel_full_scale = 255.0f;     // an 8-bit channel's full strength, as a float

	// statuses.json colour arrays: "overlay" is [r, g, b, a] with alpha required (a silent 255 would flatten
	// the entity to a cutout); "aura_tint" and the light/static colours are [r, g, b]
	inline constexpr std::size_t overlay_channel_count = 4;
	inline constexpr std::size_t aura_tint_channel_count = 3;
	inline constexpr std::size_t channel_r = 0;
	inline constexpr std::size_t channel_g = 1;
	inline constexpr std::size_t channel_b = 2;
	inline constexpr std::size_t channel_a = 3;
	inline constexpr int max_channel_value = 255; // the largest authored channel, checked before narrowing

	// The body layer a record resolves on: the translucent model is the veil, every colour model a
	// treatment competing by priority (spells.md 4.76; see in_game_screen::resolve_status_body).
	enum class status_body_layer
	{
		treatment,
		veil
	};

	// An invisible body's rows shifted sideways by the band wave (in_game_screen::band_sway), pinned at the feet; rides the
	// veil's fade (spells.md 4.80). graphics_settings::invisibility_ripple turns it off.
	struct status_ripple
	{
		float pixels = 0.0f; // peak sideways shift in art px, reached when both waves crest together; 0 = off
		float speed = 1.0f;  // multiple of the band wave's own rate
		float waves = 1.0f;  // wavelengths spanning the body, feet to head; 0 = a single phase (slides, not ripples)

		[[nodiscard]] bool enabled() const
		{
			return pixels > 0.0f;
		}
	};

	// The light a body treatment throws (a record's "light" block): raises the night light ceiling round
	// the body; rides the treatment's fade (in_game_screen::gather_status_lights).
	struct status_light
	{
		bool enabled = false;
		color tint = untinted_color;
		double intensity = 1.0;       // the pool's strength; above 1 is spent as extra passes, so the hue holds
		double radius = 0.0;          // world px, the wide (screen x) axis
		double radius_y = 0.0;        // world px, the tall axis - a body is lit round, not foreshortened
		double lift = 0.0;            // px above the foot the pool is centred on - the body's middle, not its boots
		double flicker = 0.0;         // the +- fraction of intensity it breathes by (flame_noise); 0 = steady
		double flicker_seconds = 0.5; // the breathing's base period
		// "fit_body" (HB-0443): > 0 sizes and centres the pool on the body's own solid-pixel box, this many times
		// its half extents, in place of radius / radius_y / lift - so a small creature is not lit far above itself.
		// 0 = the authored fixed pool.
		double fit_body = 0.0;
	};

	// One status's authored presentation.
	struct status_overlay
	{
		// the draw model, and its colour: a flat colour (alpha/additive), a per-channel multiplier with alpha
		// as intensity (composite), or unused but for alpha (replace, translucent). Alpha 0 = no colour laid on.
		status_tint_model model = status_tint_model::alpha;
		color overlay = world_colors::no_tint;

		// the `replace` model's signed per-channel offset, scaled by overlay.a and the fade: 1999's
		// PutSpriteRGB triple (see decisions/status-display.md)
		int offset_r = 0;
		int offset_g = 0;
		int offset_b = 0;

		// how solid the entity itself is drawn (not the overlay's alpha); rides the same fade
		std::uint8_t body_alpha = opaque_body_alpha;
		status_ripple ripple; // only a `translucent` record may author one (the loader refuses it otherwise)

		// the winner within one layer when several statuses hold at once; ties resolve to server order
		int priority = 0;
		// the colour's bloom on / ebb off, authored with it (user, 2026-09-06); both floor at one frame
		double fade_in_seconds = 0.0;
		double fade_out_seconds = 0.0;

		status_aura_anchor aura_anchor = status_aura_anchor::ground;
		// an effects.json id for a status the server names no sheet for; status_effects.display_id stays
		// authoritative (spells.md 4.53)
		std::string aura_effect;
		// a colour-mod on the aura sheet, so two statuses sharing one sheet still read apart (user, 2026-09-08)
		bool has_aura_tint = false;
		color aura_tint = untinted_color;

		bool casts_shadow = true; // 1999 drops an invisible body's shadow (Game.cpp:8615)
		status_light light;       // enabled only on a record with a body treatment for it to ride

		// static electricity over the body: no priority, no draw_item, drawn after the light layer
		bool has_static = false;
		static_spec static_charge;

		// does this record touch the entity's own pixels at all (colour, offset, translucency, ripple, shadow)
		[[nodiscard]] bool treats_body() const
		{
			return overlay.a != 0 || body_alpha < opaque_body_alpha || ripple.enabled() || offset_r != 0 ||
			       offset_g != 0 || offset_b != 0 || !casts_shadow;
		}

		// the model alone decides the layer
		[[nodiscard]] status_body_layer layer() const
		{
			return model == status_tint_model::translucent ? status_body_layer::veil : status_body_layer::treatment;
		}

		// the replace offsets scaled by overlay.a and `level` (the fade)
		void scaled_offsets(float level, int& out_r, int& out_g, int& out_b) const
		{
			const float scale = level * static_cast<float>(overlay.a) / channel_full_scale;
			out_r = static_cast<int>(std::lround(static_cast<float>(offset_r) * scale));
			out_g = static_cast<int>(std::lround(static_cast<float>(offset_g) * scale));
			out_b = static_cast<int>(std::lround(static_cast<float>(offset_b) * scale));
		}
	};

	// The parsed `data/statuses.json` (inside `effects.hba`): internal_name -> the authored presentation.
	class status_overlays
	{
	public:
		// A missing or malformed file is logged, not fatal: every status then simply draws no overlay.
		bool load(asset_archives& archives);

		// the record for `internal_name`, or nullptr (the common case); string_view lookup allocates nothing
		[[nodiscard]] const status_overlay* find(std::string_view internal_name) const;

		// every key in the file, for the boot audit against the status cache: a key matching no status is
		// silently inert (see decisions/status-display.md). Views borrow the map's strings.
		[[nodiscard]] std::vector<std::string_view> authored_keys() const;

		[[nodiscard]] std::size_t size() const
		{
			return m_overlays.size();
		}

	private:
		// the authored spelling of a parsed model, for a load warning
		[[nodiscard]] static std::string_view spelling_of(status_tint_model model);

		// the `aura_anchor` spellings; anything else is reported rather than taken as the default
		static constexpr std::string_view anchor_ground = "ground";
		static constexpr std::string_view anchor_overhead = "overhead";
		static constexpr std::string_view anchor_body = "body";

		// the `blend` spellings (status_tint_model); an unknown one is reported rather than taken as alpha
		static constexpr std::string_view blend_alpha = "alpha";
		static constexpr std::string_view blend_additive = "additive";
		static constexpr std::string_view blend_replace = "replace";
		static constexpr std::string_view blend_composite = "composite";
		static constexpr std::string_view blend_translucent = "translucent";

		// transparent comparator, so a string_view key looks up without building a std::string
		std::map<std::string, status_overlay, std::less<>> m_overlays;
	};

} // namespace hb::client
