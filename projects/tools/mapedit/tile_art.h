#pragma once

#include "shared/game/pak.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <vector>

namespace hb::tools::mapedit
{

// Average color of one frame - the pixel the far-zoom overview uses for a whole tile.
struct tile_color
{
	std::uint8_t r = 0;
	std::uint8_t g = 0;
	std::uint8_t b = 0;
	bool valid = false;
};

// Serves tile/object art straight from the original sprite paks (dev tool input; the
// rebuilt tile paks replace this source once assetc produces them). A tile id from the
// .amd data maps to one pak sprite via the registry table verified from the original
// client (docs/analysis/refined/asset-formats.md, section 1.3); each sprite is one
// sheet texture plus its frame rectangles.
class tile_art
{
public:
	struct sheet
	{
		SDL_Texture* texture = nullptr; // owned; destroyed with the renderer's lifetime
		std::vector<hb::shared::pak::sprite_frame> frames;
		int width = 0;
		int height = 0;
	};

	tile_art(SDL_Renderer& renderer, std::filesystem::path sprites_directory);
	~tile_art();

	tile_art(const tile_art&) = delete;
	tile_art& operator=(const tile_art&) = delete;

	// keyed = true bakes the original engine's first-pixel colorkey to transparency
	// (object/tree layer); keyed = false is the opaque floor variant. Returns nullptr
	// when the id has no registered art or its pak failed to load (logged once).
	const sheet* get_sheet(std::uint16_t tile_id, bool keyed);

	// Per-frame average color for overview rendering; keyed variants ignore key pixels.
	tile_color average_color(std::uint16_t tile_id, std::uint16_t frame, bool keyed);

private:
	struct loaded_sprite
	{
		bool failed = false;
		std::vector<std::uint8_t> pixels; // RGBA sheet, kept for keyed bake + averages
		int width = 0;
		int height = 0;
		std::vector<hb::shared::pak::sprite_frame> frames;
		std::unique_ptr<sheet> opaque;
		std::unique_ptr<sheet> keyed;
		std::vector<tile_color> opaque_averages; // per frame, computed lazily
		std::vector<tile_color> keyed_averages;
	};

	loaded_sprite* load_sprite(std::uint16_t tile_id);
	sheet* build_sheet(loaded_sprite& source, bool keyed);

	SDL_Renderer& m_renderer;
	std::filesystem::path m_sprites_directory;
	std::unordered_map<std::uint16_t, loaded_sprite> m_sprites;
	std::unordered_map<std::string, hb::shared::pak::pak_file> m_pak_cache;
};

} // namespace hb::tools::mapedit
