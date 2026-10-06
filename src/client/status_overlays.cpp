#include "status_overlays.h"

#include "asset_archives.h"
#include "client_config.h"
#include "light_emitters.h" // flame_flicker_max - a status light breathes within the lamps' own ceiling
#include "tuning_json.h"    // read_ranged, read_rgb, read_static_spec - shared with critical_static.json

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	namespace units = hb::shared::units;

	namespace
	{
		// every warning this file logs opens with this, the shared readers' included
		constexpr std::string_view statuses_source = "statuses";

		[[nodiscard]] std::uint8_t channel_of(const nlohmann::json& array, std::size_t index)
		{
			return array[index].get<std::uint8_t>();
		}

		// The "light" block: `tint` and `radius` are required. Disabled when unusable or when it lights nothing.
		[[nodiscard]] status_light read_light(const nlohmann::json& block, std::string_view name)
		{
			// the "light" block's ranges
			constexpr double max_light_intensity = 4.0; // spent as whole additive passes, so this bounds the draw cost
			constexpr double min_light_radius = 4.0;
			constexpr double max_light_radius = 480.0; // six times a player's height - past this it is a street lamp
			constexpr double max_light_lift = 240.0;
			constexpr double min_light_flicker_ms = 100.0;
			constexpr double max_light_flicker_ms = 10000.0;

			const tuning_origin origin{statuses_source, name, "light"};
			status_light light;
			if (!block.is_object() || block.find("tint") == block.end() || block.find("radius") == block.end())
			{
				log::warning("statuses: '{}' authors a light without both a tint and a radius - ignored", name);
				return light;
			}
			read_rgb(block, "tint", light.tint, origin);
			read_ranged(block, "intensity", 0.0, max_light_intensity, light.intensity, origin);
			read_ranged(block, "radius", min_light_radius, max_light_radius, light.radius, origin);
			// round by default: a body stands up out of the floor, so a squashed pool would leave the head dark
			light.radius_y = light.radius;
			read_ranged(block, "radius_y", min_light_radius, max_light_radius, light.radius_y, origin);
			read_ranged(block, "lift", -max_light_lift, max_light_lift, light.lift, origin);
			read_ranged(block, "flicker", 0.0, static_cast<double>(light_emitters::flame_flicker_max), light.flicker,
			            origin);
			double flicker_ms = light.flicker_seconds * units::milliseconds_per_second;
			read_ranged(block, "flicker_ms", min_light_flicker_ms, max_light_flicker_ms, flicker_ms, origin);
			light.flicker_seconds = flicker_ms / units::milliseconds_per_second;
			light.enabled = light.intensity > 0.0 && light.radius >= min_light_radius;
			return light;
		}

		// The "ripple" block: `pixels` is required. An unusable block leaves the ripple disabled.
		[[nodiscard]] status_ripple read_ripple(const nlohmann::json& block, std::string_view name)
		{
			// the "ripple" block's ranges: under half a pixel no band ever shifts; past a fifth of a body the rows tear
			constexpr float min_ripple_pixels = 0.5f;
			constexpr float max_ripple_pixels = 8.0f;
			constexpr float min_ripple_speed = 0.1f;
			constexpr float max_ripple_speed = 10.0f;
			constexpr float max_ripple_waves = 4.0f;

			const tuning_origin origin{statuses_source, name, "ripple"};
			status_ripple ripple;
			if (!block.is_object() || block.find("pixels") == block.end())
			{
				log::warning("statuses: '{}' authors a ripple without a 'pixels' reach - ignored", name);
				return ripple;
			}
			read_ranged(block, "pixels", min_ripple_pixels, max_ripple_pixels, ripple.pixels, origin);
			read_ranged(block, "speed", min_ripple_speed, max_ripple_speed, ripple.speed, origin);
			read_ranged(block, "waves", 0.0f, max_ripple_waves, ripple.waves, origin);
			return ripple;
		}

	} // namespace

	// the authored spelling of a parsed anchor, for the load log
	std::string_view status_overlays::spelling_of(status_aura_anchor anchor)
	{
		switch (anchor)
		{
		case status_aura_anchor::overhead:
			return anchor_overhead;
		case status_aura_anchor::body:
			return anchor_body;
		case status_aura_anchor::ground:
			break;
		}
		return anchor_ground;
	}

	// the authored spelling of a parsed model, for the load log
	std::string_view status_overlays::spelling_of(status_tint_model model)
	{
		switch (model)
		{
		case status_tint_model::additive:
			return blend_additive;
		case status_tint_model::replace:
			return blend_replace;
		case status_tint_model::composite:
			return blend_composite;
		case status_tint_model::translucent:
			return blend_translucent;
		case status_tint_model::alpha:
			break;
		}
		return blend_alpha;
	}

	// the whole parsed record on one line; each optional part prints only when authored, so one lost to a
	// typo or a range warning is visibly missing at boot
	void status_overlays::log_record(std::string_view name, const status_overlay& entry)
	{
		const std::string tint_text =
			entry.has_aura_tint ? std::format(" tint({},{},{})", entry.aura_tint.r, entry.aura_tint.g,
			                                  entry.aura_tint.b)
			                    : std::string{};
		const std::string ripple_text =
			entry.ripple.enabled()
				? std::format(" ripple {:.2f} px x{:.2f} over {:.2f} wave(s)", entry.ripple.pixels,
			                  entry.ripple.speed, entry.ripple.waves)
				: std::string{};
		const std::string aura_effect_text =
			entry.aura_effect.empty() ? std::string{} : std::format(" sheet '{}'", entry.aura_effect);
		const std::string light_text =
			entry.light.enabled
				? std::format(" light({},{},{}) x{:.2f} r{:.0f}/{:.0f} lift {:.0f} flicker {:.2f} @ {:.0f} ms",
			                  entry.light.tint.r, entry.light.tint.g, entry.light.tint.b, entry.light.intensity,
			                  entry.light.radius, entry.light.radius_y, entry.light.lift, entry.light.flicker,
			                  entry.light.flicker_seconds * units::milliseconds_per_second)
				: std::string{};
		const std::string static_text =
			entry.has_static
				? std::format(" static {} arcs forks {}/{} reach {:.2f} a{} @ {:.0f} ms", entry.static_charge.arcs,
			                  entry.static_charge.branches, entry.static_charge.twigs, entry.static_charge.reach,
			                  entry.static_charge.intensity,
			                  entry.static_charge.flicker_seconds * units::milliseconds_per_second)
				: std::string{};
		log::debug("status '{}': {} rgba({},{},{},{}) offset({},{},{}) body_alpha {} shadow {} "
		           "priority {} fade {:.0f}/{:.0f} ms, aura {}{}{}{}{}{}",
		           name, spelling_of(entry.model), entry.overlay.r, entry.overlay.g, entry.overlay.b,
		           entry.overlay.a, entry.offset_r, entry.offset_g, entry.offset_b, entry.body_alpha,
		           entry.casts_shadow, entry.priority, entry.fade_in_seconds * units::milliseconds_per_second,
		           entry.fade_out_seconds * units::milliseconds_per_second, spelling_of(entry.aura_anchor),
		           aura_effect_text, tint_text, ripple_text, light_text, static_text);
	}

	bool status_overlays::load(asset_archives& archives)
	{
		constexpr std::string_view manifest_path = "data/statuses.json";
		// a `replace` record's signed per-channel offset, authored as [dr, dg, db] in 0-255 steps
		constexpr std::size_t offset_channel_count = 3;
		constexpr int min_channel_offset = -255;
		constexpr int max_channel_offset = 255;
		// out of range is a typo worth reporting, never clamped in silence
		constexpr int min_body_alpha = 0;
		constexpr int max_body_alpha = 255;
		// the alpha shimmer's keys, retired by spells.md 4.80; named at boot so an author is not left expecting a pulse
		constexpr std::array<std::string_view, 3> retired_shimmer_keys = {"shimmer_alpha", "shimmer_ms", "shimmer_beat"};
		// fade defaults: the ramp out is longer, so an ending status does not draw the eye back to it
		constexpr double default_fade_in_ms = 220.0;
		constexpr double default_fade_out_ms = 380.0;
		constexpr double min_fade_ms = 16.0; // one frame at 60 fps; the ramp rate is 1 / duration

		m_overlays.clear();
		const std::vector<std::uint8_t> bytes = archives.read_data(manifest_path);
		if (bytes.empty())
		{
			log::warning("statuses: {} not found (no status draws a body overlay)", manifest_path);
			return false;
		}
		nlohmann::json doc;
		try
		{
			// ignore_comments, matching effects.json and spells.json: the catalogue is hand-authored
			doc = client_config::parse_with_comments(bytes);
		}
		catch (const nlohmann::json::exception& error)
		{
			log::error("statuses: cannot parse {}: {}", manifest_path, error.what());
			return false;
		}

		for (const nlohmann::json& record : doc.value("statuses", nlohmann::json::array()))
		{
			// status_effects.internal_name - the same string the loc keys are built from
			const std::string name = record.value("status", std::string{});
			if (name.empty())
			{
				log::warning("statuses: a record carries no 'status' name - skipped");
				continue;
			}
			status_overlay entry;
			// optional (a record may author only an aura), but a half-written colour is a typo
			const auto found = record.find("overlay");
			if (found != record.end())
			{
				if (!found->is_array() || found->size() < overlay_channel_count)
				{
					log::warning("statuses: '{}' authors a malformed overlay (want [r,g,b,a]) - skipped", name);
					continue;
				}
				entry.overlay = color{channel_of(*found, channel_r), channel_of(*found, channel_g),
				                      channel_of(*found, channel_b), channel_of(*found, channel_a)};
			}
			const std::string blend = record.value("blend", std::string{blend_alpha});
			if (blend == blend_additive)
			{
				entry.model = status_tint_model::additive;
			}
			else if (blend == blend_replace)
			{
				entry.model = status_tint_model::replace;
			}
			else if (blend == blend_composite)
			{
				entry.model = status_tint_model::composite;
			}
			else if (blend == blend_translucent)
			{
				entry.model = status_tint_model::translucent;
			}
			else if (blend != blend_alpha)
			{
				log::warning("statuses: '{}' names an unknown blend '{}' - kept at '{}'", name, blend,
				             blend_alpha);
			}
			// the `replace` offset; inert (not an error) under another model, so a written tuning is kept
			const auto offsets = record.find("offset");
			if (offsets != record.end())
			{
				if (!offsets->is_array() || offsets->size() < offset_channel_count)
				{
					log::warning("statuses: '{}' authors a malformed offset (want [dr,dg,db]) - skipped", name);
					continue;
				}
				const std::array<int, offset_channel_count> channels{(*offsets)[channel_r].get<int>(),
				                                                     (*offsets)[channel_g].get<int>(),
				                                                     (*offsets)[channel_b].get<int>()};
				bool in_range = true;
				for (const int channel : channels)
				{
					if (channel < min_channel_offset || channel > max_channel_offset)
					{
						// reported and dropped, never clamped: the clamp would hide the typo
						log::warning("statuses: '{}' authors offset channel {} outside {}..{} - offset dropped",
						             name, channel, min_channel_offset, max_channel_offset);
						in_range = false;
						break;
					}
				}
				if (in_range)
				{
					entry.offset_r = channels[channel_r];
					entry.offset_g = channels[channel_g];
					entry.offset_b = channels[channel_b];
				}
			}
			entry.casts_shadow = record.value("casts_shadow", true);
			// out of range is reported and dropped back to opaque, never clamped
			const int authored_body_alpha = record.value("body_alpha", static_cast<int>(opaque_body_alpha));
			if (authored_body_alpha < min_body_alpha || authored_body_alpha > max_body_alpha)
			{
				log::warning("statuses: '{}' authors body_alpha {} outside {}-{} - kept opaque", name,
				             authored_body_alpha, min_body_alpha, max_body_alpha);
			}
			else
			{
				entry.body_alpha = static_cast<std::uint8_t>(authored_body_alpha);
			}
			// only the veil ripples: two ripples composed on one body is a decision nobody has taken
			if (const auto ripple_found = record.find("ripple"); ripple_found != record.end())
			{
				entry.ripple = read_ripple(*ripple_found, name);
				if (entry.ripple.enabled() && entry.model != status_tint_model::translucent)
				{
					log::warning("statuses: '{}' authors a ripple on a '{}' record - only a '{}' veil ripples, ignored",
					             name, spelling_of(entry.model), blend_translucent);
					entry.ripple = status_ripple{};
				}
			}
			for (const std::string_view retired : retired_shimmer_keys)
			{
				if (record.find(retired) != record.end())
				{
					log::warning("statuses: '{}' authors '{}', retired with the alpha shimmer (spells.md 4.80) - ignored",
					             name, retired);
				}
			}
			const std::string anchor = record.value("aura_anchor", std::string{anchor_ground});
			if (anchor == anchor_overhead)
			{
				entry.aura_anchor = status_aura_anchor::overhead;
			}
			else if (anchor == anchor_body)
			{
				entry.aura_anchor = status_aura_anchor::body;
			}
			else if (anchor != anchor_ground)
			{
				log::warning("statuses: '{}' names an unknown aura_anchor '{}' - kept at '{}'", name, anchor,
				             anchor_ground);
			}
			// not validated here (no effect catalogue at boot); the draw path warns once for an unknown id
			entry.aura_effect = record.value("aura_effect", std::string{});
			const auto tint_found = record.find("aura_tint");
			if (tint_found != record.end())
			{
				if (!tint_found->is_array() || tint_found->size() < aura_tint_channel_count)
				{
					log::warning("statuses: '{}' authors a malformed aura_tint (want [r,g,b]) - ignored", name);
				}
				else
				{
					entry.has_aura_tint = true;
					entry.aura_tint = color{channel_of(*tint_found, channel_r), channel_of(*tint_found, channel_g),
					                        channel_of(*tint_found, channel_b),
					                        static_cast<std::uint8_t>(max_channel_value)};
				}
			}
			if (const auto light_found = record.find("light"); light_found != record.end())
			{
				entry.light = read_light(*light_found, name);
				// a light rides the body treatment's fade, so without a treatment it would never shine
				if (entry.light.enabled && !entry.treats_body())
				{
					log::warning("statuses: '{}' authors a light but no body treatment for it to ride - ignored",
					             name);
					entry.light.enabled = false;
				}
			}
			if (const auto static_found = record.find("static"); static_found != record.end())
			{
				const tuning_origin origin{statuses_source, name, "static"};
				entry.has_static = read_static_spec(*static_found, origin, entry.static_charge);
			}
			// a record authoring nothing is always a mistake; an aura tint, an aura sheet or static each counts
			if (!entry.treats_body() && !entry.has_aura_tint && entry.aura_effect.empty() &&
			    entry.aura_anchor == status_aura_anchor::ground && !entry.has_static)
			{
				log::warning("statuses: '{}' authors no body treatment and no aura anchor - skipped", name);
				continue;
			}
			entry.priority = record.value("priority", 0);
			entry.fade_in_seconds =
				std::max(min_fade_ms, record.value("fade_in_ms", default_fade_in_ms)) / units::milliseconds_per_second;
			entry.fade_out_seconds =
				std::max(min_fade_ms, record.value("fade_out_ms", default_fade_out_ms)) / units::milliseconds_per_second;
			m_overlays.insert_or_assign(name, entry);
			log_record(name, entry);
		}
		log::info("statuses: loaded {} status presentation record(s)", m_overlays.size());
		return true;
	}

	const status_overlay* status_overlays::find(std::string_view internal_name) const
	{
		const auto found = m_overlays.find(internal_name);
		return found != m_overlays.end() ? &found->second : nullptr;
	}

	std::vector<std::string_view> status_overlays::authored_keys() const
	{
		std::vector<std::string_view> keys;
		keys.reserve(m_overlays.size());
		for (const auto& entry : m_overlays)
		{
			keys.emplace_back(entry.first);
		}
		return keys;
	}

} // namespace hb::client
