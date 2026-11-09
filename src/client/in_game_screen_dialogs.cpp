#include "in_game_screen.h"

#include "dialogs.h"
#include "lang.h"
#include "sound_manager.h" // the positional-audio listener rides the camera center
#include "world_assets.h"

#include "shared/game/item.h" // equip_position: none = the server picks the slot
#include "shared/game/tile_geometry.h"
#include "shared/net/protocol.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

// The in-game screen's windows: dialog registration and the inventory, character, stat, minimap and big map windows.
// Members declared in in_game_screen.h.

namespace hb::client
{
	namespace
	{
		// The windows a profile remembers (HB-0787): where they sit, and whether they were open. The minimap's
		// open state follows its Game setting, so only its corner is kept; the chat dialog's size rides its place.
		constexpr std::array<dialog_id, 6> profile_windows = {dialog_id::inventory, dialog_id::character_sheet,
		                                                      dialog_id::spell_book, dialog_id::skills,
		                                                      dialog_id::chat,       dialog_id::minimap};
	} // namespace

	void in_game_screen::apply_profile_layout()
	{
		m_dialogs.set_placement_sink(nullptr); // restoring is not the player moving anything
		m_dialogs.forget_placements();         // a previous character's places must not leak into this one
		const character_profile::profile_layout& saved = m_profile.layout();
		for (const dialog_id id : profile_windows)
		{
			const auto found = saved.windows.find(std::string(dialog_id_name(id)));
			if (found == saved.windows.end())
			{
				continue;
			}
			const character_profile::window_layout& window = found->second;
			m_dialogs.seed_placement(id, window.x, window.y, window.width, window.height);
			if (window.open && id != dialog_id::minimap && !m_dialogs.is_open(id))
			{
				m_dialogs.open(id);
			}
		}
		m_chat.restore_log_size(saved.chat_log.width, saved.chat_log.height);
		m_chat.set_log_size_sink([this](int width, int height) { m_profile.set_chat_log({width, height}); });
		m_dialogs.set_placement_sink([this](dialog_id id, const dialog_manager::placement_report& placed)
		                             { report_window_placement(id, placed); });
	}

	void in_game_screen::report_window_placement(dialog_id id, const dialog_manager::placement_report& placed)
	{
		if (std::find(profile_windows.begin(), profile_windows.end(), id) == profile_windows.end())
		{
			return;
		}
		m_profile.set_window(dialog_id_name(id), {placed.open, placed.x, placed.y, placed.width, placed.height});
	}

	void in_game_screen::register_dialogs()
	{
		// the registry is the explicit gate: only these ids can ever be opened, and each factory is the single
		// place an instance is built + wired. Registered once per screen entry, before any open().
		m_dialogs.register_dialog(dialog_id::inventory, [this]() { return make_inventory_dialog(); });
		m_dialogs.register_dialog(dialog_id::character_sheet, [this]() { return make_character_sheet_dialog(); });
		m_dialogs.register_dialog(dialog_id::minimap, [this]() { return make_minimap_dialog(); });
		m_dialogs.register_dialog(dialog_id::big_map, [this]() { return make_big_map_dialog(); });
#ifdef DEF_CLAUDE_TESTING
		m_dialogs.register_dialog(dialog_id::object_editor, [this]() { return make_object_editor_dialog(); });
		m_dialogs.register_dialog(dialog_id::footprint_clear_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::footprint_clear_confirm, "object_editor.clear_title",
		                                             "object_editor.clear_yes", "object_editor.clear_no", {}},
		                                [this](bool confirmed, bool) { on_footprint_clear_confirm(confirmed); }); });
		m_display_footprints.load(m_context.asset_root / dev_directory / object_display_footprints_local_file);
		// HB-0802: the dev placements (injected once the map is ready) and the pivot overrides (applied to the art now)
		m_dev_placements.load(m_context.asset_root / dev_directory / object_placements_local_file);
		m_dev_injected_map.reset();
		m_spawn_overrides.load(m_context.asset_root / dev_directory / object_spawn_overrides_local_file); // as they stream
		m_pivot_overrides.load(m_context.asset_root / dev_directory / object_pivots_local_file);
		m_unsaved_pivots.clear();
		m_saved_pivot_ids.clear();
		for (const pivot_override& entry : m_pivot_overrides.entries())
		{
			m_saved_pivot_ids.insert(entry.display_id);
		}
		apply_pivot_overrides();
		m_dialogs.register_dialog(dialog_id::tile_editor, [this]() { return make_tile_editor_dialog(); });
		m_dialogs.register_dialog(dialog_id::tile_clear_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::tile_clear_confirm, "teleport_editor.clear_title",
		                                             "teleport_editor.clear_yes", "teleport_editor.clear_no", {}},
		                                [this](bool confirmed, bool) { on_teleport_clear_confirm(confirmed); }); });
		m_tile_overrides.load(m_context.asset_root / dev_directory / tile_overrides_local_file);
		// HB-0823: the grass look menu and its "drop the unsaved changes?" on picking another preset
		m_dialogs.register_dialog(dialog_id::grass_look, [this]() { return make_grass_look_dialog(); });
		m_dialogs.register_dialog(dialog_id::grass_look_discard_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::grass_look_discard_confirm, "grass_look.discard_title",
		                                             "grass_look.discard_yes", "grass_look.discard_no", {}},
		                                [this](bool confirmed, bool) { on_grass_look_discard(confirmed); }); });
