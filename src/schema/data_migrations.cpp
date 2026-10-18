#include "schema/data_migrations.h"

#include "shared/util/log.h"

#include <schemata/core/error.h>
#include <schemata/sql/dialect.h>

#include <system_error>

namespace hb::shared::schema
{

	std::filesystem::path migrations_dir(const std::filesystem::path& assets_root, hb::shared::db::schema_kind kind)
	{
		return assets_root / db_subdir / hb::shared::db::database_key(kind) / data_subdir;
	}

	bool collect_data_migrations(const std::filesystem::path& assets_root, hb::shared::db::schema_kind kind,
	                             const std::string& schema_name, schemata::DirectoryListing& out)
	{
		out = {};
		const std::filesystem::path directory = migrations_dir(assets_root, kind);
		std::error_code ec;
		if (!std::filesystem::is_directory(directory, ec))
		{
			// A deployment fault, or a kind that ships no data of its own; never a refusal.
			log::warning("{}: data migrations directory not found: {} (none applied)", schema_name,
			             directory.generic_string());
			return true;
		}

		schemata::DirectoryOptions options;
		options.note_directive = std::string(release_directive);
		options.default_phase = schemata::MigrationPhase::after_schema;
		// Not schemata's own hash: every history row was recorded with the standard FNV-1a 64.
		options.hash = schemata::FileHash::fnv1a64;
		try
		{
			out = schemata::list_migration_directory(directory, schemata::Dialect::mysql, options);
		}
		catch (const schemata::error& failure)
		{
			// A bad name, a duplicate number, an unknown phase, a directive given twice: schemata names the file.
			log::error("{}: data migrations in {} refused - {}", schema_name, directory.generic_string(),
			           failure.what());
			out = {};
			return false;
		}

		for (schemata::Migration& migration : out.migrations)
		{
			// `any` would run a seed before the schema pass on a new database: before_schema and after_columns (the
			// backfill between a new column and its constraints, R46) are the phase lines.
			if (migration.phase == schemata::MigrationPhase::any)
			{
				log::error("{}: data migration {} declares \"-- phase: any\" - the phase lines are "
				           "\"-- phase: before_schema\" and \"-- phase: after_columns\" ({})",
				           schema_name, migration.id, migration.origin);
				out = {};
				return false;
			}
			if (migration.note.empty())
			{
				log::warning("{}: data migration {} declares no \"-- {}:\" header - recorded as {}", schema_name,
				             migration.id, release_directive, unspecified_release);
				migration.note = std::string(unspecified_release);
			}
		}
		return true;
	}

} // namespace hb::shared::schema
