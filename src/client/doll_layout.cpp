#include "doll_layout.h"

#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <exception>
#include <string>

namespace hb::client::doll_layout
{
	namespace
	{
		struct point
		{
			int x = 0;
			int y = 0;
			bool present = false;
		};

		struct layout_store
		{
			point reference;
			std::array<point, slot_count> male{};
			std::array<point, slot_count> female{};
		};

		layout_store& store()
		{
			static layout_store data;
			return data;
		}

		point read_point(const nlohmann::json& node)
		{
			point p;
			if (node.is_object() && node.contains("x") && node.contains("y") && node["x"].is_number_integer() &&
			    node["y"].is_number_integer())
			{
				p.x = node["x"].get<int>();
				p.y = node["y"].get<int>();
				p.present = true;
			}
			return p;
		}

		void read_sex(const nlohmann::json& document, std::string_view key, std::array<point, slot_count>& slots)
		{
			const auto table = document.find(key);
			for (int slot = 1; slot < slot_count; ++slot)
			{
				point p;
				if (table != document.end() && table->is_object())
				{
					const auto entry = table->find(std::to_string(slot));
					if (entry != table->end())
					{
						p = read_point(*entry);
					}
				}
				if (!p.present)
				{
					log::warning("doll layout: no {} anchor for equip position {}, draws at (0,0)", key, slot);
				}
				slots[static_cast<std::size_t>(slot)] = p;
			}
		}
	}

	bool load(std::span<const std::uint8_t> bytes)
	{
		if (bytes.empty())
		{
			log::error("doll layout: no {} data in the archive set", layout_path);
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			layout_store loaded;
			loaded.reference = document.contains("reference") ? read_point(document["reference"]) : point{};
			if (!loaded.reference.present)
			{
				log::warning("doll layout: no reference point, using (0,0)");
			}
			read_sex(document, "male", loaded.male);
			read_sex(document, "female", loaded.female);
			store() = loaded;
			return true;
		}
		catch (const std::exception& error)
		{
			log::error("doll layout parse failed: {}", error.what());
			return false;
		}
	}

	bool anchor_offset(int equip_position, int sex, int& off_x, int& off_y)
	{
		if (equip_position < 1 || equip_position >= slot_count)
		{
			return false;
		}
		const layout_store& data = store();
		const point& a = (sex == female_sex ? data.female : data.male)[static_cast<std::size_t>(equip_position)];
		off_x = a.present ? a.x - data.reference.x : 0;
		off_y = a.present ? a.y - data.reference.y : 0;
		return true;
	}

} // namespace hb::client::doll_layout
