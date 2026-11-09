#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace hb::client
{

	class asset_archives;

	// A sheet's `data/frames/<group>_<NN>.json` manifest, read ONCE at load: frame name -> frame index (a range
	// part is named "<range>.<part>", e.g. "frame.tl"). Code asks by name at setup and keeps the integer index;
	// the name never reaches the per-frame path (HB-0712).
	// Only status_icons and the HUD bar read manifests so far; mastery_icons, cursor and npc_portraits keep their
	// hand-written enums until they move over.
	class frame_manifest
	{
	public:
		// false (logged) when the entry is absent or malformed; the manifest then resolves nothing
		[[nodiscard]] bool load(const asset_archives& archives, std::string_view entry_path);

		// quiet lookup: nullopt for an unknown name
		[[nodiscard]] std::optional<std::size_t> find(std::string_view name) const;

		// find() that logs an unknown name once and returns nullopt, so a bad name draws nothing and never crashes
		[[nodiscard]] std::optional<std::size_t> resolve(std::string_view name) const;

		[[nodiscard]] std::size_t size() const { return m_indices.size(); }

	private:
		struct name_hash
		{
			using is_transparent = void;
			[[nodiscard]] std::size_t operator()(std::string_view text) const
			{
				return std::hash<std::string_view>{}(text);
			}
		};

		std::string m_path;
		std::unordered_map<std::string, std::size_t, name_hash, std::equal_to<>> m_indices;
		mutable std::unordered_set<std::string> m_reported;
	};

} // namespace hb::client
