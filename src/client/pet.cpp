#include "pet.h"

#include "asset_archives.h"

#include "shared/util/log.h"
#include "shared/util/units.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string_view>

namespace hb::client
{

	pet::pet(std::uint32_t owner_id, std::uint8_t pet_id, std::uint8_t tier, bool summoned)
		: m_owner_id(owner_id), m_pet_id(pet_id), m_tier(tier), m_flash_elapsed(summoned ? 0.0 : flash_off)
	{
	}

	void pet::restate(std::uint32_t owner_id, std::uint8_t pet_id, std::uint8_t tier, bool summoned)
	{
		m_owner_id = owner_id;
		m_pet_id = pet_id;
		m_tier = tier;
		if (summoned)
		{
			m_flash_elapsed = 0.0;
			m_action_elapsed = 0.0;
			m_anchored = false; // a re-summon appears in place, as the first summon does
		}
	}

	void pet::ease_toward(const world_point& target, double step_seconds, double rate, double snap_distance)
	{
		const double dx = target.x - m_anchor.x;
		const double dy = target.y - m_anchor.y;
		if (!m_anchored || dx * dx + dy * dy > snap_distance * snap_distance)
		{
			m_anchor = target;
			m_anchored = true;
			return;
		}
		m_anchor = anchor_at(target, step_seconds, rate);
	}

	world_point pet::anchor_at(const world_point& target, double extra_seconds, double rate) const
	{
		if (!m_anchored)
		{
			return target;
		}
		const double share = 1.0 - std::exp(-rate * std::max(0.0, extra_seconds));
		return world_point{m_anchor.x + (target.x - m_anchor.x) * share, m_anchor.y + (target.y - m_anchor.y) * share};
	}

	void pet::follow(pet_action wanted, std::uint8_t facing)
	{
		m_facing = facing;
		if (wanted != m_action)
		{
			m_action = wanted;
			m_action_elapsed = 0.0;
		}
	}

	void pet::advance(double step_seconds)
	{
		m_action_elapsed += step_seconds;
		if (m_flash_elapsed >= 0.0)
		{
			m_flash_elapsed += step_seconds;
		}
	}

	std::size_t pet::frame_index(const hb::shared::game::action_timing& timing, std::size_t frames_per_direction) const
	{
		if (frames_per_direction == 0 || timing.frame_period_ms <= 0)
		{
			return 0;
		}
		const auto elapsed_ms = static_cast<std::size_t>(m_action_elapsed * hb::shared::units::milliseconds_per_second);
		std::size_t step = elapsed_ms / static_cast<std::size_t>(timing.frame_period_ms);
		step = timing.loops ? step % frames_per_direction : std::min(step, frames_per_direction - 1);
		return hb::shared::game::frame_index(m_facing, step, frames_per_direction);
	}

	void pet_art::ensure_registry(const asset_archives& archives)
	{
		if (m_registry_read)
		{
			return;
		}
		m_registry_read = true;
		const std::vector<std::uint8_t> bytes = archives.read_data(registry_path);
		const nlohmann::json doc = nlohmann::json::parse(bytes.begin(), bytes.end(), nullptr, false);
		if (doc.is_discarded() || !doc.contains("pets") || !doc["pets"].is_array())
		{
			log::warning("pets: {} is missing or unreadable - no pet draws", registry_path);
			return;
		}
		if (const auto found = doc.find("summon_sounds"); found != doc.end() && found->is_array())
		{
			for (const nlohmann::json& id : *found)
			{
				m_summon_sounds.push_back(id.is_string() ? id.get<std::string>() : std::string{});
			}
		}
		m_unsummon_sound = doc.value("unsummon_sound", std::string{});
		for (const nlohmann::json& row : doc["pets"])
		{
			const int id = row.value("pet_id", -1);
			if (id < 0 || id > static_cast<int>(std::numeric_limits<std::uint8_t>::max()))
			{
				continue;
			}
			pet_entry entry;
			entry.internal_name = row.value("internal_name", std::string{});
			entry.draw_y_offset = row.value("draw_y_offset", 0);
			if (const auto found = row.find("color");
			    found != row.end() && found->is_array() && found->size() >= rgb_channel_count)
			{
				entry.tint = color{static_cast<std::uint8_t>((*found)[0].get<int>()),
				                   static_cast<std::uint8_t>((*found)[1].get<int>()),
				                   static_cast<std::uint8_t>((*found)[2].get<int>()), entry.tint.a};
			}
			if (const auto found = row.find("body_centre"); found != row.end() && found->is_array())
			{
				for (const auto& point : *found)
				{
					if (point.is_array() && point.size() >= body_centre_axes)
					{
						entry.body_centre.push_back({point[0].get<double>(), point[1].get<double>()});
					}
				}
			}
			if (!read_look(row, entry))
			{
				log::error("pets: pet_id {} in {} is incomplete - it is refused and never draws", id, registry_path);
				continue;
			}
			m_entries[static_cast<std::uint8_t>(id)] = std::move(entry);
		}
	}

