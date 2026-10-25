#include "in_game_screen.h"

#include "graphics_settings.h"
#include "object_animations.h" // is_tree: grass grows under a canopy
#include "shared/util/log.h"

#include <algorithm>
#include <chrono>

// The in-game screen's grass blades (HB-0742): the field is reset lazily on the first frame that wants it, fed the
// tiles standing objects block, and drawn in two parts - the ground copy and tint straight after the ground, the
// blades after the sprites (the call sites are in in_game_screen.cpp's render). Members declared in in_game_screen.h.

namespace hb::client
{

	namespace
	{
		// the table read is a one-off on the frame that first wants grass: say so only when it costs a visible hitch
		constexpr double grass_table_report_ms = 50.0;
	}

	void in_game_screen::ensure_grass_tiles()
	{
		// read once per session, on the first map that wants grass; a bad table stays bad (logged once)
		if (m_grass_tiles_read)
		{
			return;
		}
		m_grass_tiles_read = true;
		const auto start = std::chrono::steady_clock::now();
		static_cast<void>(m_grass_tiles.load(m_context.archives.read_data(grass_tiles::data_entry)));
		const double spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		if (spent >= grass_table_report_ms)
		{
			hb::log::info("grass: tile table read {:.1f} ms", spent);
		}
	}

	bool in_game_screen::object_blocks_grass_roots(const map_object& object) const
	{
		// sim.js rootAllowed, at the painter's view options: trees never (the depth test hides what is behind a
		// trunk), decals when "no roots under decals", other art when "no roots under object art"
		if (object_animations::is_tree(object.display_id))
		{
			return false;
		}
		const grass_tiles::view_options& view = m_grass_tiles.view();
		return object_can_hide(object) ? !view.roots_under_art : view.decals_block_roots;
	}

	void in_game_screen::collect_grass_pressers(double extra_seconds, double frame_seconds)
	{
		// displacement off (the Graphics row): no presses at all, and none of their cost
		if (!m_context.graphics.grass_displacement)
		{
			m_grass_presses.clear();
			return;
		}
		m_grass_presses.begin_frame(frame_seconds);
		if (m_grass_live)
		{
			const bool item_shapes = m_ground_item_masks.ensure_loaded(m_context.archives, item_catalog::ground_atlas_sprite);
			for (const draw_item& item : m_draw_items)
			{
				if (item.ground != nullptr && item_shapes)
				{
					press_with_ground_item(*item.ground);
					continue;
				}
				// a body that casts a shadow: an invisible one bends nothing, or the grass would give it away
				if (item.entity == nullptr || !item.status_casts_shadow)
				{
					continue;
				}
				// standing, moving or fighting it touches with its feet; a corpse lies on the ground once its dying one-shot
				// has finished (user, HB-0748: "for death animations we can only displace the grass on the last frame"),
				// its feet pressing until then
				bool lying = item.draw_band == corpse_draw_band && item.entity->action_finished();
#ifdef DEF_CLAUDE_TESTING
				if (m_press_legacy)
				{
					lying = item.draw_band == corpse_draw_band; // pre-HB-0748: every death frame its own shape
				}
#endif
				entity_renderer& compositor = item.is_creature ? m_context.creatures : m_context.entities;
				const shadow_caster::contact_shape* contact = compositor.ground_contact(*item.entity, lying);
				if (contact == nullptr)
				{
					continue;
				}
				const world_point anchor = entity_render_center(*item.entity, extra_seconds, tile_pixels);
				m_grass_presses.body(item.entity->id(), anchor.x, anchor.y, *contact, lying,
				                     m_grass.grows_at(anchor.x, anchor.y));
			}
		}
		m_grass_presses.end_frame();
	}

	bool in_game_screen::ground_item_anchor(const ground_item& item, int& frame, int& anchor_x, int& anchor_y)
	{
		const item_catalog::item_display* display = item_catalog::get(item.display_id);
		const item_catalog::gendered_view* view = display != nullptr ? display->view_for(0) : nullptr;
		int pivot_x = 0;
		int pivot_y = 0;
		int width = 0;
		int height = 0;
		if (view == nullptr || view->ground_frame < 0
		    || !m_ground_item_masks.ensure_loaded(m_context.archives, item_catalog::ground_atlas_sprite)
		    || !m_ground_item_masks.frame_bounds(view->ground_frame, pivot_x, pivot_y, width, height))
		{
			return false;
		}
		// the draw's anchor (in_game_screen_world_draw.cpp): the icon centred on its tile's centre
		frame = view->ground_frame;
		anchor_x = item.tile_x * tile_pixels + tile_pixels / 2 - pivot_x - width / 2;
		anchor_y = item.tile_y * tile_pixels + tile_pixels / 2 - pivot_y - height / 2;
		return true;
	}

