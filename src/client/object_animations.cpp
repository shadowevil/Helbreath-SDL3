#include "object_animations.h"

#include "asset_archives.h"
#include "client_config.h"

#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace hb::client::object_animations
{

	namespace
	{
		struct table
		{
			std::vector<animation> animations;
			std::unordered_map<std::uint16_t, std::size_t> index_of;
			std::unordered_set<std::uint16_t> trees;
			double settle_seconds = 0.0;
		};

		table& store()
		{
			static table data;
			return data;
		}

		art_sheet parse_sheet(const std::string& name)
		{
			if (name == "trees")
			{
				return art_sheet::trees;
			}
			if (name == "objects")
			{
				return art_sheet::objects;
			}
			throw std::runtime_error("unknown sheet '" + name + "'");
		}

		animation parse_animation(const nlohmann::json& node)
		{
			animation anim;
			anim.display_id = node.at("display_id").get<std::uint16_t>();
			anim.sheet = parse_sheet(node.at("sheet").get<std::string>());
			if (node.contains("first_frame"))
			{
				anim.first_frame = node.at("first_frame").get<std::size_t>();
			}
			anim.frame_count = node.at("frame_count").get<int>();
			anim.fps = node.at("fps").get<double>();
			anim.rate_spread = node.at("rate_spread").get<double>();
			anim.start_frames_per_phase = node.at("start_frames_per_phase").get<double>();
			anim.follows_tree_sway = node.at("follows_tree_sway").get<bool>();
			if (anim.frame_count < 1 || anim.fps <= 0.0 || anim.rate_spread < 0.0 || anim.rate_spread >= 1.0)
			{
				throw std::runtime_error("animation " + std::to_string(anim.display_id) + " has a bad cycle");
			}
			return anim;
		}
	} // namespace

	bool load(std::span<const std::uint8_t> bytes)
	{
		table& data = store();
		data = table{};
		if (bytes.empty())
		{
			log::error("object animations: no object_animations.json data in the archive set");
			return false;
		}
		try
		{
			const nlohmann::json document = client_config::parse_with_comments(bytes.begin(), bytes.end());
			for (const auto& id : document.at("trees"))
			{
				data.trees.insert(id.get<std::uint16_t>());
			}
			std::size_t tree_count = 0;
			for (const auto& node : document.at("animations"))
			{
				animation anim = parse_animation(node);
				if (anim.sheet == art_sheet::trees)
				{
					anim.tree_slot = tree_count * tree_slots_per_tree; // load order = slot order (load_tree_sheets)
					++tree_count;
				}
				if (anim.follows_tree_sway)
				{
					data.settle_seconds = std::max(
						data.settle_seconds, anim.frame_count / (anim.fps * (1.0 - anim.rate_spread)));
				}
				data.index_of[anim.display_id] = data.animations.size();
				data.animations.push_back(anim);
			}
			log::info("object animations loaded: {} animation(s), {} tree(s)", data.animations.size(),
			          data.trees.size());
			return true;
		}
		catch (const std::exception& error)
		{
			log::error("object animations parse failed: {}", error.what());
			data = table{};
			return false;
		}
	}

	std::vector<loaded_sprite> load_tree_sheets(const asset_archives& archives, std::string_view group)
	{
		std::vector<loaded_sprite> sheets;
		for (const animation& anim : store().animations)
		{
			if (anim.sheet != art_sheet::trees)
			{
				continue;
			}
			std::vector<loaded_sprite> own = archives.load_group(std::string(group) + "/" + std::to_string(anim.display_id));
			if (own.empty())
			{
				log::warning("tree {}: no sheets in '{}'", anim.display_id, group);
			}
			sheets.resize(std::max(sheets.size(), anim.tree_slot + tree_slots_per_tree));
			for (std::size_t i = 0; i < own.size() && i < tree_slots_per_tree; ++i)
			{
				sheets[anim.tree_slot + i] = std::move(own[i]);
			}
		}
		return sheets;
	}

	const animation* find(std::uint16_t display_id)
	{
		const table& data = store();
		const auto found = data.index_of.find(display_id);
		return found != data.index_of.end() ? &data.animations[found->second] : nullptr;
	}

	bool is_tree(std::uint16_t display_id)
	{
		return store().trees.contains(display_id);
	}

	const std::vector<animation>& all()
	{
		return store().animations;
	}

	double sway_settle_seconds()
	{
		return store().settle_seconds;
	}

	double rate_of(const animation& anim, double phase)
	{
		const double rate_jitter = std::sin(phase * rate_seed);
		return anim.fps * (1.0 + anim.rate_spread * rate_jitter);
	}

	int frame_at(const animation& anim, double position)
	{
		const double count = static_cast<double>(anim.frame_count);
		const double wrapped = position - std::floor(position / count) * count;
		return std::clamp(static_cast<int>(std::floor(wrapped)), 0, anim.frame_count - 1);
	}
} // namespace hb::client::object_animations
