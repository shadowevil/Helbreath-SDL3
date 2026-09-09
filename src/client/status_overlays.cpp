#include "status_overlays.h"

#include "asset_archives.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace hb::client
{
namespace
{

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

// THE SHIMMER'S AUTHORED RANGES - see status_overlay::shimmer_alpha.
//
// The amplitude's ceiling is HALF the alpha range rather than the whole of it, and that is a real limit
// rather than a formality: the swing is centred on the authored body_alpha, so an amplitude past 127
// cannot be reached at either end without clamping, and a shimmer that spends part of its cycle flat
// against a clamp is a stutter rather than a wave. Out of range is reported and dropped, exactly as
// body_alpha and the offsets are, for the same reason - clamping a typo hides it behind a value that
// looks deliberate.
constexpr int min_shimmer_alpha = 0;
constexpr int max_shimmer_alpha = 127;
// The period's floor is a tenth of a second, well above the frame time but far below anything anyone
// would author: under it a body is not shimmering, it is STROBING, and "one that makes it flicker
// distractingly is worse than none" is the constraint this whole feature lives inside. The ceiling of a
// minute is only there so a mistyped value cannot silently produce a shimmer nobody will ever see move.
constexpr double min_shimmer_ms = 100.0;
constexpr double max_shimmer_ms = 60000.0;
constexpr double default_shimmer_ms = 1500.0;
// The beat wave's period as a multiple of the primary's. 0 = a single wave, which is why the floor here
// is checked only for a NON-ZERO value. Below 1.05 the two waves are so close that their envelope takes
// minutes to turn over - indistinguishable from a single wave, but at half the amplitude, which is a
// confusing thing to author by accident. Above 8 the second wave is a slow drift rather than a beat.
constexpr double min_shimmer_beat = 1.05;
constexpr double max_shimmer_beat = 8.0;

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
			const int channels[offset_channel_count] = {(*offsets)[0].get<int>(), (*offsets)[1].get<int>(),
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
		// THE SHIMMER, three authored numbers and no code (status_overlay::shimmer_alpha). Absent on every
		// record but invisibility's, and absent means a flat body - amplitude 0 is read as "no shimmer" by
		// the draw, so nothing has to say so twice.
		const int authored_shimmer_alpha = record.value("shimmer_alpha", 0);
		if (authored_shimmer_alpha < min_shimmer_alpha || authored_shimmer_alpha > max_shimmer_alpha)
		{
			log::warning("statuses: '{}' authors shimmer_alpha {} outside {}-{} - shimmer dropped", name,
			             authored_shimmer_alpha, min_shimmer_alpha, max_shimmer_alpha);
		}
		else
		{
			entry.shimmer_alpha = static_cast<std::uint8_t>(authored_shimmer_alpha);
		}
		const double authored_shimmer_ms = record.value("shimmer_ms", default_shimmer_ms);
		if (authored_shimmer_ms < min_shimmer_ms || authored_shimmer_ms > max_shimmer_ms)
		{
			log::warning("statuses: '{}' authors shimmer_ms {:.0f} outside {:.0f}-{:.0f} - shimmer dropped",
			             name, authored_shimmer_ms, min_shimmer_ms, max_shimmer_ms);
			entry.shimmer_alpha = 0;
		}
		else
		{
			entry.shimmer_period_seconds = authored_shimmer_ms / milliseconds_per_second;
		}
		// 0 IS A VALID VALUE and means a single wave, so it is tested apart from the range rather than
		// inside it - a record that wants a clean countable pulse authors nothing here and gets one.
		const double authored_shimmer_beat = record.value("shimmer_beat", 0.0);
		if (authored_shimmer_beat != 0.0 &&
		    (authored_shimmer_beat < min_shimmer_beat || authored_shimmer_beat > max_shimmer_beat))
		{
			log::warning("statuses: '{}' authors shimmer_beat {:.2f} outside {:.2f}-{:.2f} - single wave",
			             name, authored_shimmer_beat, min_shimmer_beat, max_shimmer_beat);
		}
		else
		{
			entry.shimmer_beat_ratio = authored_shimmer_beat;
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
		// AN AURA TINT COUNTS AS AUTHORING SOMETHING. Without it in this test a record that tints only the
		// ring - which is exactly what a status sharing another's sheet wants - would be reported as empty
		// and dropped, and the shared aura would then be indistinguishable from the one it borrows.
		//
		// AND SO DOES AN AURA SHEET, for the same reason and a sharper one: naming the sheet is the ENTIRE
		// content of a record for a status the server gave no display_id and that wants no tint, and such
		// a record can sit at the default `ground` anchor quite legitimately. Without this clause it would
		// trip every other test here, be reported as empty, and be dropped - leaving the status with no
		// aura and a warning blaming the author for correct data.
		if (!entry.treats_body() && !entry.has_aura_tint && entry.aura_effect.empty() &&
		    entry.aura_anchor == status_aura_anchor::ground)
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
		// The shimmer prints only when there IS one, so the line stays readable for the eight records
		// that author none - and so a record that was MEANT to shimmer and lost its numbers to a range
		// warning is visibly missing it here rather than reading as a zero somebody typed.
		const std::string shimmer_text =
			entry.shimmer_alpha != 0
				? std::format(" shimmer +-{} @ {:.0f} ms beat {:.2f}", entry.shimmer_alpha,
			                  entry.shimmer_period_seconds * milliseconds_per_second,
			                  entry.shimmer_beat_ratio)
				: std::string{};
		// The client-authored sheet prints only when there IS one, so the line stays as it was for every
		// status whose aura arrives on the wire - and so a record that was MEANT to name a sheet and lost
		// it to a typo in the KEY (`aura_effects`, say) is visibly missing it here at boot, which is the
		// one fault neither this loader nor the draw path can otherwise see.
		const std::string aura_effect_text =
			entry.aura_effect.empty() ? std::string{} : std::format(" sheet '{}'", entry.aura_effect);
		log::debug("status '{}': {} rgba({},{},{},{}) offset({},{},{}) body_alpha {} shadow {} "
		           "priority {} fade {:.0f}/{:.0f} ms, aura {}{}{}{}",
		           name, spelling_of(entry.model), entry.overlay.r, entry.overlay.g, entry.overlay.b,
		           entry.overlay.a, entry.offset_r, entry.offset_g, entry.offset_b, entry.body_alpha,
		           entry.casts_shadow, entry.priority, entry.fade_in_seconds * milliseconds_per_second,
		           entry.fade_out_seconds * milliseconds_per_second, spelling_of(entry.aura_anchor),
		           aura_effect_text, tint_text, shimmer_text);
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
