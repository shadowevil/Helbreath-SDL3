#include "chat_command_manager.h"

#include "shared/util/log.h"

#include <algorithm>
#include <exception>
#include <limits>
#include <map>
#include <string>
#include <utility>

namespace hb::server::chat_commands
{

	namespace
	{
		using hb::shared::game::chat_command_def;
		using hb::shared::game::chat_command_parameter_def;
		using hb::shared::game::chat_value_kind;

		// a parse notice is {parameter name key, the typed text}: only the text after the key is player input
		constexpr std::size_t notice_echo_from = 1;

		// the columns each read selects, and each column's position in it
		struct command_columns
		{
			static constexpr hb::shared::db::column_index id = 0;
			static constexpr hb::shared::db::column_index invoker = 1;
			static constexpr hb::shared::db::column_index role_level = 2;
			static constexpr hb::shared::db::column_index description_key = 3;
			static constexpr hb::shared::db::column_index category = 4;
		};
		struct parameter_columns
		{
			static constexpr hb::shared::db::column_index command_id = 0;
			static constexpr hb::shared::db::column_index position = 1;
			static constexpr hb::shared::db::column_index value_kind = 2;
			static constexpr hb::shared::db::column_index is_optional = 3;
			static constexpr hb::shared::db::column_index role_level = 4;
			static constexpr hb::shared::db::column_index name_key = 5;
			static constexpr hb::shared::db::column_index description_key = 6;
			static constexpr hb::shared::db::column_index is_value_optional = 7; // HB-0840
			static constexpr hb::shared::db::column_index is_flag_only = 8;
		};

		[[nodiscard]] std::string text_or_empty(const hb::shared::db::row_set::row_view& row,
		                                        hb::shared::db::column_index column)
		{
			if (row.is_null(column))
			{
				return {};
			}
			return row.text(column);
		}

		// Parameters must sit at positions 0..n-1 with known kinds, required plain words before optional ones, a text_rest only
		// last, and no more than a request carries; anything else could not be typed, so the command is dropped.
		[[nodiscard]] bool parameters_well_formed(const chat_command_def& command)
		{
			if (command.parameters.size() > hb::shared::net::chat_command_request::max_arguments)
			{
				return false;
			}
			bool seen_optional = false;
			for (std::size_t at = 0; at < command.parameters.size(); ++at)
			{
				const chat_command_parameter_def& parameter = command.parameters[at];
				const auto kind = static_cast<std::uint8_t>(parameter.value_kind);
				const bool last = at + 1 == command.parameters.size();
				const bool known_kind =
					kind >= hb::shared::game::first_chat_value_kind && kind <= hb::shared::game::last_chat_value_kind;
				const bool rest_misplaced = parameter.value_kind == chat_value_kind::text_rest && !last;
				// HB-0840: only a flagged value parameter may be flag_only or stand without its value
				const bool flag_misused =
					((parameter.flag_only || parameter.value_optional) && parameter.value_kind == chat_value_kind::text_rest) ||
					(parameter.value_optional && parameter.value_kind == chat_value_kind::boolean);
				// HB-0886: the order rule binds only the words a player types plainly; a boolean or flag_only
				// parameter is set by name, so it may sit anywhere (/ban's flags before its required reason)
				const bool plain = parameter.value_kind != chat_value_kind::boolean && !parameter.flag_only;
				if (parameter.position != at || !known_kind || rest_misplaced || flag_misused ||
				    (plain && seen_optional && !parameter.is_optional))
				{
					return false;
				}
				seen_optional = seen_optional || (plain && parameter.is_optional);
			}
			return true;
		}

		[[nodiscard]] bool read_failed(hb::shared::db::database& world)
		{
			return world.last_failure().kind != hb::shared::db::failure_kind::none;
		}
	} // namespace

