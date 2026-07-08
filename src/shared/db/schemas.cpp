#include "shared/db/schemas.h"

namespace hb::shared::db
{

namespace
{
// Subdirectory under the assets root that holds the per-database migration folders.
constexpr std::string_view db_subdir = "db";
} // namespace

std::filesystem::path migrations_dir(const std::filesystem::path& assets_dir,
                                     std::string_view database_key)
{
	return assets_dir / db_subdir / database_key;
}

} // namespace hb::shared::db
