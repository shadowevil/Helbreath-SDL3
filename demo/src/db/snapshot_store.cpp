#include "snapshot_store.h"

#include "shared/util/log.h"
#include "vault/vault.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace hb::demo::db
{

	namespace
	{
		namespace sdb = hb::shared::db;

		constexpr std::string_view snapshot_entry = "snapshot.json"; // in the vault's content.hba
		// base64: 6 bits per character, 4 characters per 3 bytes, '=' pads
		constexpr int base64_bits = 6;
		constexpr int bits_per_byte = 8;
		constexpr unsigned byte_mask = 0xFF;
		constexpr char base64_pad = '=';
		constexpr std::string_view base64_alphabet =
			"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

		[[nodiscard]] std::vector<std::uint8_t> from_base64(std::string_view text)
		{
			std::vector<std::uint8_t> bytes;
			unsigned buffer = 0;
			int bits = 0;
			for (const char c : text)
			{
				if (c == base64_pad)
				{
					break;
				}
				const std::size_t at = base64_alphabet.find(c);
				if (at == std::string_view::npos)
				{
					continue; // line breaks the server may insert
				}
				buffer = (buffer << base64_bits) | static_cast<unsigned>(at);
				bits += base64_bits;
				if (bits >= bits_per_byte)
				{
					bits -= bits_per_byte;
					bytes.push_back(static_cast<std::uint8_t>((buffer >> bits) & byte_mask));
				}
			}
			return bytes;
		}

		[[nodiscard]] cell_type type_named(const std::string& name)
		{
			if (name == "int64")
			{
				return cell_type::int64;
			}
			if (name == "real")
			{
				return cell_type::real;
			}
			if (name == "blob")
			{
				return cell_type::blob;
			}
			if (name == "text")
			{
				return cell_type::text;
			}
			throw std::runtime_error("snapshot: unknown cell type '" + name + "'");
		}

		// One baked cell as the facade types it.
		[[nodiscard]] sdb::value cell_of(const nlohmann::json& baked, cell_type type)
		{
			if (baked.is_null())
			{
				return nullptr;
			}
			switch (type)
			{
			case cell_type::int64:
				if (baked.is_boolean())
				{
					return static_cast<std::int64_t>(baked.get<bool>() ? 1 : 0);
				}
				if (baked.is_string())
				{
					return static_cast<std::int64_t>(std::stoll(baked.get<std::string>()));
				}
				return baked.get<std::int64_t>();
			case cell_type::real:
				if (baked.is_string())
				{
					return std::stod(baked.get<std::string>());
				}
				return baked.get<double>();
			case cell_type::blob:
				return from_base64(baked.get<std::string>());
			case cell_type::text:
				if (baked.is_string())
				{
					return baked.get<std::string>();
				}
				return baked.dump();
			}
			return nullptr;
		}

		[[nodiscard]] std::size_t slot_of(sdb::schema_kind kind)
		{
			return static_cast<std::size_t>(kind);
		}

		[[nodiscard]] std::optional<sdb::schema_kind> kind_named(std::string_view key)
		{
			for (const sdb::schema_kind kind : {sdb::schema_kind::world, sdb::schema_kind::gamedata, sdb::schema_kind::player})
			{
				if (sdb::database_key(kind) == key)
				{
					return kind;
				}
			}
			return std::nullopt;
		}

		[[nodiscard]] int compare_cells(const sdb::value& a, const sdb::value& b)
		{
			const bool a_null = std::holds_alternative<std::nullptr_t>(a);
			const bool b_null = std::holds_alternative<std::nullptr_t>(b);
			if (a_null || b_null)
			{
				return a_null == b_null ? 0 : (a_null ? -1 : 1);
			}
			const auto number = [](const sdb::value& v) -> std::optional<double>
			{
				if (const auto* whole = std::get_if<std::int64_t>(&v))
				{
					return static_cast<double>(*whole);
				}
				if (const auto* real = std::get_if<double>(&v))
				{
					return *real;
				}
				return std::nullopt;
			};
			if (std::holds_alternative<std::int64_t>(a) && std::holds_alternative<std::int64_t>(b))
			{
				const std::int64_t x = std::get<std::int64_t>(a);
				const std::int64_t y = std::get<std::int64_t>(b);
				return x < y ? -1 : (x > y ? 1 : 0);
			}
			if (const auto x = number(a))
			{
				if (const auto y = number(b))
				{
					return *x < *y ? -1 : (*x > *y ? 1 : 0);
				}
			}
			if (const auto* x = std::get_if<std::string>(&a))
			{
				if (const auto* y = std::get_if<std::string>(&b))
				{
					for (std::size_t i = 0; i < x->size() && i < y->size(); ++i)
					{
						const int cx = std::tolower(static_cast<unsigned char>((*x)[i]));
						const int cy = std::tolower(static_cast<unsigned char>((*y)[i]));
						if (cx != cy)
						{
							return cx < cy ? -1 : 1;
						}
					}
					return x->size() < y->size() ? -1 : (x->size() > y->size() ? 1 : 0);
				}
			}
			if (const auto* x = std::get_if<std::vector<std::uint8_t>>(&a))
			{
				if (const auto* y = std::get_if<std::vector<std::uint8_t>>(&b))
				{
					return *x < *y ? -1 : (*y < *x ? 1 : 0);
				}
			}
			// different kinds: order by the variant's index, as a stable tie-break
			return a.index() < b.index() ? -1 : (a.index() > b.index() ? 1 : 0);
		}

		[[nodiscard]] bool primary_less(const snapshot_table& table, const stored_row& a, const stored_row& b)
		{
			for (const std::size_t column : table.primary_key)
			{
				const int order = compare_cells(a[column], b[column]);
				if (order != 0)
				{
					return order < 0;
				}
			}
			return false;
		}

		[[nodiscard]] bool same_key(const stored_row& a, const stored_row& b, const std::vector<std::size_t>& key)
		{
			return !key.empty() && std::ranges::all_of(key, [&](std::size_t column)
			                                           { return compare_cells(a[column], b[column]) == 0 &&
			                                                    !std::holds_alternative<std::nullptr_t>(a[column]); });
		}

		[[nodiscard]] snapshot_table table_of(const nlohmann::json& baked)
		{
			snapshot_table table;
			table.name = baked.at("name").get<std::string>();
			for (const nlohmann::json& column : baked.at("columns"))
			{
				if (column.at("auto_increment").get<bool>())
				{
					table.auto_column = table.columns.size();
				}
				table.columns.push_back(column.at("name").get<std::string>());
				table.types.push_back(type_named(column.at("type").get<std::string>()));
				table.defaults.push_back(column.contains("default") ? cell_of(column.at("default"), table.types.back())
				                                                    : sdb::value{nullptr});
				table.default_is_expression.push_back(column.contains("default_expression"));
			}
			const auto position = [&table](const nlohmann::json& name)
			{
				const std::optional<std::size_t> at = table.find_column(name.get<std::string>());
				if (!at)
				{
					throw std::runtime_error("snapshot: a key names a column " + table.name + " lacks");
				}
				return *at;
			};
			for (const nlohmann::json& name : baked.at("primary_key"))
			{
				table.primary_key.push_back(position(name));
			}
			for (const nlohmann::json& key : baked.at("unique_keys"))
			{
				std::vector<std::size_t>& columns = table.unique_keys.emplace_back();
				for (const nlohmann::json& name : key)
				{
					columns.push_back(position(name));
				}
			}
			for (const nlohmann::json& row : baked.at("rows"))
			{
				stored_row& cells = table.rows.emplace_back();
				cells.reserve(table.columns.size());
				for (std::size_t c = 0; c < table.columns.size(); ++c)
				{
					cells.push_back(cell_of(row.at(c), table.types[c]));
				}
			}
			std::ranges::stable_sort(table.rows, [&table](const stored_row& a, const stored_row& b)
			                         { return primary_less(table, a, b); });
			if (table.auto_column)
			{
				for (const stored_row& row : table.rows)
				{
					if (const auto* whole = std::get_if<std::int64_t>(&row[*table.auto_column]))
					{
						table.next_auto_value = std::max(table.next_auto_value, *whole + 1);
					}
				}
			}
			return table;
		}

	}

	std::optional<std::size_t> snapshot_table::find_column(std::string_view name) const
	{
		for (std::size_t at = 0; at < columns.size(); ++at)
		{
			if (same_ascii(columns[at], name))
			{
				return at;
			}
		}
		return std::nullopt;
	}

	std::vector<stored_row>::iterator snapshot_table::position_for(const stored_row& row)
	{
		return std::ranges::lower_bound(rows, row, [this](const stored_row& a, const stored_row& b)
		                                { return primary_less(*this, a, b); });
	}

	bool snapshot_table::collides(const stored_row& row, const stored_row* self) const
	{
		return std::ranges::any_of(rows, [&](const stored_row& stored)
		{
			return &stored != self && (same_key(stored, row, primary_key) ||
			                           std::ranges::any_of(unique_keys, [&](const std::vector<std::size_t>& unique)
			                                               { return same_key(stored, row, unique); }));
		});
	}

	bool same_ascii(std::string_view a, std::string_view b)
	{
		return std::ranges::equal(a, b, [](char x, char y)
		                          { return std::tolower(static_cast<unsigned char>(x)) ==
		                                   std::tolower(static_cast<unsigned char>(y)); });
	}

	bool cells_equal(const sdb::value& a, const sdb::value& b)
	{
		if (std::holds_alternative<std::nullptr_t>(a) || std::holds_alternative<std::nullptr_t>(b))
		{
			return false; // `= NULL` matches nothing
		}
		return compare_cells(a, b) == 0;
	}

	snapshot_store& snapshot_store::instance()
	{
		static snapshot_store store;
		return store;
	}

	bool snapshot_store::load()
	{
		std::lock_guard lock(m_mutex);
		if (m_attempted)
		{
			return m_loaded;
		}
		m_attempted = true;
		try
		{
			const std::optional<std::vector<std::uint8_t>> bytes = hb::demo::vault::read_content(snapshot_entry);
			if (!bytes)
			{
				return false;
			}
			const nlohmann::json root = nlohmann::json::parse(*bytes);
			std::size_t tables = 0;
			std::size_t rows = 0;
			for (const auto& [key, baked] : root.at("schemas").items())
			{
				const std::optional<sdb::schema_kind> kind = kind_named(key);
				if (!kind)
				{
					continue;
				}
				snapshot_schema& schema = m_schemas[slot_of(*kind)];
				schema.name = baked.at("name").get<std::string>();
				for (const nlohmann::json& id : baked.at("applied_data_migrations"))
				{
					schema.applied_data_migrations.push_back(id.get<std::string>());
				}
				for (const nlohmann::json& table : baked.at("tables"))
				{
					snapshot_table loaded = table_of(table);
					rows += loaded.rows.size();
					++tables;
					std::string name = loaded.name;
					schema.tables.emplace(std::move(name), std::move(loaded));
				}
			}
			m_loaded = true;
			hb::log::info("snapshot: {} tables, {} rows from {}", tables, rows, snapshot_entry);
		}
		catch (const std::exception& error)
		{
			hb::log::error("snapshot: {} is unreadable: {}", snapshot_entry, error.what());
			m_loaded = false;
		}
		return m_loaded;
	}

	snapshot_schema* snapshot_store::schema(sdb::schema_kind kind)
	{
		return m_loaded ? &m_schemas[slot_of(kind)] : nullptr;
	}

} // namespace hb::demo::db