	std::optional<std::vector<chat_command_def>> chat_command_manager::load_catalog(hb::shared::db::database& world)
	{
		try
		{
			const hb::shared::db::row_set commands =
				world.select_rows("chat_commands", {"id", "invoker", "role_level", "description_key", "category"}, {});
			if (read_failed(world))
			{
				return std::nullopt;
			}
			const hb::shared::db::row_set parameters = world.select_rows(
				"chat_command_parameters",
				{"command_id", "position", "value_kind", "is_optional", "role_level", "name_key", "description_key",
				 "is_value_optional", "is_flag_only"}, {});
			if (read_failed(world))
			{
				return std::nullopt;
			}
			std::map<std::uint16_t, chat_command_def> by_id;
			for (const hb::shared::db::row_set::row_view row : commands)
			{
				chat_command_def command;
				command.id = static_cast<std::uint16_t>(row.int64(command_columns::id));
				command.invoker = row.text(command_columns::invoker);
				command.role_level = static_cast<std::uint16_t>(row.int64(command_columns::role_level));
				command.description_key = row.text(command_columns::description_key);
				const std::int64_t category = row.int64(command_columns::category);
				const bool fits_byte = category >= 0 && category <= std::numeric_limits<std::uint8_t>::max();
				command.category = fits_byte
					? hb::shared::game::chat_command_category_of(static_cast<std::uint8_t>(category))
					: hb::shared::game::chat_command_category::general;
				if (static_cast<std::int64_t>(command.category) != category)
				{
					hb::log::warning("chat command {}: unknown category {}, listed as general", command.id, category);
				}
				by_id.emplace(command.id, std::move(command));
			}
			for (const hb::shared::db::row_set::row_view row : parameters)
			{
				const auto found = by_id.find(static_cast<std::uint16_t>(row.int64(parameter_columns::command_id)));
				if (found == by_id.end())
				{
					continue; // the foreign key forbids it
				}
				chat_command_parameter_def parameter;
				parameter.position = static_cast<std::uint8_t>(row.int64(parameter_columns::position));
				parameter.value_kind = static_cast<chat_value_kind>(row.int64(parameter_columns::value_kind));
				parameter.is_optional = row.int64(parameter_columns::is_optional) != 0;
				parameter.value_optional = row.int64(parameter_columns::is_value_optional) != 0;
				parameter.flag_only = row.int64(parameter_columns::is_flag_only) != 0;
				parameter.role_level = static_cast<std::uint16_t>(row.int64(parameter_columns::role_level));
				parameter.name_key = text_or_empty(row, parameter_columns::name_key);
				parameter.description_key = text_or_empty(row, parameter_columns::description_key);
				found->second.parameters.push_back(std::move(parameter));
			}
			std::vector<chat_command_def> loaded;
			loaded.reserve(by_id.size());
			for (auto& [id, command] : by_id)
			{
				std::ranges::sort(command.parameters,
				                  [](const chat_command_parameter_def& a, const chat_command_parameter_def& b)
				                  { return a.position < b.position; });
				loaded.push_back(std::move(command));
			}
			return loaded;
		}
		catch (const std::exception& failure)
		{
			log::error("chat commands: reading the catalog failed: {}", failure.what());
			return std::nullopt;
		}
	}

	std::optional<std::vector<std::uint16_t>> chat_command_manager::load_role_levels(hb::shared::db::database& world)
	{
		try
		{
			const hb::shared::db::row_set roles = world.select_rows("roles", {"role_level"}, {});
			if (read_failed(world))
			{
				return std::nullopt;
			}
			std::vector<std::uint16_t> levels;
			for (const hb::shared::db::row_set::row_view row : roles)
			{
				levels.push_back(static_cast<std::uint16_t>(row.int64(0)));
			}
			return levels;
		}
		catch (const std::exception& failure)
		{
			log::error("chat commands: reading the roles failed: {}", failure.what());
			return std::nullopt;
		}
	}

