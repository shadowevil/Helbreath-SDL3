#include "status_overlays.h"

#include "asset_archives.h"
#include "light_emitters.h" // flame_flicker_max - a status light breathes within the lamps' own ceiling

#include "shared/util/log.h"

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
	namespace
	{
		// Every helper here takes nlohmann::json, which the header must not pull in (no other client header
		// does), so this stays the anonymous namespace rather than private status_overlays members - the
		// same reason item_catalog.cpp and sound_catalog.cpp keep their JSON loaders out of their headers.

		// The manifest packed inside effects.hba - one record per status that authors any presentation. It
		// rides in effects.hba rather than general.hba because it is presentation for a status, alongside
		// effects.json and spells.json, and because a record's natural neighbour is the aura sheet it describes.
		constexpr std::string_view manifest_path = "data/statuses.json";

		// The three spellings `aura_anchor` accepts. Anything else is a typo, and is reported rather than
		// silently taken as the default - a status whose anchor was meant to be overhead and quietly is not
		// looks exactly like the bug this field was added to fix.
		constexpr std::string_view anchor_ground = "ground";
		constexpr std::string_view anchor_overhead = "overhead";
		constexpr std::string_view anchor_body = "body";

		// The authored spelling of a parsed anchor, for the load log - the same job spelling_of does for the
		// model, and it exists for the same reason: with three values a ternary at the log site would print
		// "ground" for two of them, so a record whose `body` anchor was mistyped would log as correct.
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

		// The five spellings `blend` accepts, matching status_overlays.h's status_tint_model. `alpha` is the
		// default and what a record authored before the others existed keeps; `replace`, `composite` and
		// `translucent` are the three 1999 draw models. An unknown spelling is reported rather than silently
		// taken as alpha, for the same reason a mistyped anchor is: the wrong one still draws something, and a
		// status drawn by the wrong model looks like a bug in the model rather than a typo in the file.
		constexpr std::string_view blend_alpha = "alpha";
		constexpr std::string_view blend_additive = "additive";
		constexpr std::string_view blend_replace = "replace";
		constexpr std::string_view blend_composite = "composite";
		constexpr std::string_view blend_translucent = "translucent";

		// A `replace` record's signed per-channel offset, authored as [dr, dg, db] in 0-255 steps.
		constexpr std::size_t offset_channel_count = 3;
		constexpr int min_channel_offset = -255;
		constexpr int max_channel_offset = 255;

		// The authored spelling of a parsed model, for the load log - so a record's line says which of the five
		// it actually landed on rather than which one it asked for.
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

		// The authored `body_alpha` range. It is an 8-bit alpha like every other in the client, so the bounds are
		// the type's own; they are named because a value outside them is a typo worth reporting rather than
		// clamping in silence - a "body_alpha": 1000 meant something the author will not get.
		constexpr int min_body_alpha = 0;
		constexpr int max_body_alpha = 255;

		// THE "ripple" BLOCK'S AUTHORED RANGES (status_ripple). Out of range is reported and the key keeps its default,
		// the policy every block here follows. The reach's floor is where a band first rounds to a shift at all: under
		// half a pixel no offset ever leaves zero, and a ripple that never moves is a typo worth naming. Its ceiling is a
		// fifth of a body's width, past which the rows tear apart rather than ripple, and the wavelength count stops
		// where a body's bands would be a coarse share of every wave.
		constexpr float min_ripple_pixels = 0.5f;
		constexpr float max_ripple_pixels = 8.0f;
		constexpr float min_ripple_speed = 0.1f;
		constexpr float max_ripple_speed = 10.0f;
		constexpr float max_ripple_waves = 4.0f;
		// THE ALPHA SHIMMER'S KEYS, retired by spells.md 4.80 in favour of the ripple. Named at boot when a record still
		// authors one rather than skipped in silence: an author who writes one expects the body to pulse, and would
		// otherwise go looking for a draw fault that is not there.
		constexpr std::array<const char*, 3> retired_shimmer_keys = {"shimmer_alpha", "shimmer_ms", "shimmer_beat"};

		// An "overlay" is authored as [r, g, b, a]; alpha is required rather than defaulted, because it is the
		// strength knob and a silent 255 would flatten the entity to a solid cutout.
		constexpr std::size_t overlay_channel_count = 4;
		// An "aura_tint" is [r, g, b] and has NO alpha: it is a colour-mod on the aura sheet, so the sheet's own
		// alpha still decides how solid the ring is and a fourth channel would have nothing to mean.
		constexpr std::size_t aura_tint_channel_count = 3;
		constexpr std::size_t channel_r = 0;
		constexpr std::size_t channel_g = 1;
		constexpr std::size_t channel_b = 2;
		constexpr std::size_t channel_a = 3;

		// Fade defaults, in milliseconds, for an entry that authors none. The ramp OUT is the longer of the two
		// on purpose: a status arriving is an event and wants to be noticed, while one ending is the absence of
		// an event and should not draw the eye back to it.
		constexpr double default_fade_in_ms = 220.0;
		constexpr double default_fade_out_ms = 380.0;
		// One frame at 60 fps. The ramp rate is 1 / duration, so a zero would divide by nothing; this is the
		// floor every authored value is clamped up to, and it is already below the threshold of noticing.
		constexpr double min_fade_ms = 16.0;
		constexpr double milliseconds_per_second = 1000.0;

		[[nodiscard]] std::uint8_t channel_of(const nlohmann::json& array, std::size_t index)
		{
			return array[index].get<std::uint8_t>();
		}

		// THE "light" BLOCK'S AUTHORED RANGES (status_light). Out of range is reported and the key keeps its
		// default, the same policy body_alpha and the offsets follow: a number outside these was not a light anyone
		// was reaching for, and clamping it would hide the typo behind a value that looks deliberate.
		constexpr double max_light_intensity = 4.0; // spent as whole additive passes, so this bounds the draw cost
		constexpr double min_light_radius = 4.0;
		constexpr double max_light_radius = 480.0;  // six times a player's height - past this it is a street lamp
		constexpr double max_light_lift = 240.0;
		constexpr double min_light_flicker_ms = 100.0;
		constexpr double max_light_flicker_ms = 10000.0;

		// THE "static" BLOCK'S AUTHORED RANGES (static_spec). Lengths and the root ellipse are fractions of the
		// body's height, so two bodies is already absurd; the roughness bounds are the ones spells.json's beam
		// takes for the same knob.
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

		// One optional number from a block, kept only when it is a number inside [low, high]. Anything else is
		// reported by status, block and key, and `value` keeps what it had - its default.
		template <typename T>
		void read_ranged(const nlohmann::json& block, const char* key, T low, T high, T& value, std::string_view name,
		                 std::string_view group)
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

		// One optional [r, g, b] from a block, opaque. Absent keeps `out`; malformed or out of range is reported and
		// keeps it too.
		void read_rgb(const nlohmann::json& block, const char* key, color& out, std::string_view name,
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

		// THE "light" BLOCK - see status_light. `tint` and `radius` are REQUIRED: a light with no colour or no reach is
		// not a default anyone meant, and quietly supplying one would author a light nobody asked for. The returned
		// light is disabled when the block is unusable or lights nothing.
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
			// ROUND BY DEFAULT: a floor pool is foreshortened because the floor is seen at an angle, but a body stands
			// up out of it, and a squashed pool would light the waist and leave the head in the dark
			light.radius_y = light.radius;
			read_ranged(block, "radius_y", min_light_radius, max_light_radius, light.radius_y, name, group);
			read_ranged(block, "lift", -max_light_lift, max_light_lift, light.lift, name, group);
			read_ranged(block, "flicker", 0.0, static_cast<double>(light_emitters::flame_flicker_max), light.flicker, name,
			            group);
			double flicker_ms = light.flicker_seconds * milliseconds_per_second;
			read_ranged(block, "flicker_ms", min_light_flicker_ms, max_light_flicker_ms, flicker_ms, name, group);
			light.flicker_seconds = flicker_ms / milliseconds_per_second;
			light.enabled = light.intensity > 0.0 && light.radius >= min_light_radius;
			return light;
		}

		// THE "static" BLOCK - see static_spec. Every key is optional and keeps static_spec's default when absent or
		// unusable. True when the block leaves anything to draw.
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
			// authored in DEGREES because that is what a person turning the dial thinks in; stored as radians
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
			double flicker_ms = spec.flicker_seconds * milliseconds_per_second;
			read_ranged(block, "flicker_ms", min_static_flicker_ms, max_static_flicker_ms, flicker_ms, name, group);
			spec.flicker_seconds = flicker_ms / milliseconds_per_second;
			read_ranged(block, "flicker_spread", 0.0, max_static_spread, spec.flicker_spread, name, group);
			read_ranged(block, "duty", min_static_duty, 1.0, spec.duty, name, group);
			read_ranged(block, "skip_chance", 0.0, max_static_spread, spec.skip_chance, name, group);
			out = spec;
			return spec.intensity > 0;
		}

		// THE "ripple" BLOCK - see status_ripple. `pixels` is REQUIRED: a ripple with no reach is not a default anyone
		// meant, and supplying one would author a ripple nobody asked for. An unusable block leaves the ripple disabled.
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
			// ignore_comments, matching effects.json and spells.json - the catalogue is hand-authored and
			// wants explaining, and a single // must not take the whole file down with it.
			doc = nlohmann::json::parse(bytes, nullptr, true, true);
		}
		catch (const nlohmann::json::exception& error)
		{
			log::error("statuses: cannot parse {}: {}", manifest_path, error.what());
			return false;
		}

		for (const nlohmann::json& record : doc.value("statuses", nlohmann::json::array()))
		{
			// the key is world.db status_effects.internal_name - the same string the loc keys are built from
			const std::string name = record.value("status", std::string{});
			if (name.empty())
			{
				log::warning("statuses: a record carries no 'status' name - skipped");
				continue;
			}
			status_overlay entry;
			// THE OVERLAY IS OPTIONAL - a status may author only an aura anchor and no tint at all. A record
			// that carries the key but not four channels is still a mistake and is called out, because a
			// half-written colour is a typo rather than a choice; an absent key just leaves alpha 0, which the
			// draw path already reads as "tints nothing".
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
			// WHICH DRAW MODEL - see status_overlay::model and status_tint_model.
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
			// THE `replace` OFFSET - [dr, dg, db], SIGNED, in 0-255 steps. Optional, because only one of the
			// five models reads it; a record that authors it under another model is not an error either, since
			// the numbers are inert there and deleting them would lose a tuning someone wrote down.
			const auto offsets = record.find("offset");
			if (offsets != record.end())
			{
				if (!offsets->is_array() || offsets->size() < offset_channel_count)
				{
					log::warning("statuses: '{}' authors a malformed offset (want [dr,dg,db]) - skipped", name);
					continue;
				}
				const std::array<int, offset_channel_count> channels{(*offsets)[0].get<int>(), (*offsets)[1].get<int>(),
				                                                     (*offsets)[2].get<int>()};
				bool in_range = true;
				for (const int channel : channels)
				{
					if (channel < min_channel_offset || channel > max_channel_offset)
					{
						// out of range is REPORTED AND DROPPED rather than clamped, exactly as body_alpha is:
						// a number outside the channel range was not a shift the author was reaching for, and
						// clamping it would hide the typo behind a value that looks deliberate
						log::warning("statuses: '{}' authors offset channel {} outside {}..{} - offset dropped",
						             name, channel, min_channel_offset, max_channel_offset);
						in_range = false;
						break;
					}
				}
				if (in_range)
				{
					entry.offset_r = channels[0];
					entry.offset_g = channels[1];
					entry.offset_b = channels[2];
				}
			}
			// DOES THE BODY STILL CAST ITS SHADOW - 1999 drops it while invisible (Game.cpp:8615).
			entry.casts_shadow = record.value("casts_shadow", true);
			// HOW SOLID THE ENTITY IS DRAWN under it. Out of range is reported and DROPPED back to opaque
			// rather than clamped: a number outside 0-255 was not a strength the author was reaching for, and
			// clamping 1000 to 255 would hide the typo behind exactly the value that looks correct.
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
			// THE RIPPLE (status_ripple, spells.md 4.80), which replaced the alpha shimmer. ONLY THE VEIL RIPPLES: a
			// ripple moves the rows of the body it is drawn on, so a treatment that rippled beneath a veil that also
			// did would need two ripples composed on one body - a decision nobody has taken. Refused by name at boot
			// rather than drawn some way nobody chose.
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
			for (const char* retired : retired_shimmer_keys)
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
			// THE CLIENT'S OWN AURA SHEET, for a status the server named none for - see
			// status_overlay::aura_effect. Taken as authored and NOT validated against effects.json here: this
			// loader runs at boot with no renderer and no effect catalogue to ask, and the draw path already
			// warns by name, exactly once, for an effect id it cannot find (in_game_screen::aura_art_of). Two
			// checks for one fault would report a typo twice and still only fix it once.
			entry.aura_effect = record.value("aura_effect", std::string{});
			// THE AURA'S OWN COLOUR-MOD, three channels and no alpha: it is a colour-mod on a sheet, not a
			// layer laid over one, so there is no strength knob to author - the sheet's own alpha is still
			// the sheet's. Optional, and absent on every status but the one that shares its ring with
			// another (see status_overlay::aura_tint). A malformed value is called out and skipped rather
			// than half-applied, exactly as `overlay` is.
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
					                        channel_of(*tint_found, channel_b), 255};
				}
			}
			// THE TWO ADDITIONS - a LIGHT the treatment throws (status_light) and STATIC ELECTRICITY over the body
			// (static_spec). Both optional, and each absent on every record but the one that needs it.
			if (const auto light_found = record.find("light"); light_found != record.end())
			{
				entry.light = read_light(*light_found, name);
				// A LIGHT RIDES THE BODY TREATMENT'S FADE (status_overlay_fade::light), so a record with no
				// treatment never wins either layer and its light would never shine. Said once, here, at boot, rather
				// than left as a light that silently never appears.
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
			// AN AURA TINT COUNTS AS AUTHORING SOMETHING. Without it in this test a record that tints only the
			// ring - which is exactly what a status sharing another's sheet wants - would be reported as empty
			// and dropped, and the shared aura would then be indistinguishable from the one it borrows.
			//
			// AND SO DOES AN AURA SHEET, for the same reason and a sharper one: naming the sheet is the ENTIRE
			// content of a record for a status the server gave no display_id and that wants no tint, and such
			// a record can sit at the default `ground` anchor quite legitimately. Without this clause it would
			// trip every other test here, be reported as empty, and be dropped - leaving the status with no
			// aura and a warning blaming the author for correct data.
			// STATIC counts as well: electrocuted authors nothing BUT its sparks, and without this clause it would
			// be reported as empty and dropped. A light cannot stand alone (it was refused above without a
			// treatment), so it needs no clause of its own.
			if (!entry.treats_body() && !entry.has_aura_tint && entry.aura_effect.empty() &&
			    entry.aura_anchor == status_aura_anchor::ground && !entry.has_static)
			{
				// A record that authors NOTHING is the one shape that is always a mistake: it changes no
				// pixel, and the file exists for nothing else. Say which status rather than dropping it
				// quietly, because a status with no visible treatment is otherwise indistinguishable from a
				// status whose entry was never read. TREATS_BODY, not overlay.a: a record that only makes the
				// entity translucent still changes every pixel of it and is not empty.
				log::warning("statuses: '{}' authors no body treatment and no aura anchor - skipped", name);
				continue;
			}
			entry.priority = record.value("priority", 0);
			entry.fade_in_seconds =
				std::max(min_fade_ms, record.value("fade_in_ms", default_fade_in_ms)) / milliseconds_per_second;
			entry.fade_out_seconds =
				std::max(min_fade_ms, record.value("fade_out_ms", default_fade_out_ms)) / milliseconds_per_second;
			m_overlays.insert_or_assign(name, entry);
			// THE WHOLE RECORD ON ONE LINE, aura tint included. It is the only way to confirm from a running
			// client that an authored value actually arrived, and a record whose ONLY content is an aura tint
			// (absolute_magic_protection) read as an empty entry until the tint was printed here.
			const std::string tint_text =
				entry.has_aura_tint ? std::format(" tint({},{},{})", entry.aura_tint.r, entry.aura_tint.g,
				                                  entry.aura_tint.b)
				                    : std::string{};
			// The ripple prints only when there IS one, so the line stays readable for the records that author
			// none - and so a record that was MEANT to ripple and lost its reach to a range warning is visibly
			// missing it here rather than reading as a zero somebody typed.
			const std::string ripple_text =
				entry.ripple.enabled()
					? std::format(" ripple {:.2f} px x{:.2f} over {:.2f} wave(s)", entry.ripple.pixels,
				                  entry.ripple.speed, entry.ripple.waves)
					: std::string{};
			// The client-authored sheet prints only when there IS one, so the line stays as it was for every
			// status whose aura arrives on the wire - and so a record that was MEANT to name a sheet and lost
			// it to a typo in the KEY (`aura_effects`, say) is visibly missing it here at boot, which is the
			// one fault neither this loader nor the draw path can otherwise see.
			const std::string aura_effect_text =
				entry.aura_effect.empty() ? std::string{} : std::format(" sheet '{}'", entry.aura_effect);
			// The light and the static print only when authored, for the same reason the sheet and the ripple
			// do: a record that was MEANT to carry one and lost it to a range warning is visibly missing it here.
			const std::string light_text =
				entry.light.enabled
					? std::format(" light({},{},{}) x{:.2f} r{:.0f}/{:.0f} lift {:.0f} flicker {:.2f} @ {:.0f} ms",
				                  entry.light.tint.r, entry.light.tint.g, entry.light.tint.b, entry.light.intensity,
				                  entry.light.radius, entry.light.radius_y, entry.light.lift, entry.light.flicker,
				                  entry.light.flicker_seconds * milliseconds_per_second)
					: std::string{};
			const std::string static_text =
				entry.has_static
					? std::format(" static {} arcs forks {}/{} reach {:.2f} a{} @ {:.0f} ms", entry.static_charge.arcs,
				                  entry.static_charge.branches, entry.static_charge.twigs, entry.static_charge.reach,
				                  entry.static_charge.intensity,
				                  entry.static_charge.flicker_seconds * milliseconds_per_second)
					: std::string{};
			log::debug("status '{}': {} rgba({},{},{},{}) offset({},{},{}) body_alpha {} shadow {} "
			           "priority {} fade {:.0f}/{:.0f} ms, aura {}{}{}{}{}{}",
			           name, spelling_of(entry.model), entry.overlay.r, entry.overlay.g, entry.overlay.b,
			           entry.overlay.a, entry.offset_r, entry.offset_g, entry.offset_b, entry.body_alpha,
			           entry.casts_shadow, entry.priority, entry.fade_in_seconds * milliseconds_per_second,
			           entry.fade_out_seconds * milliseconds_per_second, spelling_of(entry.aura_anchor),
			           aura_effect_text, tint_text, ripple_text, light_text, static_text);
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
