#include "loading_screen.h"

#include "asset_ids.h"
#include "item_catalog.h"
#include "lang.h"
#include "main_menu_screen.h"
#include "screen_manager.h"
#include "shadow.h" // shadow_caster (preloaded object shadows)

#include "shared/game/pak.h"
#include "shared/game/version.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

namespace hb::client
{
namespace
{

constexpr color background_color{0, 0, 0, 255};
constexpr int view_width = 640;
constexpr int view_height = 480;

// the bar is drawn at its ACTUAL pixel size (never scaled - it is the moving progress bar), centered
// horizontally, sitting a fixed margin above the screen bottom
constexpr int bar_bottom_margin = 25;
constexpr int text_gap = 6; // gap between the "Loading..." line and the bar above it

// the red fill frame is cropped to its colored pixels in the recipe (loading_bar fill crop origin
// 35,10), so the client draws it at this offset inside the empty frame to seat it in the inner well.
// The bar art is baked at 75%, so the well offset is 0.75 * (35,10) ~= (26,8).
constexpr int bar_fill_offset_x = 26;
constexpr int bar_fill_offset_y = 8;

// the bar sweeps to full over this, THEN the one-shot bulk preload runs (blocking) and the screen advances.
// It gives the loading UI a moment to draw before the blocking decode, so the screen never flashes black; the
// real cost is the preload itself, not a fake timer (this replaced a hardcoded 3s "demo fill" wait).
constexpr double bar_reveal_seconds = 0.4;

constexpr color loading_text_color{236, 226, 206, 255};
constexpr color loading_text_shadow{12, 10, 8, 255};
constexpr color version_color{140, 150, 165, 255};
constexpr int version_x = 8;
constexpr int version_y = 460;

// the stepped status labels (lang ids), shown after "Loading... " as the bar fills; all user-facing
// text lives in lang.json
constexpr std::array<std::string_view, 4> loading_steps{
	"loading.step_data", "loading.step_maps", "loading.step_sprites", "loading.step_ready"};

} // namespace

void loading_screen::update(double step_seconds)
{
	m_elapsed += step_seconds;
	if (m_preloaded)
	{
		return; // the bulk load already ran and queued the screen change; nothing left to do
	}
	// let the bar animate (and the loading UI draw) briefly before the blocking bulk load, so the screen is
	// visibly "loading" while the decode runs rather than flashing.
	if (m_elapsed < bar_reveal_seconds)
	{
		return;
	}
	m_preloaded = true;

	// ONE-SHOT bulk preload. (1) verify the item catalog is renderable (frame indices within the atlas, model
	// paks present). (2) decode + GPU-upload the GLOBAL static-map object art (objects.pak sprites + their
	// projected shadows) into the session-scoped collections, so the FIRST map enter and EVERY teleport skip
	// that ~1s+ object decode - objects.pak is one map-independent file, loaded here exactly once per session.
	const std::filesystem::path sprites = m_context.asset_root / "sprites";
	m_assets_ready = item_catalog::verify(sprites / "item_atlases.pak", sprites / "items");
	const std::filesystem::path objects_pak = sprites / "objects.pak";
	if (!m_context.object_shadows.is_loaded())
	{
		static_cast<void>(m_context.object_sprites.load_pak(m_context.target, objects_pak));
		static_cast<void>(m_context.object_shadows.load(objects_pak));
	}
	log::info("loading: preloaded object art (assets_ready={})", m_assets_ready);

	m_context.manager.set_screen<main_menu_screen>();
}

void loading_screen::render(renderer& target)
{
	target.clear(background_color);

	const float fraction = static_cast<float>(std::clamp(m_elapsed / bar_reveal_seconds, 0.0, 1.0));

	// backdrop: the gate-menu background, then the bottom darkening flush to the screen bottom (behind
	// the bar and the status text)
	sprite& backdrop = m_context.ui_screens[ui_screens::menu_backdrop];
	// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
	backdrop.draw_screen_cover(target, ui_screens::menu_backdrop_background);
	// the bottom darkening stretched across the FULL window width, flush to the bottom (output space), so
	// it matches the widescreen backdrop rather than only darkening the centered 4:3 region
	int out_w = 0, out_h = 0;
	target.get_output_size(out_w, out_h);
	const hb::shared::pak::sprite_frame darkening = backdrop.get_frame(ui_screens::menu_backdrop_darkening);
	const int dark_h = static_cast<int>(static_cast<float>(darkening.logical_height())
	                                        * (static_cast<float>(out_h) / static_cast<float>(view_height))
	                                    + 0.5f);
	target.begin_overlay();
	backdrop.draw_scaled(target, ui_screens::menu_backdrop_darkening, rect{0, out_h - dark_h, out_w, dark_h});
	target.end_overlay();

	// the loading bar at its true pixel size (never scaled), centered, a fixed margin off the bottom:
	// the empty frame, then the width-clipped red fill, then the gloss on top
	sprite& bar = m_context.ui_widgets[ui_widgets::loading_bar];
	const hb::shared::pak::sprite_frame empty = bar.get_frame(ui_widgets::loading_bar_empty);
	const int bar_x = (target.ui_width() - empty.logical_width()) / 2; // centre on the window
	const int bar_y = view_height - bar_bottom_margin - empty.logical_height();
	bar.draw(target, ui_widgets::loading_bar_empty, bar_x, bar_y);

	// the fill is cropped to its colored pixels (transparent padding trimmed in the recipe), so it is
	// seated at the red well's offset inside the empty frame and width-clipped to progress - revealing
	// red from its first pixel with no dead zone
	const hb::shared::pak::sprite_frame fill = bar.get_frame(ui_widgets::loading_bar_fill);
	const int fill_width = static_cast<int>(static_cast<float>(fill.logical_width()) * fraction + 0.5f);
	bar.draw_partial_width(target, ui_widgets::loading_bar_fill, bar_x + bar_fill_offset_x,
	                       bar_y + bar_fill_offset_y, fill_width);

	bar.draw(target, ui_widgets::loading_bar_gloss, bar_x, bar_y);

	// "Loading... <step>" centered just above the bar; the prefix and every step label come from lang.json
	const std::size_t step = std::min(static_cast<std::size_t>(fraction * static_cast<float>(loading_steps.size())),
	                                  loading_steps.size() - 1);
	const std::string status = std::format("{} {}", lang::get("loading.title"), lang::get(loading_steps[step]));
	const int text_x = (target.ui_width() - m_context.font_regular.measure_text(status)) / 2; // centre on the window
	const int text_y = bar_y - text_gap - m_context.font_regular.get_line_height();
	m_context.font_regular.draw_text_shadowed(target, status, text_x, text_y, loading_text_color,
	                                          loading_text_shadow);

	// process-constant; formatted once instead of every frame
	static const std::string version_line = std::format("client {}", hb::shared::build_description());
	m_context.font_regular.draw_text(target, version_line, version_x, version_y, version_color);
}

} // namespace hb::client
