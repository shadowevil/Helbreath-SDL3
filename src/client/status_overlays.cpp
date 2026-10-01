#include "status_overlays.h"

#include "asset_archives.h"
#include "light_emitters.h" // flame_flicker_max - a status light breathes within the lamps' own ceiling

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{
	namespace units = hb::shared::units;

	namespace
	{
		// the loader's helpers take nlohmann::json, which no client header includes; its format constants sit with them

		constexpr std::string_view manifest_path = "data/statuses.json";

		// the `aura_anchor` spellings; anything else is reported rather than taken as the default
		constexpr std::string_view anchor_ground = "ground";
		constexpr std::string_view anchor_overhead = "overhead";
		constexpr std::string_view anchor_body = "body";

		// the `blend` spellings (status_tint_model); an unknown one is reported rather than taken as alpha
		constexpr std::string_view blend_alpha = "alpha";
		constexpr std::string_view blend_additive = "additive";
		constexpr std::string_view blend_replace = "replace";
		constexpr std::string_view blend_composite = "composite";
		constexpr std::string_view blend_translucent = "translucent";

		// a `replace` record's signed per-channel offset, authored as [dr, dg, db] in 0-255 steps
		constexpr std::size_t offset_channel_count = 3;
		constexpr int min_channel_offset = -255;
		constexpr int max_channel_offset = 255;

		// out of range is a typo worth reporting, never clamped in silence
		constexpr int min_body_alpha = 0;
		constexpr int max_body_alpha = 255;

		// the "ripple" block's ranges: under half a pixel no band ever shifts; past a fifth of a body the rows tear
		constexpr float min_ripple_pixels = 0.5f;
		constexpr float max_ripple_pixels = 8.0f;
		constexpr float min_ripple_speed = 0.1f;
		constexpr float max_ripple_speed = 10.0f;
		constexpr float max_ripple_waves = 4.0f;
		// the alpha shimmer's keys, retired by spells.md 4.80; named at boot so an author is not left expecting a pulse
		constexpr std::array<std::string_view, 3> retired_shimmer_keys = {"shimmer_alpha", "shimmer_ms", "shimmer_beat"};

		// "overlay" is [r, g, b, a] with alpha required (a silent 255 would flatten the entity to a cutout);
		// "aura_tint" is [r, g, b], since the sheet's own alpha stays the sheet's
		constexpr std::size_t overlay_channel_count = 4;
		constexpr std::size_t aura_tint_channel_count = 3;
		constexpr std::size_t channel_r = 0;
		constexpr std::size_t channel_g = 1;
		constexpr std::size_t channel_b = 2;
		constexpr std::size_t channel_a = 3;

		// fade defaults: the ramp out is longer, so an ending status does not draw the eye back to it
		constexpr double default_fade_in_ms = 220.0;
		constexpr double default_fade_out_ms = 380.0;
		constexpr double min_fade_ms = 16.0; // one frame at 60 fps; the ramp rate is 1 / duration

		// the "light" block's ranges
		constexpr double max_light_intensity = 4.0; // spent as whole additive passes, so this bounds the draw cost
		constexpr double min_light_radius = 4.0;
		constexpr double max_light_radius = 480.0;  // six times a player's height - past this it is a street lamp
		constexpr double max_light_lift = 240.0;
		constexpr double min_light_flicker_ms = 100.0;
		constexpr double max_light_flicker_ms = 10000.0;

		// the "static" block's ranges: lengths are fractions of the body's height; roughness matches the beam's
		constexpr int max_static_arcs = 16;
		constexpr int max_static_forks = 6;
		constexpr double min_static_fraction = 0.01;
		constexpr double max_static_fraction = 2.0;
		constexpr double max_static_spread = 0.9;
		constexpr double min_static_roughness = 0.3;
		constexpr double max_static_roughness = 0.9;
		constexpr double max_static_branch_degrees = 150.0;
		constexpr double min_static_width = 0.5;
		constexpr double max_static_width = 24.0;
		constexpr double min_static_flicker_ms = 20.0;
		constexpr double max_static_flicker_ms = 2000.0;
		constexpr double min_static_duty = 0.05;
		constexpr int max_channel_value = 255;
		constexpr double degrees_per_radian = 180.0 / std::numbers::pi;

		// the authored spelling of a parsed anchor, for the load log
		[[nodiscard]] std::string_view spelling_of(status_aura_anchor anchor)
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
		[[nodiscard]] std::string_view spelling_of(status_tint_model model)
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

		[[nodiscard]] std::uint8_t channel_of(const nlohmann::json& array, std::size_t index)
		{
			return array[index].get<std::uint8_t>();
		}

		// One optional number from a block, kept only when it is a number inside [low, high]. Anything else is
		// reported by status, block and key, and `value` keeps its default.
		template <typename T>
		void read_ranged(const nlohmann::json& block, std::string_view key, T low, T high, T& value,
		                 std::string_view name, std::string_view group)
		{
			const auto found = block.find(key);
			if (found == block.end())
			{
				return;
			}
			if (!found->is_number())
			{
				log::warning("statuses: '{}' {} '{}' is not a number - kept {}", name, group, key, value);
				return;
			}
			const T authored = found->get<T>();
			if (authored < low || authored > high)
			{
				log::warning("statuses: '{}' {} '{}' {} outside {}..{} - kept {}", name, group, key, authored, low, high,
				             value);
				return;
			}
			value = authored;
		}

		// One optional [r, g, b] from a block, opaque. Absent, malformed or out of range keeps `out`.
		void read_rgb(const nlohmann::json& block, std::string_view key, color& out, std::string_view name,
		              std::string_view group)
		{
			const auto found = block.find(key);
			if (found == block.end())
			{
				return;
			}
			if (!found->is_array() || found->size() < aura_tint_channel_count)
			{
				log::warning("statuses: '{}' {} '{}' is not [r,g,b] - kept", name, group, key);
				return;
			}
			std::array<int, aura_tint_channel_count> channels{};
			for (std::size_t index = 0; index < aura_tint_channel_count; ++index)
			{
				if (!(*found)[index].is_number())
				{
					log::warning("statuses: '{}' {} '{}' has a channel that is not a number - kept", name, group, key);
					return;
				}
				channels[index] = (*found)[index].get<int>();
				if (channels[index] < 0 || channels[index] > max_channel_value)
				{
					log::warning("statuses: '{}' {} '{}' channel {} outside 0..{} - kept", name, group, key,
					             channels[index], max_channel_value);
					return;
				}
			}
			out = color{static_cast<std::uint8_t>(channels[channel_r]), static_cast<std::uint8_t>(channels[channel_g]),
			            static_cast<std::uint8_t>(channels[channel_b]), static_cast<std::uint8_t>(max_channel_value)};
		}

		// The "light" block: `tint` and `radius` are required. Disabled when unusable or when it lights nothing.
		[[nodiscard]] status_light read_light(const nlohmann::json& block, std::string_view name)
		{
			constexpr std::string_view group = "light";
			status_light light;
			if (!block.is_object() || block.find("tint") == block.end() || block.find("radius") == block.end())
			{
				log::warning("statuses: '{}' authors a light without both a tint and a radius - ignored", name);
				return light;
			}
			read_rgb(block, "tint", light.tint, name, group);
			read_ranged(block, "intensity", 0.0, max_light_intensity, light.intensity, name, group);
			read_ranged(block, "radius", min_light_radius, max_light_radius, light.radius, name, group);
			// round by default: a body stands up out of the floor, so a squashed pool would leave the head dark
			light.radius_y = light.radius;
			read_ranged(block, "radius_y", min_light_radius, max_light_radius, light.radius_y, name, group);
			read_ranged(block, "lift", -max_light_lift, max_light_lift, light.lift, name, group);
			read_ranged(block, "flicker", 0.0, static_cast<double>(light_emitters::flame_flicker_max), light.flicker, name,
			            group);
			double flicker_ms = light.flicker_seconds * units::milliseconds_per_second;
			read_ranged(block, "flicker_ms", min_light_flicker_ms, max_light_flicker_ms, flicker_ms, name, group);
			light.flicker_seconds = flicker_ms / units::milliseconds_per_second;
			light.enabled = light.intensity > 0.0 && light.radius >= min_light_radius;
			return light;
		}

		// The "static" block: every key optional, keeping static_spec's default. True when it leaves anything to draw.
		[[nodiscard]] bool read_static(const nlohmann::json& block, std::string_view name, static_spec& out)
		{
			constexpr std::string_view group = "static";
			if (!block.is_object())
			{
				log::warning("statuses: '{}' authors a static block that is not an object - ignored", name);
				return false;
			}
			static_spec spec;
			read_ranged(block, "arcs", 1, max_static_arcs, spec.arcs, name, group);
			read_ranged(block, "reach", min_static_fraction, max_static_fraction, spec.reach, name, group);
			read_ranged(block, "reach_spread", 0.0, max_static_spread, spec.reach_spread, name, group);
			read_ranged(block, "splits", 1, bolt_max_splits, spec.splits, name, group);
			read_ranged(block, "wander", 0.0, max_static_fraction, spec.wander, name, group);
			read_ranged(block, "roughness", min_static_roughness, max_static_roughness, spec.roughness, name, group);
			read_ranged(block, "branches", 0, max_static_forks, spec.branches, name, group);
			read_ranged(block, "twigs", 0, max_static_forks, spec.twigs, name, group);
			read_ranged(block, "branch_reach", min_static_fraction, max_static_fraction, spec.branch_reach, name, group);
			// authored in degrees, stored as radians
			double branch_degrees = spec.branch_angle_radians * degrees_per_radian;
			read_ranged(block, "branch_angle", 0.0, max_static_branch_degrees, branch_degrees, name, group);
			spec.branch_angle_radians = branch_degrees / degrees_per_radian;
			read_ranged(block, "branch_alpha", 0.0, 1.0, spec.branch_alpha, name, group);
			read_ranged(block, "root_center", 0.0, max_static_fraction, spec.root_center, name, group);
			read_ranged(block, "root_width", 0.0, max_static_fraction, spec.root_width, name, group);
			read_ranged(block, "root_height", 0.0, max_static_fraction, spec.root_height, name, group);
			read_ranged(block, "core_width", min_static_width, max_static_width, spec.core_width, name, group);
			read_ranged(block, "glow_width", min_static_width, max_static_width, spec.glow_width, name, group);
			read_rgb(block, "core", spec.primary.core, name, group);
			read_rgb(block, "glow", spec.primary.glow, name, group);
			read_rgb(block, "accent_core", spec.accent.core, name, group);
			read_rgb(block, "accent_glow", spec.accent.glow, name, group);
			read_ranged(block, "accent_share", 0.0, 1.0, spec.accent_share, name, group);
			read_rgb(block, "hot", spec.hot, name, group);
			read_ranged(block, "hot_mix", 0.0, 1.0, spec.hot_mix, name, group);
			int intensity = spec.intensity;
			read_ranged(block, "intensity", 0, max_channel_value, intensity, name, group);
			spec.intensity = static_cast<std::uint8_t>(intensity);
			double flicker_ms = spec.flicker_seconds * units::milliseconds_per_second;
			read_ranged(block, "flicker_ms", min_static_flicker_ms, max_static_flicker_ms, flicker_ms, name, group);
			spec.flicker_seconds = flicker_ms / units::milliseconds_per_second;
			read_ranged(block, "flicker_spread", 0.0, max_static_spread, spec.flicker_spread, name, group);
			read_ranged(block, "duty", min_static_duty, 1.0, spec.duty, name, group);
			read_ranged(block, "skip_chance", 0.0, max_static_spread, spec.skip_chance, name, group);
			out = spec;
			return spec.intensity > 0;
		}

		// The "ripple" block: `pixels` is required. An unusable block leaves the ripple disabled.
		[[nodiscard]] status_ripple read_ripple(const nlohmann::json& block, std::string_view name)
		{
			constexpr std::string_view group = "ripple";
			status_ripple ripple;
			if (!block.is_object() || block.find("pixels") == block.end())
			{
				log::warning("statuses: '{}' authors a ripple without a 'pixels' reach - ignored", name);
				return ripple;
			}
			read_ranged(block, "pixels", min_ripple_pixels, max_ripple_pixels, ripple.pixels, name, group);
			read_ranged(block, "speed", min_ripple_speed, max_ripple_speed, ripple.speed, name, group);
			read_ranged(block, "waves", 0.0f, max_ripple_waves, ripple.waves, name, group);
			return ripple;
		}

		// the whole parsed record on one line; each optional part prints only when authored, so one lost to a
		// typo or a range warning is visibly missing at boot
		void log_record(std::string_view name, const status_overlay& entry)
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

	} // namespace

	bool status_overlays::load(asset_archives& archives)
	{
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
			doc = nlohmann::json::parse(bytes, nullptr, true, true);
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
				entry.has_static = read_static(*static_found, name, entry.static_charge);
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
