#include "schema/data_migrations.h"

#include "shared/util/log.h"

#include <schemata/sql/dialect.h>
#include <schemata/sql/script.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <format>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace hb::shared::schema
{
	namespace
	{
		constexpr std::string_view db_subdir = "db";
		constexpr std::string_view data_subdir = "data";
		constexpr std::string_view migration_extension = ".sql";

		// The NNNN prefix every migration file name carries.
		constexpr std::size_t version_prefix_digits = 4;

		// The last legacy schema version each schema reached before the chain was retired. Frozen.
		constexpr int world_baseline = 118;
		constexpr int gamedata_baseline = 8;
		constexpr int player_baseline = 13;

		// What a migration's leading comment block declares.
		struct migration_header
		{
			std::string release_version{unspecified_release};
			bool baseline = false;
			bool before_schema = false;
			// A phase line naming anything but before_schema - refused, never guessed.
			std::string bad_phase;
		};

		struct migration_file
		{
			std::string id;          // the file stem, e.g. "0004_seed_world_content" - schemata's id
			std::string description; // the text after the NNNN_ prefix
			std::filesystem::path path;
			migration_header header;
		};

		std::string_view trim(std::string_view text)
		{
			constexpr std::string_view blanks = " \t\r";
			const std::size_t first = text.find_first_not_of(blanks);
			if (first == std::string_view::npos)
			{
				return {};
			}
			return text.substr(first, text.find_last_not_of(blanks) - first + 1);
		}

		// Reads the header block - every line up to the first that is neither blank nor a "--" comment -
		// without reading the rest of the file. False when the file cannot be opened.
		bool read_header(const std::filesystem::path& path, migration_header& header)
		{
			std::ifstream file(path, std::ios::binary);
			if (!file.is_open())
			{
				return false;
			}
			bool release_found = false;
			std::string text;
			while (std::getline(file, text))
			{
				const std::string_view line = trim(text);
				if (line == baseline_marker)
				{
					header.baseline = true;
				}
				else if (line.starts_with(release_marker))
				{
					const std::string_view declared = trim(line.substr(release_marker.size()));
					if (!declared.empty() && !release_found)
					{
						header.release_version = std::string(declared);
						release_found = true;
					}
				}
				else if (line.starts_with(phase_marker))
				{
					const std::string_view declared = trim(line.substr(phase_marker.size()));
					if (declared == before_schema_phase)
					{
						header.before_schema = true;
					}
					else
					{
						header.bad_phase = std::string(declared);
					}
				}
				else if (!line.empty() && !line.starts_with("--"))
				{
					break; // past the header block - the statements have started
				}
			}
			return true;
		}

		// ONE BLOCK READ in binary mode, so the bytes - and every checksum taken of them - are the file's.
		bool read_file(const std::filesystem::path& path, std::string& out)
		{
			std::ifstream file(path, std::ios::binary | std::ios::ate);
			if (!file.is_open())
			{
				return false;
			}
			const std::streamoff size = file.tellg();
			if (size < 0)
			{
				return false;
			}
			out.resize(static_cast<std::size_t>(size));
			if (size == 0)
			{
				return true;
			}
			file.seekg(0);
			file.read(out.data(), size);
			// A short read means the file changed under us or the device failed; either way `out` is not
			// the file, and a partial migration must never be run.
			return file.gcount() == size;
		}

		// "0004_seed_world_content" into its parts. False when the stem has no NNNN_ prefix.
		bool parse_migration_stem(const std::string& stem, migration_file& out)
		{
			if (stem.size() <= version_prefix_digits || stem[version_prefix_digits] != '_')
			{
				return false;
			}
			for (std::size_t i = 0; i < version_prefix_digits; ++i)
			{
				if (std::isdigit(static_cast<unsigned char>(stem[i])) == 0)
				{
					return false;
				}
			}
			out.id = stem;
			out.description = stem.substr(version_prefix_digits + 1);
			return true;
		}

		// Reads and splits one migration file for schemata - called by schemata only when the migration
		// has to run. The bytes must still be the ones hashed at boot: a file changed in between is refused
		// rather than run as something the history does not describe.
		std::vector<std::string> load_statements(const std::filesystem::path& path, const std::string& expected)
		{
			std::string content;
			if (!read_file(path, content))
			{
				throw std::runtime_error(std::format("cannot read data migration {}", path.generic_string()));
			}
			if (content_checksum(content) != expected)
			{
				throw std::runtime_error(
					std::format("data migration {} changed on disk while the server was starting", path.generic_string()));
			}
			std::vector<std::string> statements = schemata::split_script(content, schemata::Dialect::mysql);
			if (statements.empty())
			{
				throw std::runtime_error(std::format("data migration {} holds no statements", path.generic_string()));
			}
			return statements;
		}
	} // namespace

	std::filesystem::path migrations_dir(const std::filesystem::path& assets_root, hb::shared::db::schema_kind kind)
	{
		return assets_root / db_subdir / hb::shared::db::database_key(kind) / data_subdir;
	}

	int legacy_schema_baseline(hb::shared::db::schema_kind kind)
	{
		switch (kind)
		{
		case hb::shared::db::schema_kind::world:
			return world_baseline;
		case hb::shared::db::schema_kind::gamedata:
			return gamedata_baseline;
		case hb::shared::db::schema_kind::player:
			return player_baseline;
		}
		return 0;
	}

	std::string content_checksum(std::string_view data)
	{
		constexpr std::uint64_t offset_basis = 14695981039346656037ULL;
		constexpr std::uint64_t prime = 1099511628211ULL;

		std::uint64_t hash = offset_basis;
		for (const char c : data)
		{
			hash ^= static_cast<std::uint64_t>(static_cast<std::uint8_t>(c));
			hash *= prime;
		}
		return std::format("{:016x}", hash);
	}

	bool collect_data_migrations(const std::filesystem::path& assets_root, hb::shared::db::schema_kind kind,
	                             const std::string& schema_name, std::vector<schemata::Migration>& out)
	{
		out.clear();
		const std::filesystem::path directory = migrations_dir(assets_root, kind);
		std::error_code ec;
		if (!std::filesystem::is_directory(directory, ec))
		{
			// A deployment fault, or a kind that ships no data of its own; never a refusal.
			log::warning("{}: data migrations directory not found: {} (none applied)", schema_name,
			             directory.generic_string());
			return true;
		}

		std::vector<migration_file> found;
		for (const auto& entry : std::filesystem::directory_iterator(directory, ec))
		{
			if (!entry.is_regular_file())
			{
				continue;
			}
			std::string extension = entry.path().extension().string();
			std::ranges::transform(extension, extension.begin(),
			                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (extension != migration_extension)
			{
				continue;
			}
			migration_file step;
			if (!parse_migration_stem(entry.path().stem().string(), step))
			{
				log::warning("{}: skipping data migration without a NNNN_ prefix: {}", schema_name,
				             entry.path().filename().string());
				continue;
			}
			step.path = std::filesystem::absolute(entry.path(), ec);
			found.push_back(std::move(step));
		}
		if (ec)
		{
			log::error("{}: cannot list {}: {}", schema_name, directory.generic_string(), ec.message());
			return false;
		}

		// Schemata orders ids AS TEXT, which the fixed four-digit prefix makes numeric order.
		std::ranges::sort(found, {}, &migration_file::id);

		std::unordered_set<std::string> prefixes;
		std::size_t newest_baseline = 0;
		for (std::size_t at = 0; at < found.size(); ++at)
		{
			migration_file& step = found[at];
			if (!prefixes.insert(step.id.substr(0, version_prefix_digits)).second)
			{
				log::error("{}: two data migrations share the version prefix {} (second is {})", schema_name,
				           step.id.substr(0, version_prefix_digits), step.id);
				return false;
			}
			if (!read_header(step.path, step.header))
			{
				log::error("{}: cannot read data migration {}", schema_name, step.path.generic_string());
				return false;
			}
			if (!step.header.bad_phase.empty())
			{
				log::error("{}: data migration {} declares \"{} {}\" - the only phase line is \"{} {}\"", schema_name,
				           step.id, phase_marker, step.header.bad_phase, phase_marker, before_schema_phase);
				return false;
			}
			if (step.header.release_version == unspecified_release)
			{
				log::warning("{}: data migration {} declares no \"{}\" header - recorded as {}", schema_name, step.id,
				             release_marker, unspecified_release);
			}
			if (step.header.baseline)
			{
				newest_baseline = at;
			}
		}
		if (newest_baseline > 0)
		{
			log::debug("{}: {} is a baseline - {} older data migration(s) superseded and not handed over",
			           schema_name, found[newest_baseline].id, newest_baseline);
		}

		for (std::size_t at = newest_baseline; at < found.size(); ++at)
		{
			const migration_file& step = found[at];
			std::string content;
			if (!read_file(step.path, content))
			{
				log::error("{}: cannot read data migration {}", schema_name, step.path.generic_string());
				return false;
			}

			schemata::Migration migration;
			migration.id = step.id;
			migration.description = std::format("{} (release {})", step.description, step.header.release_version);
			migration.origin = step.path.generic_string();
			migration.note = step.header.release_version;
			migration.phase = step.header.before_schema ? schemata::MigrationPhase::before_schema
			                                            : schemata::MigrationPhase::after_schema;
			migration.content_hash = content_checksum(content);
			migration.load_statements = [path = step.path, expected = migration.content_hash]()
			{ return load_statements(path, expected); };
			out.push_back(std::move(migration));
		}
		return true;
	}

} // namespace hb::shared::schema