	bool pet_art::read_look(const nlohmann::json& row, pet_entry& entry)
	{
		// every look field is required: a missing one names itself and refuses the pet (no code fallback)
		bool complete = true;
		const auto need = [&](const nlohmann::json& parent, std::string_view key, nlohmann::json::value_t kind,
		                      std::string_view where) -> const nlohmann::json*
		{
			const auto found = parent.find(key);
			// number_float stands for any number; number_integer for a whole one; anything else must match exactly
			const bool present =
				found != parent.end() &&
				(kind == nlohmann::json::value_t::number_float     ? found->is_number()
				 : kind == nlohmann::json::value_t::number_integer ? found->is_number_integer()
				                                                   : found->type() == kind);
			if (!present)
			{
				log::error("pets: {} is missing {}{}", entry.internal_name, where, key);
				complete = false;
				return nullptr;
			}
			return &*found;
		};
		using kind = nlohmann::json::value_t;
		const auto number = [&](const nlohmann::json& parent, std::string_view key, std::string_view where, double& out)
		{
			if (const nlohmann::json* value = need(parent, key, kind::number_float, where); value != nullptr)
			{
				out = value->get<double>();
			}
		};
		const auto text = [&](const nlohmann::json& parent, std::string_view key, std::string& out)
		{
			if (const nlohmann::json* value = need(parent, key, kind::string, ""); value != nullptr)
			{
				out = value->get<std::string>();
			}
		};
		if (const nlohmann::json* offset = need(row, "offset", kind::object, ""); offset != nullptr)
		{
			number(*offset, "x", "offset.", entry.offset_x);
			number(*offset, "y", "offset.", entry.offset_y);
			number(*offset, "west_x", "offset.", entry.offset_west_x);
		}
		if (const nlohmann::json* ring = need(row, "ring", kind::object, ""); ring != nullptr)
		{
			number(*ring, "centre_down", "ring.", entry.ring_centre_down);
			text(*ring, "back_effect", entry.ring_back_effect);
			text(*ring, "front_effect", entry.ring_front_effect);
		}
		if (const nlohmann::json* orb = need(row, "orb", kind::object, ""); orb != nullptr)
		{
			number(*orb, "radius_x", "orb.", entry.orb_radius_x);
			number(*orb, "radius_y", "orb.", entry.orb_radius_y);
			number(*orb, "tilt", "orb.", entry.orb_tilt);
		}
		text(row, "sparkle_effect", entry.sparkle_effect);
		text(row, "summon_flash_effect", entry.summon_flash_effect);
		if (const nlohmann::json* timings = need(row, "action_timings", kind::object, ""); timings != nullptr)
		{
			for (std::size_t action = 0; action < pet_action_count; ++action)
			{
				const nlohmann::json* timing = need(*timings, action_keys[action], kind::object, "action_timings.");
				if (timing == nullptr)
				{
					continue;
				}
				hb::shared::game::action_timing& out = entry.action_timings[action];
				const std::string where = "action_timings." + std::string(action_keys[action]) + ".";
				if (const nlohmann::json* value = need(*timing, "frame_ms", kind::number_integer, where);
				    value != nullptr)
				{
					out.frame_period_ms = value->get<int>();
				}
				if (const nlohmann::json* value = need(*timing, "frames_per_direction", kind::number_integer, where);
				    value != nullptr)
				{
					out.frames_per_direction = value->get<std::size_t>();
				}
				if (const nlohmann::json* value = need(*timing, "loops", kind::boolean, where);
				    value != nullptr)
				{
					out.loops = value->get<bool>();
				}
			}
		}
		if (const nlohmann::json* tiers = need(row, "tiers", kind::array, ""); tiers != nullptr)
		{
			if (tiers->empty())
			{
				log::error("pets: {} has an empty tiers list", entry.internal_name);
				complete = false;
			}
			for (const nlohmann::json& tier : *tiers)
			{
				pet_tier_look look;
				double rings = 0.0;
				double orb_trail = 0.0;
				number(tier, "rings", "tiers[].", rings);
				number(tier, "orb_trail", "tiers[].", orb_trail);
				number(tier, "orb_sparks", "tiers[].", look.orb_sparks);
				number(tier, "body_sparks", "tiers[].", look.body_sparks);
				number(tier, "glow", "tiers[].", look.glow);
				number(tier, "pool", "tiers[].", look.pool);
				look.rings = static_cast<int>(rings);
				look.orb_trail = static_cast<int>(orb_trail);
				entry.tiers.push_back(look);
			}
		}
		return complete;
	}

	std::string_view pet_art::summon_sound(std::uint8_t tier) const
	{
		if (m_summon_sounds.empty())
		{
			return {};
		}
		return m_summon_sounds[std::min<std::size_t>(tier, m_summon_sounds.size() - 1)];
	}

	const pet_entry* pet_art::entry_of(std::uint8_t pet_id) const
	{
		const auto found = m_entries.find(pet_id);
		return found != m_entries.end() ? &found->second : nullptr;
	}

	sprite_collection* pet_art::sheets_of(std::uint8_t pet_id, renderer& target, const asset_archives& archives)
	{
		if (const auto cached = m_sheets.find(pet_id); cached != m_sheets.end())
		{
			return cached->second.get();
		}
		ensure_registry(archives);
		std::unique_ptr<sprite_collection> sheets;
		if (const pet_entry* entry = entry_of(pet_id); entry != nullptr && !entry->internal_name.empty())
		{
			sheets = std::make_unique<sprite_collection>(entry->internal_name);
			if (!sheets->load_group(target, archives, std::string(sheet_group_prefix) + entry->internal_name))
			{
				log::warning("pets: no sheets under {}{}", sheet_group_prefix, entry->internal_name);
				sheets.reset();
			}
		}
		else
		{
			log::warning("pets: pet_id {} is not in the registry", pet_id);
		}
		sprite_collection* raw = sheets.get();
		m_sheets.emplace(pet_id, std::move(sheets));
		return raw;
	}

} // namespace hb::client
