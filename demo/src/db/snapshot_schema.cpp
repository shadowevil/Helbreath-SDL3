#include "snapshot_store.h"

#include "schema/schema.h"
#include "shared/db/connection.h"

// Stands in for the two hb_schema calls the world runtime makes (HB-0568). The snapshot is already the ensured schema,
// so a second connection attaches as the first did, and no data migration is ever pending.

namespace hb::shared::schema
{

	bool attach_ensured(hb::shared::db::connection& secondary)
	{
		return secondary.is_open();
	}

	bool apply_pending_data_migrations(hb::shared::db::connection& shared, hb::shared::db::schema_kind kind,
	                                   const std::filesystem::path& assets_root, std::string& report,
	                                   std::size_t* applied_count)
	{
		(void)shared;
		(void)kind;
		(void)assets_root;
		report = "none pending (demo snapshot)";
		if (applied_count != nullptr)
		{
			*applied_count = 0;
		}
		return true;
	}

} // namespace hb::shared::schema
