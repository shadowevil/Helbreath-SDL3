#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace hb::tools::mapedit
{

// Native Windows selection dialogs, isolated here as the editor's only Windows-proprietary
// surface (a dev tool runs Windows-only for now; everything else stays on SDL3/std).

// Opens the standard "select folder" dialog. Returns the chosen folder, or nullopt if the
// user cancelled or the dialog failed.
[[nodiscard]] std::optional<std::filesystem::path> pick_folder(const std::string& title);

// Opens the standard "save file" dialog seeded with default_name. Returns the chosen path,
// or nullopt on cancel/failure.
[[nodiscard]] std::optional<std::filesystem::path> pick_save_file(const std::string& title,
                                                                  const std::string& default_name);

} // namespace hb::tools::mapedit
