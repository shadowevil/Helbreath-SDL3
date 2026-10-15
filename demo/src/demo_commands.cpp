#include "demo_commands.h"

#include "vault/vault.h"

#include "server/chat_commands/chat_command.h"
#include "server/chat_commands/chat_command_id.h"
#include "server/chat_commands/chat_command_manager.h"
#include "server/creature_service.h"
#include "server/item_service.h"
#include "server/sky_service.h"
#include "server/world_runtime.h"

#include "shared/db/database.h"
#include "shared/game/chat_command_parse.h"
#include "shared/util/log.h"

#include <nlohmann/json.hpp>

#include <array>
#include <charconv>
#include <climits>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace hb::demo
{

	namespace
	{
		namespace cc = hb::server::chat_commands;
		namespace game = hb::shared::game;
		using arguments = std::span<const game::parsed_argument>;
		using lookups = demo_commands::lookups;

		constexpr std::string_view localization_locale = "enUS"; // the cache's default locale
		constexpr std::string_view key_prefix = "chatcmd.";
		constexpr std::string_view fail_generic_key = "chatcmd.generic.fail";
		constexpr int default_count = 1;
		constexpr std::int64_t default_intensity_percent = 50;
		constexpr double percent_whole = 100.0;
		constexpr double hours_per_day = 24.0;

		[[nodiscard]] cc::chat_command_result ok(std::string_view key, std::string value = {})
		{
			cc::chat_command_result result;
			result.args = {std::string(key)};
			if (!value.empty())
			{
				result.args.push_back(std::move(value));
			}
			return result;
		}

		[[nodiscard]] cc::chat_command_result failed(std::string_view key = fail_generic_key)
		{
			cc::chat_command_result result;
			result.code = hb::shared::net::chat_command_notice::command_failed;
			result.args = {std::string(key)};
			return result;
		}

		// The parser's own answer for a value out of range: {0} the parameter's name key, {1} what was typed.
		[[nodiscard]] cc::chat_command_result bad_value(std::string_view invoker, std::string_view parameter,
		                                                std::string_view typed)
		{
			cc::chat_command_result result;
			result.code = hb::shared::net::chat_command_notice::bad_value;
			result.args = {std::string(key_prefix) + std::string(invoker) + ".param." + std::string(parameter),
			               std::string(typed)};
			return result;
		}

		[[nodiscard]] std::int64_t number_or(arguments args, std::size_t at, std::int64_t fallback)
		{
			if (at >= args.size())
			{
				return fallback;
			}
			return args[at].number;
		}

		// What was typed at `at`, empty when it was left out.
		[[nodiscard]] std::string_view typed(arguments args, std::size_t at)
		{
			if (at >= args.size())
			{
				return {};
			}
			return args[at].text;
		}

		// A count the world takes as an int: nullopt past INT_MAX (the parser admits any int64).
		[[nodiscard]] std::optional<int> as_count(std::int64_t value)
		{
			if (value > INT_MAX)
			{
				return std::nullopt;
			}
			return static_cast<int>(value);
		}

		// An item_ref / creature_ref: a number is the id, anything else an internal name.
		[[nodiscard]] std::optional<int> as_id(std::string_view text)
		{
			int id = 0;
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
			if (error != std::errc{} || end != text.data() + text.size())
			{
				return std::nullopt;
			}
			return id;
		}

		[[nodiscard]] std::optional<int> item_id_of(const lookups& lookup, std::string_view text)
		{
			if (const std::optional<int> id = as_id(text))
			{
				return id;
			}
			for (const auto& [id, item] : lookup.items.definitions())
			{
				if (item.item_name == text)
				{
					return id;
				}
			}
			return std::nullopt;
		}

		[[nodiscard]] std::optional<int> creature_id_of(const lookups& lookup, std::string_view text)
		{
			if (const std::optional<int> id = as_id(text))
			{
				return id;
			}
			for (const auto& [id, creature] : lookup.creatures.templates())
			{
				if (creature.internal_name == text)
				{
					return id;
				}
			}
			return std::nullopt;
		}

		// The weather kinds by the words the command's choices offer.
		constexpr std::array<std::pair<std::string_view, hb::server::sky_service::weather_kind>, 5> weather_words = {{
			{"clear", hb::server::sky_service::weather_kind::clear},
			{"drizzle", hb::server::sky_service::weather_kind::drizzle},
			{"rain", hb::server::sky_service::weather_kind::rain},
			{"heavy_rain", hb::server::sky_service::weather_kind::heavy_rain},
			{"thunderstorm", hb::server::sky_service::weather_kind::thunderstorm},
		}};

		class cmd_weather final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::string_view word = args.front().text;
				const auto percent = static_cast<double>(number_or(args, 1, default_intensity_percent));
				if (percent > percent_whole)
				{
					return bad_value("weather", "intensity", typed(args, 1));
				}
				const std::optional<std::int64_t> map = context.world.map_of_character(context.character_id);
				for (const auto& [name, kind] : weather_words)
				{
					if (name == word && map.has_value() &&
					    context.world.set_weather(*map, kind, percent / percent_whole))
					{
						return ok("chatcmd.weather.ok", std::string(word));
					}
				}
				return failed("chatcmd.weather.fail");
			}
		};

		class cmd_time final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::int64_t hour = args.front().number;
				if (static_cast<double>(hour) > hours_per_day)
				{
					return bad_value("time", "hour", typed(args, 0));
				}
				context.world.set_time_of_day(static_cast<double>(hour));
				return ok("chatcmd.time.ok", std::to_string(hour));
			}
		};

		class cmd_daylength final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::int64_t minutes = args.front().number;
				if (minutes <= 0 || !context.world.set_day_length(static_cast<double>(minutes)))
				{
					return failed("chatcmd.daylength.fail");
				}
				return ok("chatcmd.daylength.ok", std::to_string(minutes));
			}
		};

		class cmd_timepause final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const bool paused = args.front().number != 0;
				context.world.set_clock_paused(paused);
				return ok(paused ? "chatcmd.timepause.ok.on" : "chatcmd.timepause.ok.off");
			}
		};

		class cmd_respawn final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments) override
			{
				return ok("chatcmd.respawn.ok", std::to_string(context.world.respawn_all()));
			}
		};

		class cmd_spawn final : public cc::chat_command
		{
		public:
			explicit cmd_spawn(const lookups& lookup)
				: m_lookup(lookup)
			{
			}

			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::optional<int> count = as_count(number_or(args, 1, default_count));
				if (!count.has_value())
				{
					return bad_value("spawn", "count", typed(args, 1));
				}
				const std::optional<int> creature = creature_id_of(m_lookup, args.front().text);
				if (!creature.has_value())
				{
					return failed("chatcmd.spawn.fail");
				}
				const int placed = context.world.spawn_creature(context.character_id, *creature, *count, true);
				if (placed <= 0)
				{
					return failed("chatcmd.spawn.fail");
				}
				return ok("chatcmd.spawn.ok", std::to_string(placed));
			}

		private:
			const lookups& m_lookup;
		};

		class cmd_clearcreatures final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments) override
			{
				return ok("chatcmd.clearcreatures.ok", std::to_string(context.world.clear_creatures()));
			}
		};

		class cmd_spawnrate final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::int64_t percent = args.front().number;
				if (!context.world.set_spawn_rate(static_cast<double>(percent)))
				{
					return failed("chatcmd.spawnrate.fail");
				}
				return ok("chatcmd.spawnrate.ok", std::to_string(percent));
			}
		};

		class cmd_god final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::optional<bool> current = context.world.invulnerable_of(context.character_id);
				if (!current.has_value())
				{
					return failed();
				}
				// omitted toggles
				const bool wanted = args.empty() ? !*current : args.front().number != 0;
				if (!context.world.set_invulnerable(context.character_id, wanted))
				{
					return failed();
				}
				return ok(wanted ? "chatcmd.god.ok.on" : "chatcmd.god.ok.off");
			}
		};

		class cmd_heal final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments) override
			{
				if (!context.world.heal(context.character_id))
				{
					return failed("chatcmd.heal.fail");
				}
				return ok("chatcmd.heal.ok");
			}
		};

		class cmd_gold final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::int64_t granted = context.world.give_gold(context.character_id, args.front().number);
				if (granted <= 0)
				{
					return failed("chatcmd.gold.fail");
				}
				return ok("chatcmd.gold.ok", std::to_string(granted));
			}
		};

		class cmd_give final : public cc::chat_command
		{
		public:
			explicit cmd_give(const lookups& lookup)
				: m_lookup(lookup)
			{
			}

			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::optional<int> quantity = as_count(number_or(args, 1, default_count));
				if (!quantity.has_value())
				{
					return bad_value("give", "quantity", typed(args, 1));
				}
				const std::optional<int> item = item_id_of(m_lookup, args.front().text);
				if (!item.has_value() || m_lookup.items.definition_of(*item) == nullptr)
				{
					return failed("chatcmd.give.fail");
				}
				const int granted = context.world.give_item(context.character_id, *item, *quantity);
				if (granted <= 0)
				{
					return failed("chatcmd.give.fail");
				}
				return ok("chatcmd.give.ok", std::to_string(granted));
			}

		private:
			const lookups& m_lookup;
		};

		class cmd_exp final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments args) override
			{
				const std::int64_t amount = args.front().number;
				if (amount > INT_MAX)
				{
					return bad_value("exp", "amount", typed(args, 0));
				}
				if (!context.world.award_experience(context.character_id, static_cast<std::uint64_t>(amount)))
				{
					return failed();
				}
				return ok("chatcmd.exp.ok", std::to_string(amount));
			}
		};

		class cmd_reset final : public cc::chat_command
		{
		public:
			cc::chat_command_result execute(cc::chat_command_context& context, arguments) override
			{
				if (!context.world.reset_character(context.character_id))
				{
					return failed();
				}
				return ok("chatcmd.reset.ok");
			}
		};

		// Adds one class under its row's id; the classes that resolve names take the lookups.
		using factory = void (*)(cc::chat_command_manager&, cc::chat_command_id, const lookups&);

		template <typename command_type>
		void make(cc::chat_command_manager& manager, cc::chat_command_id id, const lookups& lookup)
		{
			if constexpr (std::is_constructible_v<command_type, const lookups&>)
			{
				manager.add<command_type>(id, lookup);
			}
			else
			{
				manager.add<command_type>(id);
			}
		}

		// The class each demo_commands.json row runs, by its invoker; the row's id is the dispatch id.
		constexpr std::array<std::pair<std::string_view, factory>, 14> classes = {{
			{"weather", make<cmd_weather>},
			{"time", make<cmd_time>},
			{"daylength", make<cmd_daylength>},
			{"timepause", make<cmd_timepause>},
			{"respawn", make<cmd_respawn>},
			{"spawn", make<cmd_spawn>},
			{"clearcreatures", make<cmd_clearcreatures>},
			{"spawnrate", make<cmd_spawnrate>},
			{"god", make<cmd_god>},
			{"heal", make<cmd_heal>},
			{"gold", make<cmd_gold>},
			{"give", make<cmd_give>},
			{"exp", make<cmd_exp>},
			{"reset", make<cmd_reset>},
		}};

		[[nodiscard]] factory class_of(std::string_view invoker)
		{
			for (const auto& [name, made] : classes)
			{
				if (name == invoker)
				{
					return made;
				}
			}
			return nullptr;
		}
	}

	bool demo_commands::load(hb::shared::db::database& world)
	{
		const std::optional<std::vector<std::uint8_t>> bytes = hb::demo::vault::read_content(commands_entry);
		if (!bytes)
		{
			return false;
		}
		const nlohmann::json document = nlohmann::json::parse(*bytes);
		// every demo command is a player's: the demo has no roles above player
		const std::uint16_t role = game::player_role_level;
		for (const nlohmann::json& row : document.at("commands"))
		{
			game::chat_command_def command;
			command.id = row.at("id").get<std::uint16_t>();
			command.invoker = row.at("invoker").get<std::string>();
			command.category = game::chat_command_category_of(row.at("category").get<std::uint8_t>());
			command.role_level = role;
			command.description_key = std::string(key_prefix) + command.invoker + ".desc";
			std::uint8_t position = 0;
			for (const nlohmann::json& parameter : row.at("parameters"))
			{
				game::chat_command_parameter_def made;
				made.position = position;
				made.value_kind = static_cast<game::chat_value_kind>(parameter.at("value_kind").get<std::uint8_t>());
				made.is_optional = parameter.at("optional").get<bool>();
				made.role_level = role;
				made.name_key = std::string(key_prefix) + command.invoker + ".param." +
				                parameter.at("name").get<std::string>();
				made.description_key = made.name_key + ".desc";
				made.choices = parameter.value("choices", std::vector<std::string>{});
				command.parameters.push_back(std::move(made));
				++position;
			}
			if (class_of(command.invoker) == nullptr)
			{
				hb::log::error("demo commands: the row '{}' has no command class", command.invoker);
				return false;
			}
			m_rows.push_back(std::move(command));
		}
		if (m_rows.size() != classes.size())
		{
			hb::log::error("demo commands: {} rows for {} command classes", m_rows.size(), classes.size());
			return false;
		}
		for (const auto& [key, text] : document.at("localization").items())
		{
			if (world.insert("localization", {{"key", key},
			                                  {"locale", std::string(localization_locale)},
			                                  {"text", text.get<std::string>()}}) < 0)
			{
				hb::log::error("demo commands: the text '{}' could not be added", key);
				return false;
			}
		}
		return true;
	}

	hb::server::world_runtime::chat_command_extension demo_commands::extension(
		const hb::server::item_service& items, const hb::server::creature_service& creatures)
	{
		m_lookups.emplace(lookups{items, creatures});
		hb::server::world_runtime::chat_command_extension made;
		made.register_commands = [this](cc::chat_command_manager& manager)
		{
			// the demo is for players: hb_world's staff commands never register
			manager.remove(cc::chat_command_id::gm);
			manager.remove(cc::chat_command_id::reload);
			manager.remove(cc::chat_command_id::spawn); // the demo keeps its own id-105 /spawn
			for (const game::chat_command_def& row : m_rows)
			{
				class_of(row.invoker)(manager, static_cast<cc::chat_command_id>(row.id), *m_lookups);
			}
		};
		made.amend_catalog = [this](std::vector<game::chat_command_def>& catalog)
		{
			// the demo is for players: hb_world's staff commands (/gm, /reload) never reach its catalog
			std::erase_if(catalog, [](const game::chat_command_def& row)
			{
				return row.id == static_cast<std::uint16_t>(cc::chat_command_id::gm) ||
				       row.id == static_cast<std::uint16_t>(cc::chat_command_id::reload) ||
				       row.id == static_cast<std::uint16_t>(cc::chat_command_id::spawn);
			});
			catalog.insert(catalog.end(), m_rows.begin(), m_rows.end());
		};
		return made;
	}

} // namespace hb::demo