	void in_game_screen::stamp_ground_item(renderer& target, const ground_item& item)
	{
		if (!m_ground_item_silhouettes_tried)
		{
			m_ground_item_silhouettes_tried = true;
			m_ground_item_silhouettes.use_hard_edges(); // every item pixel marked whole, whatever lies under it
			const std::string path = item_catalog::atlas_sheet_path(item_catalog::ground_atlas_sprite);
			std::vector<loaded_sprite> sheets;
			sheets.push_back(m_context.archives.load_sprite(path));
			static_cast<void>(m_ground_item_silhouettes.load_decoded(sheets, path)); // logs a missing sheet
		}
		int frame = 0;
		int anchor_x = 0;
		int anchor_y = 0;
		if (!m_ground_item_silhouettes.is_loaded() || !ground_item_anchor(item, frame, anchor_x, anchor_y))
		{
			return;
		}
		constexpr std::size_t ground_sheet = 0;
		const color mark{0, 0, grass_ground_item_mark, opaque_alpha};
		m_ground_item_silhouettes.draw_silhouette(target, ground_sheet, static_cast<std::size_t>(frame),
		                                          m_camera.origin_x() + anchor_x, m_camera.origin_y() + anchor_y, mark,
		                                          tint_blend::mark);
	}

	void in_game_screen::press_with_ground_item(const ground_item& item)
	{
		int frame = 0;
		int anchor_x = 0;
		int anchor_y = 0;
		if (!ground_item_anchor(item, frame, anchor_x, anchor_y))
		{
			return;
		}
		const shadow_caster::contact_shape* contact = m_ground_item_masks.contact_shape_of(frame);
		if (contact == nullptr)
		{
			return;
		}
		const std::uint32_t key = ground_item_press_key
		                          | static_cast<std::uint32_t>(item.tile_x)
		                          | (static_cast<std::uint32_t>(item.tile_y) << ground_item_press_key_row_shift);
		// it lies flat and never moves, so it leaves no trail
		constexpr bool lying = true;
		constexpr bool leaves_trail = false;
		m_grass_presses.body(key, anchor_x, anchor_y, *contact, lying, leaves_trail);
	}

	void in_game_screen::prepare_grass(renderer& target, double frame_seconds)
	{
		m_grass_live = false;
		// no depth stamp on this machine means no grass at all (user, 2026-10-24), never grass under every sprite
		if (!m_context.graphics.grass || !m_map_ready || !target.grass_available())
		{
			if (m_grass.is_loaded())
			{
				m_grass.clear(); // turned off: the chunk cache is freed
				m_grass_presses.clear();
			}
			if (m_grass_gpu_held)
			{
				target.release_grass(); // and the GPU's pool, buffers and layers
				m_grass_gpu_held = false;
			}
			return;
		}
		const grass_quality quality = m_context.graphics.grass_quality_choice;
		if (m_grass_gpu_held && m_grass_gpu_quality == grass_quality::high && quality != grass_quality::high)
		{
			target.release_grass_late_layer();
		}
		m_grass_gpu_held = true;
		m_grass_gpu_quality = quality;
		// the settings first, so a new map takes them as they are and does not glide from stale ones
		m_grass.set_options({m_context.graphics.grass_density, m_context.graphics.grass_height});
		if (!m_grass.is_loaded())
		{
			ensure_grass_tiles();
			m_grass.reset(m_map, m_map_name, m_grass_tiles);
		}
		// zoomed out past the normal view, a share of the tufts so the blade count stays near the normal view's (the
		// view's area grows with the zoom squared)
		const float zoom_out = default_camera_zoom / m_camera_zoom;
		m_grass.set_keep_share(std::min(1.0f, zoom_out * zoom_out));
		// sim.js: no roots on a tile an object blocks (its footprint; none authored = its anchor tile). With displacement
		// on, the blades round a footprint bend by the object's displace weight (user, 2026-10-24: "a per-object decision
		// for displacement with a displace weight"; grass_tiles.json object_displacement, buildings 1, the rest 0)
		const bool displacement = m_context.graphics.grass_displacement;
		m_grass.begin_standing();
		for (const auto& [object_id, object] : m_map_objects)
		{
			if (object.depleted)
			{
				continue;
			}
			if (object.footprint.empty())
			{
				m_grass.block_tile(object.tile_x, object.tile_y);
				continue;
			}
			const double weight = displacement ? m_grass_tiles.displace_weight(object.display_id) : 0.0;
			for (const hb::shared::game::footprint_offset offset : object.footprint)
			{
				m_grass.block_tile(object.tile_x + offset.dx, object.tile_y + offset.dy);
				m_grass.press_tile(object.tile_x + offset.dx, object.tile_y + offset.dy, weight);
			}
		}
		// the bodies as the last frame's draw list placed them, and the presses still fading (collect_grass_pressers;
		// none with displacement off)
		for (const grass_bake::presser& entity : m_grass_presses.pressers())
		{
			m_grass.press_at(entity);
		}
		m_grass_live = m_grass.prepare(target, m_camera.origin_x(), m_camera.origin_y(), frame_seconds);
		if (m_grass_live)
		{
			m_grass.draw_ground(target);
		}
	}

}
