#pragma once

#include <filesystem>
#include <string_view>

namespace hb::shared::db
{

// Versioned .sql migrations live under <assets_dir>/db/<database_key>/ as files named
// NNNN_<description>.sql, applied in version order by database::open. This is the single
// shared place that knows the on-disk layout, so every process that opens a database
// migrates it identically (design/decisions.md, server data architecture).
[[nodiscard]] std::filesystem::path migrations_dir(const std::filesystem::path& assets_dir,
                                                   std::string_view database_key);

} // namespace hb::shared::db