#endif
		m_dialogs.register_dialog(dialog_id::settings, [this]()
		                          {
			                          auto settings = std::make_unique<settings_dialog>(m_context);
			                          // the System-tab session actions: Switch Character returns to character select
			                          // (still signed in), Logout returns to the main menu. Both drop the world link.
			                          settings->set_session_actions([this]() { switch_character(); },
			                                                         [this]() { leave_to_menu(); });
			                          // HB-0633: the Hotkeys page's refusals and confirmations are status lines
			                          settings->set_notice_sink(
				                          [this](std::string_view lang_id, std::vector<std::string> arguments)
				                          { m_status_feed.push(status_kind::warning, lang_id, std::move(arguments)); });
			                          return settings;
		                          });
		// "You have died" window: opened when the local player is killed, closed when the revive warp lands. Its
		// Revive button asks the server to revive us at the home-town spawn.
		m_dialogs.register_dialog(dialog_id::revive, [this]()
		                          { return std::make_unique<revive_dialog>([this]() { revive_character(); }); });
		// The dead player's Yes/No on a resurrection offer; closed by its answer, its lapse or the revive warp.
		m_dialogs.register_dialog(dialog_id::resurrect_offer, [this]()
		                          { return std::make_unique<resurrect_offer_dialog>(
		                                [this](bool accept) { send_resurrect_answer(accept); }); });
		// the Level-Up window: opened from the Character sheet, submits a staged stat-point batch to the server.
		// the Shop window: opened by the server's shop_open (.claude/design/plans/completed/shop-dialog.md); its tabs follow the
		// shop's capability flags and every action routes back over the wire.
		m_dialogs.register_dialog(dialog_id::shop, [this]() { return make_shop_dialog(); });
		m_dialogs.register_dialog(dialog_id::spell_book, [this]() { return make_spell_book_dialog(); });
		// the warehouse (HB-0896): opened by the server's warehouse_open; its Expand asks first, then sends
		m_dialogs.register_dialog(dialog_id::warehouse, [this]() { return make_warehouse_dialog(); });
		m_dialogs.register_dialog(dialog_id::warehouse_expand_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::warehouse_expand_confirm, "warehouse.expand_title",
		                                             "warehouse.expand_yes", "warehouse.expand_no", {}},
		                                [this](bool confirmed, bool) { on_warehouse_expand_confirm(confirmed); }); });
		// the Skills and Mastery window (HB-0487): the Mastery tab is fed each frame from the roster (HB-0489)
		m_dialogs.register_dialog(dialog_id::skills, []() { return std::make_unique<skills_dialog>(); });
		// the Chat dialog (HB-0561): reads and sends through the overlay's own history and send path
		m_dialogs.register_dialog(dialog_id::chat, [this]() { return std::make_unique<chat_dialog>(m_chat, m_social); });
		// the Mailbox: opened by the server's object_dialog_open; Close and Escape ask the server to end it
		m_dialogs.register_dialog(dialog_id::mailbox, [this]() { return make_mailbox_dialog(); });
		// a crafting station's window (HB-0661): opened by the same object_dialog_open, kind cooking_station
		m_dialogs.register_dialog(dialog_id::cooking_station, [this]() { return make_cooking_dialog(); });
		// the alchemy cauldron (HB-0834): opened by the server's alchemy_open on a bowl use
		m_dialogs.register_dialog(dialog_id::alchemy, [this]() { return make_alchemy_dialog(); });
		// the path NPC's choice window (HB-0629): opened locally by its offering, from the archetypes cache
		m_dialogs.register_dialog(dialog_id::path_choice, [this]() { return make_path_choice_dialog(); });
		// data/spells.json (effects.hba) -> casting, parsed once per session; a failure empties the catalogue and
		// is reported. Effects and lightmaps load on the loading screen, never at map entry (user ruling).
		m_spells.load(m_context.archives, m_context.world.spells);
		m_spells.preload(m_context.target, m_context.archives); // load the effects the spells compose, up front
		// data/statuses.json (the same archive): the colour each status casts over the entity carrying it.
		// Nothing to preload - the overlay reuses the silhouette bakes the depth stamp already keeps warm.
		if (!m_context.world.statuses_loaded)
		{
			m_context.world.statuses_loaded = true;
			static_cast<void>(m_status_overlays.load(m_context.archives));
		}
		// general.hba -> the status icon row above the action bar. A failure leaves the row drawing nothing
		// (it warns for itself), which costs the icons but never the screen.
		static_cast<void>(m_status_icons.load());
		static_cast<void>(m_hud_bar_frames.load(m_context.archives, hp_bar_manifest_entry));
		// A cast's sounds play at their world point; the spell layer decides when, the screen owns the mixer.
		spell_player::sound_hooks spell_sounds;
		spell_sounds.play = [this](std::string_view sound_id, double world_x, double world_y,
		                           spell_player::sound_overlap overlap)
		{
			const voice_cap_policy cap_policy = overlap == spell_player::sound_overlap::restart_oldest_at_cap
			                                        ? voice_cap_policy::restart_oldest
			                                        : voice_cap_policy::refuse_newest;
			m_context.audio.play(sound_id, world_x, world_y, no_sound_source, cap_policy);
		};
		spell_sounds.start_loop = [this](std::string_view sound_id, double world_x, double world_y)
		{ return static_cast<spell_player::sound_loop>(m_context.audio.play_loop(sound_id, world_x, world_y)); };
		spell_sounds.move_loop = [this](spell_player::sound_loop loop, double world_x, double world_y)
		{ m_context.audio.set_voice_position(static_cast<voice_handle>(loop), world_x, world_y); };
		spell_sounds.stop_loop = [this](spell_player::sound_loop loop)
		{ m_context.audio.stop(static_cast<voice_handle>(loop)); };
		m_spells.set_sound_hooks(std::move(spell_sounds));
		m_dialogs.register_dialog(dialog_id::entering, [this]()
		                          { return std::make_unique<entering_dialog>([this]() { switch_character(); }); });
		m_dialogs.register_dialog(dialog_id::connection_lost, [this]()
		                          {
			                          // the drop's cause picks the text: another login forcing this character out reads differently
			                          const bool elsewhere =
				                          m_session_end_reason == hb::shared::net::session_end_reason::logged_in_elsewhere;
			                          return std::make_unique<connection_lost_dialog>(
				                          [this]() { leave_to_menu(); },
				                          elsewhere ? "world.logged_in_elsewhere" : "world.connection_lost");
		                          });
		m_dialogs.register_dialog(dialog_id::drop_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::drop_confirm, "world.drop_confirm_title",
		                                             "world.drop_confirm_yes", "world.drop_confirm_no",
		                                             "world.drop_confirm_dont_ask"},
		                                [this](bool confirmed, bool dont_ask) { on_drop_confirm(confirmed, dont_ask); }); });
		// HB-0515: the city hall's "become a citizen?" Yes/No; Yes sends the offering
		m_dialogs.register_dialog(dialog_id::citizenship_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::citizenship_confirm, "npc.citizenship_confirm_title",
		                                             "npc.citizenship_confirm_yes", "npc.citizenship_confirm_no", {}},
		                                [this](bool confirmed, bool) { on_citizenship_confirm(confirmed); }); });
		// HB-0519: the city hall's civilian / combatant switch Yes/No; Yes sends the offering
		// HB-0645: the trainer's learn (it names the cost) and the Professions tab's unlearn (the skill is lost)
		m_dialogs.register_dialog(dialog_id::profession_learn_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::profession_learn_confirm, "npc.profession_learn_title",
		                                             "npc.profession_learn_yes", "npc.profession_learn_no", {}},
		                                [this](bool confirmed, bool) { on_profession_learn_confirm(confirmed); }); });
		m_dialogs.register_dialog(dialog_id::profession_unlearn_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::profession_unlearn_confirm,
		                                             "charsheet.professions.unlearn_title",
		                                             "charsheet.professions.unlearn_yes",
		                                             "charsheet.professions.unlearn_no", {}},
		                                [this](bool confirmed, bool) { on_profession_unlearn_confirm(confirmed); }); });
		m_dialogs.register_dialog(dialog_id::engagement_confirm, [this]()
		                          { return std::make_unique<yes_no_dialog>(
		                                yes_no_spec{dialog_id::engagement_confirm, "npc.engagement_confirm_title",
		                                             "npc.engagement_confirm_yes", "npc.engagement_confirm_no", {}},
		                                [this](bool confirmed, bool) { on_engagement_confirm(confirmed); }); });
		// one amount-picker instance serves every use (drop / sell / future transfers); each open sets its own
		// result callback via set_on_result, so there is no need for a second registration or dialog_id.
		m_dialogs.register_dialog(dialog_id::quantity, [this]()
		                          { return std::make_unique<quantity_dialog>(m_context.dialog_font_regular); });
		// a stack dropped on a holding window asks how many it takes (HB-0834): the same picker, starting at 1
		m_dialogs.broker().set_amount_picker(
			[this](int max, std::function<void(int)> on_amount)
			{
				m_dialogs.open(dialog_id::quantity);
				if (auto* picker = m_dialogs.find_as<quantity_dialog>(dialog_id::quantity))
				{
					picker->set_on_result([on_amount = std::move(on_amount)](bool confirmed, int quantity)
					                      {
						                      if (confirmed && quantity > 0)
						                      {
							                      on_amount(quantity);
						                      }
					                      });
					picker->configure(std::string(lang::get("world.quantity_hold_prompt")), max,
					                  std::string(lang::get("overlay.ok")), 1);
				}
			});
		// the world is the fallback drop target: a drop on no dialog lands on the player's tile (a future seam).
		m_dialogs.broker().set_world_drop_handler(
			[this](const drag_payload& payload) { return drop_item_on_player_tile(payload); });
	}

	std::unique_ptr<dialog> in_game_screen::make_inventory_dialog()
	{
		auto inv = std::make_unique<inventory_dialog>();
		inv->set_wearer_sex(m_player.look().sex);
		// Drag moves and double-click equips; the move applies optimistically so the icon does not snap back.
		inv->set_move_handler([this](std::uint64_t row_id, int x, int y, int z)
		                      {
			                      if (m_player_dead)
			                      {
				                      return; // no rearranging the bag while dead: skip the optimistic move so the
				                              // next frame's set_items snaps the icon back (the server rejects it too)
			                      }
			                      for (panel_item& owned : m_owned_items)
			                      {
				                      if (owned.row_id == row_id)
				                      {
					                      owned.pos_x = x;
					                      owned.pos_y = y;
					                      owned.pos_z = z;
					                      break;
				                      }
			                      }
			                      send_inventory_move(row_id, x, y, z);
		                      });
		// a double-click names no slot: the server chooses
		inv->set_equip_handler([this](std::uint64_t row_id)
		                       { send_equip(row_id, static_cast<std::uint8_t>(hb::shared::game::equip_position::none)); });
		// double-clicking a consumable uses it (drink a potion -> heal); the server runs the effect + consumes it.
		inv->set_use_handler([this](std::uint64_t row_id) { send_use_item(row_id); });
		// with a shop open, a double-click sells (or fills the repair slot) exactly like dropping the item on the shop
		// (same confirm/picker/refusals)
		inv->set_double_click_handler([this](const drag_payload& payload)
		                              {
			                              // an open warehouse takes the double-click first: it stores the item (HB-0896)
			                              if (auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse))
			                              {
				                              return warehouse->accept_bag_double_click(payload, m_context);
			                              }
			                              auto* shop = m_dialogs.find_as<shop_dialog>(dialog_id::shop);
			                              if (shop == nullptr)
			                              {
				                              return false;
			                              }
			                              return shop->accept_bag_double_click(payload, m_context);
		                              });
		// the bag is a drop target too: dropping a WORN item (dragged off the Character doll) here unequips it.
		inv->set_unequip_handler([this](std::uint64_t row_id) { send_unequip(row_id); });
		// a warehouse row dropped on the bag is a take (HB-0896); Shift moves the whole row with no prompt
		inv->set_warehouse_take_handler(
			[this](std::uint64_t row_id, bool whole)
			{
				if (const auto* warehouse = m_dialogs.find_as<warehouse_dialog>(dialog_id::warehouse))
				{
					request_warehouse_take(warehouse->active_tab_page(), row_id, whole);
				}
			});
		return inv;
	}

	std::unique_ptr<dialog> in_game_screen::make_character_sheet_dialog()
	{
		auto sheet = std::make_unique<character_sheet_dialog>();
		// taking a worn item off (double-click a slot, or drag it to the bag) sends an unequip; dragging a bag
		// item onto the window equips it; the live look / items / banner / stats are fed each frame from update().
		sheet->set_unequip_handler([this](std::uint64_t row_id) { send_unequip(row_id); });
		sheet->set_equip_handler([this](std::uint64_t row_id, std::uint8_t target_slot)
		                        { send_equip(row_id, target_slot); });
		// HB-0771: the Attributes tab's Apply submits the staged per-stat batch; the server validates + recomputes +
		// re-sends the truth (stats_updated)
		sheet->set_allocate_handler([this](const std::array<int, hb::shared::net::character_stat_count>& deltas)
		                            { send_allocate_stats(deltas); });
		// persist the two stat-column category selections across close/open (the dialog is recreated each open): seed
		// it with the last choice and record every switch back onto the screen.
		sheet->set_selected_categories(m_sheet_cat_left, m_sheet_cat_right);
		sheet->set_category_change_handler([this](int left, int right)
		                                   { m_sheet_cat_left = left; m_sheet_cat_right = right; });
		// HB-0645: the Professions tab's Unlearn asks first (the skill is lost), then sends
		sheet->set_unlearn_handler([this](std::uint16_t profession_id) { ask_profession_unlearn(profession_id); });
		sheet->center_in(m_context.target.ui_width(), ui_view_height);
		return sheet;
	}

	std::unique_ptr<dialog> in_game_screen::make_minimap_dialog()
	{
		auto mm = std::make_unique<minimap_dialog>();
		mm->set_minimap(&m_minimap);
		// a wheel-zoom over the minimap mirrors into the Settings Debug tab's minimap-zoom control (one source).
		mm->set_zoom_changed_handler(
			[this]() { m_context.game.debug_minimap_zoom = static_cast<int>(m_minimap.zoom()); });
		return mm;
	}

	std::unique_ptr<dialog> in_game_screen::make_big_map_dialog()
	{
		auto bm = std::make_unique<bigmap_dialog>();
		bm->set_minimap(&m_minimap); // the near-full-screen map draws the same per-map LOD pyramid, zoomed + panned
		return bm;
	}

	void in_game_screen::feed_map_windows_player(double extra_seconds)
	{
		// entity_render_center is the tile CENTRE the camera follows, in world px; the maps take the tile index
		constexpr double tile_centre = 0.5;
		const world_point centre = entity_render_center(m_player, extra_seconds, tile_pixels);
		const double tile_x = centre.x / tile_pixels - tile_centre;
		const double tile_y = centre.y / tile_pixels - tile_centre;
		if (auto* mm = m_dialogs.find_as<minimap_dialog>(dialog_id::minimap))
		{
			mm->set_player(tile_x, tile_y);
			mm->set_coordinates(m_player.tile_x(), m_player.tile_y()); // the tab shows the tile, not the glide
			mm->set_mail(m_mail.unread(), m_mail_pulse_seconds);       // the envelope beside the frame (HB-0793)
		}
		if (auto* bm = m_dialogs.find_as<bigmap_dialog>(dialog_id::big_map))
		{
			bm->set_player(tile_x, tile_y);
		}
	}

	void in_game_screen::send_allocate_stats(const std::array<int, hb::shared::net::character_stat_count>& deltas)
	{
		if (!m_networked)
		{
			return; // stat allocation is server-authoritative; a local test has no server to validate + persist it
		}
		hb::shared::net::allocate_stats_request request;
		for (std::size_t i = 0; i < request.deltas.size(); ++i)
		{
			request.deltas[i] = static_cast<std::int16_t>(deltas[i]);
		}
		m_connection.queue(request.serialize());
	}
} // namespace hb::client