	bool chat_command_manager::is_known_role(std::int64_t level) const
	{
		if (level == hb::shared::game::player_role_level)
		{
			return true;
		}
		return std::ranges::any_of(m_role_levels, [level](std::uint16_t known) { return known == level; });
	}

	std::size_t chat_command_manager::link(std::vector<chat_command_def> rows)
	{
		m_live.clear();
		for (chat_command_def& row : rows)
		{
			if (!m_commands.contains(static_cast<chat_command_id>(row.id)))
			{
				log::warning("chat commands: row {} '/{}' has no command class - disabled", row.id, row.invoker);
				continue;
			}
			if (!parameters_well_formed(row))
			{
				log::warning("chat commands: row {} '/{}' has malformed parameters - disabled", row.id, row.invoker);
				continue;
			}
			m_live.push_back(std::move(row));
		}
		for (const auto& [id, command] : m_commands)
		{
			if (find(static_cast<std::uint16_t>(id)) == nullptr)
			{
				log::warning("chat commands: class for id {} has no usable hb_world row - disabled",
				             static_cast<std::uint16_t>(id));
			}
		}
		return m_live.size();
	}

	const chat_command_def* chat_command_manager::find(std::uint16_t id) const
	{
		const auto found = std::ranges::find_if(m_live, [id](const chat_command_def& live) { return live.id == id; });
		if (found == m_live.end())
		{
			return nullptr;
		}
		return &*found;
	}

	chat_command_manager::resolution chat_command_manager::resolve(const hb::shared::net::chat_command_request& request,
	                                                               std::uint16_t role_level) const
	{
		using hb::shared::net::chat_command_notice;
		resolution resolved;
		resolved.reply.command_id = request.command_id;
		resolved.reply.request_id = request.request_id;
		resolved.reply.code = chat_command_notice::unknown_command;
		const chat_command_def* command = find(request.command_id);
		if (command == nullptr)
		{
			return resolved;
		}
		if (command->role_level > role_level)
		{
			// byte for byte the reply above: the caller never learns the command exists
			resolved.reason = chat_command_reason::role_too_low;
			return resolved;
		}
		hb::shared::game::chat_command_parse_result parsed =
			hb::shared::game::validate_chat_command(request.arguments, *command, role_level, resolved.args);
		resolved.reply.code = parsed.code;
		resolved.reply.arguments = std::move(parsed.notice_arguments);
		// HB-0902: after the parameter's name key, a notice argument echoes what the player typed
		for (std::size_t at = notice_echo_from; at < resolved.reply.arguments.size(); ++at)
		{
			resolved.reply.arguments[at] = plain_arg(resolved.reply.arguments[at]);
		}
		switch (parsed.code)
		{
		case chat_command_notice::ok:
			resolved.reason = chat_command_reason::ok;
			break;
		case chat_command_notice::missing_argument:
			resolved.reason = chat_command_reason::missing_argument;
			break;
		case chat_command_notice::bad_value:
			resolved.reason = chat_command_reason::bad_value;
			break;
		case chat_command_notice::too_many_arguments:
			// past the visible count but within the whole list: an argument for a gated parameter
			resolved.reason = request.arguments.size() <= command->parameters.size()
			                      ? chat_command_reason::parameter_gated
			                      : chat_command_reason::too_many_arguments;
			break;
		default:
			resolved.reason = chat_command_reason::command_failed;
			break;
		}
		return resolved;
	}

	chat_command_result chat_command_manager::execute(std::uint16_t id, chat_command_context& context,
	                                                  std::span<const hb::shared::game::parsed_argument> args) const
	{
		const auto found = m_commands.find(static_cast<chat_command_id>(id));
		if (found == m_commands.end() || find(id) == nullptr)
		{
			return chat_command_result{hb::shared::net::chat_command_notice::command_failed, {}};
		}
		return found->second->execute(context, args);
	}

} // namespace hb::server::chat_commands
