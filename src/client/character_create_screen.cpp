#include "character_create_screen.h"

#include "appearance_colors.h"
#include "asset_ids.h"
#include "sound_manager.h"
#include "character_select_screen.h"
#include "content_box.h"
#include "content_cache.h"
#include "entity_renderer.h"
#include "lang.h"
#include "panel.h"
#include "screen_manager.h"
#include "sprite.h"
#include "ui_colors.h"

#include "shared/net/protocol.h"
#include "shared/util/claude_testing.h"
#include "shared/util/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hb::client
{
	namespace
	{

		namespace game = hb::shared::game;

		// ---------------------------------------------------------------------------
		// The redesigned create-new-character page: a new backdrop with three semi-
		// transparent, darkened content-box panels (form left, preview top-right, hint
		// + actions bottom-right) and a title plate above - mirroring character select.
		// The form CONTENT keeps its original page positions (Game.cpp:23489-23656);
		// only the panels, the steppers, the value frames, the text colors and the
		// button placement change.
		// ---------------------------------------------------------------------------

		constexpr int side_margin = 8;
		constexpr int view_width = 640;  // the 640x480 logical view (the HD backdrop scales to fill it)
		constexpr int view_height = 480;
		constexpr int top_panel_y = 72;    // the panels start here; the title plate rides just above (the select spot)
		constexpr int panels_bottom = 470; // both columns end here, with the button row well inside the frame
		constexpr int title_gap = 2;
		constexpr float panel_fill_opacity = 0.75f; // 25% transparent, like character select
		constexpr float panel_fill_darken = 0.50f;  // then darkened 50%

		// left FORM panel (name, appearance, stats, status, class buttons)
		constexpr rect form_panel{side_margin, top_panel_y, 314, panels_bottom - top_panel_y};
		// right column: the live preview over the hint/action panel
		constexpr int column_gap = 4;
		constexpr int right_x = side_margin + 314 + column_gap; // 326
		constexpr int right_w = view_width - side_margin - right_x; // 306
		constexpr rect preview_panel{right_x, top_panel_y, right_w, 196};                        // y 72..268
		constexpr int hint_panel_y = 278;
		constexpr rect hint_panel{right_x, hint_panel_y, right_w, panels_bottom - hint_panel_y}; // y 278..470

		// ---- form content (kept at the original page positions) ----
		constexpr rect name_rect{193, 108, 105, 18};
		constexpr int label_x = 80;
		constexpr int name_label_x = label_x;
		constexpr std::size_t name_max_length = hb::shared::net::character_name_size;
		constexpr int value_x = 204;
		constexpr int appearance_value_x = 190; // keeps "Female" clear of the steppers
		constexpr std::array<int, 5> appearance_label_ys{156, 172, 188, 204, 220}; // text-line tops; steppers centre on these
		constexpr int points_y = 245;
		// seven stat rows; the optional archetype buttons live at the panel bottom, so the stats own the middle.
		constexpr std::array<int, 7> stat_label_ys{262, 278, 294, 310, 326, 342, 358};
		constexpr int left_arrow_x0 = 236, left_arrow_x1 = 257;
		constexpr int right_arrow_x0 = 259, right_arrow_x1 = 280;

		// ---- the new stepper buttons (the 30x30 art scaled down into the rows) ----
		constexpr int stepper_size = 14; // sits within the 16px row pitch with a small gap
		constexpr int left_stepper_cx = (left_arrow_x0 + left_arrow_x1) / 2;   // 246
		constexpr int right_stepper_cx = (right_arrow_x0 + right_arrow_x1) / 2; // 269

		// ---- Create / Cancel (in the hint panel) + the optional archetype buttons (form-panel bottom band) ----
		constexpr int button_width = 74, button_height = 17; // kit L button size
		constexpr int button_y = 430;                        // Create/Cancel row, clear of the bottom frame
		constexpr int action_gap = 16;
		constexpr int actions_total = 2 * button_width + action_gap;
		constexpr int create_x = hint_panel.x + (hint_panel.width - actions_total) / 2;
		constexpr int cancel_x = create_x + button_width + action_gap;

		// the optional archetype buttons: a GRID across the form panel's bottom band, as many per row as fit and
		// wrapping to further rows. The width MUST be the kit button's native width - draw_kit_button blits the
		// button art at native size (it does not stretch to the rect), so a narrower rect would let the art overflow
		// into its neighbour and a wider one would leave the centred label off to the side. Rows stack up so the
		// bottom row aligns with the Create/Cancel row and clears the panel's bottom frame.
		constexpr int preset_btn_w = 74;          // kit_btn_l native width (fits the longest authored name)
		constexpr int preset_btn_h = 17;
		constexpr int preset_btn_gap = 6;
		constexpr int preset_row_gap = 4;
		constexpr int preset_band_edge = 6;       // side inset within the form panel
		constexpr int preset_band_bottom = 447;   // the bottom row's lower edge (level with Create/Cancel)

		// the built-in FALLBACK presets, used only when the login response carried none (world.db unavailable).
		// Names are the raw INTERNAL names, shown as-is (localization is a future-cache job); they mirror the
		// world.db archetype_presets seed. Canonical stat order: str, vit, dex, int, mag, spi, agi (each sums to 80).
		struct fallback_preset
		{
			std::string_view name;
			std::array<int, 7> stats;
		};
		constexpr std::array<fallback_preset, 5> fallback_presets{{
			{"warrior", {16, 12, 12, 10, 10, 10, 10}},
			{"mage", {10, 12, 10, 15, 13, 10, 10}},
			{"archer", {10, 12, 13, 10, 10, 10, 15}},
			{"support", {10, 12, 10, 13, 10, 15, 10}},
			{"battlemage", {14, 13, 10, 13, 10, 10, 10}},
		}};

		// the live preview porthole + the equipment-panel portrait (inside the preview panel)
		constexpr int preview_x = 500, preview_y = 166;
		constexpr int panel_doll_center_x = 410;
		constexpr int panel_doll_center_y = 162;
		constexpr double preview_turn_seconds = 1.1;

		// the creation rules live with the wire format - the steppers physically cannot build a character the
		// server would reject: every stat sits in [base, base + creation_points] and the pool is the creation sum.
		constexpr int stat_minimum = hb::shared::net::character_stat_base;
		constexpr int stat_maximum = hb::shared::net::character_stat_base + hb::shared::net::character_creation_points;
		constexpr int stat_pool = hb::shared::net::character_stat_creation_sum;
		constexpr int stat_count = static_cast<int>(hb::shared::net::character_stat_count);

		constexpr std::array<std::string_view, 5> appearance_lang_ids{"charcreate.gender", "charcreate.skin",
		                                                              "charcreate.hair_style", "charcreate.hair_color",
		                                                              "charcreate.underwear"};
		constexpr std::array<std::string_view, 7> stat_lang_ids{"charcreate.strength", "charcreate.vitality",
		                                                         "charcreate.dexterity", "charcreate.intelligence",
		                                                         "charcreate.magic", "charcreate.spirit", "charcreate.agility"};

		// ---- text colors, tuned for the dark panel interior (like character select) ----
		constexpr color ink = ui_colors::panel_hint;       // labels
		constexpr color value_ink = ui_colors::panel_body; // values
		constexpr color status_ready_ink = ui_colors::dialog_good; // "ready" - light green on dark

		// the derived H/M/S value frames mimic the name input box (faded black field, stone outline)
		constexpr int derived_box_w = 46, derived_box_h = 16;
		constexpr color derived_box_fill{0, 0, 0, 170};
		constexpr color derived_box_border{110, 104, 96, 255};

		// the form-state lines fill the space under the stats; the hover-context area is
		// the original's hint spot, kept inside the hint panel
		constexpr int status_left = 64, status_right = 282;
		constexpr int status_y = 376; // below the seventh stat row, above the optional archetype-button band
		constexpr int hint_left = 375, hint_right = 575;
		constexpr int hint_y = 330;
		constexpr int hint_line_height = 16;

		// derived-points layout (shared by the draw and the hover test)
		constexpr int derived_label_x = 445;
		constexpr int derived_value_x = 550;
		constexpr std::array<int, 3> derived_ys{192, 208, 224};

		// the row whose y-band [top, top + height] contains y, or -1 - the lookup the
		// stepper clicks and the hover hints both run over the appearance and stat rows
		int band_at(int y, const int* tops, int count, int height)
		{
			for (int row = 0; row < count; ++row)
			{
				if (y >= tops[row] && y <= tops[row] + height)
				{
					return row;
				}
			}
			return -1;
		}

		// the framed box drawn behind a derived value (Health / Mana / Stamina)
		[[nodiscard]] rect derived_box_rect(int row)
		{
			return rect{derived_value_x - 6, derived_ys[row] - 2, derived_box_w, derived_box_h};
		}

	} // namespace

	character_create_screen::character_create_screen(screen_context& context)
		: screen(context),
		  m_preview_doll(m_preview, preview_x, preview_y), m_panel_doll("doll"),
		  m_name(name_rect, context.font_regular, false, name_max_length),
		  m_overlay(context.font_regular, context.font_title, context.ui_widgets[ui_widgets::content_box])
	{

		m_boxes.add(m_name);
		// names are letters and digits only - rejected here at the keyboard so invalid
		// characters (unicode included) never travel the wire; the server re-validates
		m_name.set_alphanumeric_only(true);
		m_boxes.activate(0);

		m_preview.start_action(game::entity_action::walk_peace);
		m_preview.set_direction(4);
		// start NEUTRAL (every stat at base, the full pool unspent): archetypes are optional buttons, not a
		// mandatory pick. The presets come from the login response (world.db), or the built-in fallback.
		build_presets();
		layout_preset_buttons();

		apply_preview_appearance();
	}

	int character_create_screen::points_left() const
	{
		int spent = 0;
		for (const int value : m_stats)
		{
			spent += value;
		}
		return stat_pool - spent;
	}

	void character_create_screen::build_presets()
	{
		// prefer the cache-delivered presets (dev-authored in world.db, fetched during login); fall back to the
		// built-ins only when the cache carried none (world.db unavailable / cache miss). The button LABELS are
		// localized at render through loc_archetype; the raw internal name here is the localization key + fallback.
		m_presets = m_context.content.archetype_presets();
		if (m_presets.empty())
		{
			for (const fallback_preset& fp : fallback_presets)
			{
				hb::shared::net::archetype_preset preset;
				preset.name = fp.name;
				for (int i = 0; i < stat_count; ++i)
				{
					preset.stats[static_cast<std::size_t>(i)] = static_cast<std::uint16_t>(fp.stats[i]);
				}
				m_presets.push_back(std::move(preset));
			}
		}
	}

	void character_create_screen::layout_preset_buttons()
	{
		m_preset_rects.assign(m_presets.size(), rect{});
		const int count = static_cast<int>(m_presets.size());
		if (count == 0)
		{
			return;
		}
		// a uniform grid: as many fixed-width buttons per row as fit the usable width, wrapping to more rows
		const int usable = form_panel.width - 2 * preset_band_edge;
		const int per_row = std::max(1, (usable + preset_btn_gap) / (preset_btn_w + preset_btn_gap));
		const int rows = (count + per_row - 1) / per_row;
		const int top_y = preset_band_bottom - rows * preset_btn_h - (rows - 1) * preset_row_gap;

		for (int i = 0; i < count; ++i)
		{
			const int row = i / per_row;
			const int col = i % per_row;
			const int in_row = std::min(per_row, count - row * per_row); // buttons on THIS row (last row may be short)
			const int row_total = in_row * preset_btn_w + (in_row - 1) * preset_btn_gap;
			const int row_x = form_panel.x + (form_panel.width - row_total) / 2;
			m_preset_rects[static_cast<std::size_t>(i)] =
				rect{row_x + col * (preset_btn_w + preset_btn_gap), top_y + row * (preset_btn_h + preset_row_gap),
				     preset_btn_w, preset_btn_h};
		}
	}

	void character_create_screen::apply_archetype(int index)
	{
		if (index < 0 || index >= static_cast<int>(m_presets.size()))
		{
			return;
		}
		for (int stat = 0; stat < stat_count; ++stat)
		{
			m_stats[stat] = static_cast<int>(m_presets[static_cast<std::size_t>(index)].stats[static_cast<std::size_t>(stat)]);
		}
	}

	std::string_view character_create_screen::hover_hint_id() const
	{
		const int x = m_context.mouse_x;
		const int y = m_context.mouse_y;
		const int line_height = m_context.font_regular.get_line_height();

		// the Create / Cancel row
		if (y >= button_y && y <= button_y + button_height)
		{
			if (x >= create_x && x <= create_x + button_width)
			{
				return "charcreate.hint_create";
			}
			if (x >= cancel_x && x <= cancel_x + button_width)
			{
				return "charcreate.hint_cancel";
			}
		}

		// the optional archetype buttons (bottom band of the form panel)
		for (const rect& button : m_preset_rects)
		{
			if (button.contains(x, y))
			{
				return "charcreate.hint_archetype";
			}
		}

		// the derived points (labels and values): how each is calculated
		if (x >= derived_label_x && x <= derived_value_x + 40)
		{
			constexpr std::array<std::string_view, 3> derived_ids{"charcreate.hint_health", "charcreate.hint_mana",
			                                                       "charcreate.hint_stamina"};
			const int row = band_at(y, derived_ys.data(), 3, 14);
			if (row >= 0)
			{
				return derived_ids[row];
			}
		}

		// the form rows (label through stepper studs)
		if (x >= name_label_x && x <= right_arrow_x1)
		{
			if (y >= name_rect.y && y <= name_rect.y + name_rect.height)
			{
				return "charcreate.hint_name";
			}
			constexpr std::array<std::string_view, 5> appearance_ids{"charcreate.hint_gender", "charcreate.hint_skin",
			                                                         "charcreate.hint_hair_style",
			                                                         "charcreate.hint_hair_color",
			                                                         "charcreate.hint_underwear"};
			const int appearance_row = band_at(y, appearance_label_ys.data(), 5, line_height);
			if (appearance_row >= 0)
			{
				return appearance_ids[appearance_row];
			}
			constexpr std::array<std::string_view, 7> stat_ids{"charcreate.hint_strength",     "charcreate.hint_vitality",
			                                                   "charcreate.hint_dexterity",    "charcreate.hint_intelligence",
			                                                   "charcreate.hint_magic",        "charcreate.hint_spirit",
			                                                   "charcreate.hint_agility"};
			const int stat_row = band_at(y, stat_label_ys.data(), stat_count, line_height);
			if (stat_row >= 0)
			{
				return stat_ids[stat_row];
			}
		}

		// nothing hovered: fall back to the focused widget (the name box)
		if (m_name.is_active())
		{
			return "charcreate.hint_name";
		}
		return {};
	}

	void character_create_screen::apply_preview_appearance()
	{
		game::appearance& look = m_preview.look();
		look.sex = static_cast<std::uint8_t>(m_gender);
		look.skin = static_cast<std::uint8_t>(m_skin);
		look.hair_style = static_cast<std::uint8_t>(m_hair_style);
		look.hair_color = static_cast<std::uint8_t>(m_hair_color);
		look.underwear_color = static_cast<std::uint8_t>(m_underwear_color);
		load_panel_doll();
	}

	void character_create_screen::load_panel_doll()
	{
		if (m_panel_doll_sex == m_gender)
		{
			return;
		}
		m_panel_doll_sex = m_gender;
		m_panel_doll.clear();
		static_cast<void>(m_panel_doll.load_group(
			m_context.target, m_context.archives,
			std::format("sprites/equip_doll_{}", m_gender == 1 ? "female" : "male")));
	}

	void character_create_screen::handle_event(const event& incoming)
	{
		// a released left button must never leave a stepper/button stuck in its pressed
		// art, even when a modal overlay (busy/result) swallows the event below
		if (incoming.type == event_type::mouse_button_up && incoming.button == mouse_button::left)
		{
			m_mouse_down = false;
		}

		// the overlay is modal: while visible it consumes everything; on success its
		// dismiss callback navigates back to character select
		if (m_overlay.handle_event(incoming))
		{
			return;
		}

		if (incoming.type == event_type::key_down && incoming.key == key_code::escape)
		{
			on_cancel();
			return;
		}

		if (m_boxes.handle_event(incoming))
		{
			return;
		}

		if (incoming.type != event_type::mouse_button_down || incoming.button != mouse_button::left)
		{
			return;
		}
		m_mouse_down = true;
		const int x = incoming.x;
		const int y = incoming.y;
		const int line_height = m_context.font_regular.get_line_height();

		// appearance steppers: < at the left stud, > at the right
		if (const int row = band_at(y, appearance_label_ys.data(), 5, line_height); row >= 0)
		{
			constexpr std::array<int, 5> counts{game::appearance_sex_count, game::appearance_skin_count,
			                                    game::appearance_hair_style_count,
			                                    game::appearance_hair_color_count,
			                                    game::appearance_underwear_color_count};
			const std::array<int*, 5> values{&m_gender, &m_skin, &m_hair_style, &m_hair_color, &m_underwear_color};
			if (x >= left_arrow_x0 && x <= left_arrow_x1)
			{
				*values[row] = (*values[row] + counts[row] - 1) % counts[row];
				apply_preview_appearance();
				return;
			}
			if (x >= right_arrow_x0 && x <= right_arrow_x1)
			{
				*values[row] = (*values[row] + 1) % counts[row];
				apply_preview_appearance();
				return;
			}
		}

		// optional archetype buttons: clicking one fills the stats with that suggested spread (still editable)
		for (std::size_t i = 0; i < m_preset_rects.size(); ++i)
		{
			if (m_preset_rects[i].contains(x, y))
			{
				m_context.audio.play_ui_click();
				apply_archetype(static_cast<int>(i));
				return;
			}
		}

		// stat steppers: + left, - right (each stat base..base+creation_points, drawing from the point pool)
		if (const int row = band_at(y, stat_label_ys.data(), stat_count, line_height); row >= 0)
		{
			if (x >= left_arrow_x0 && x <= left_arrow_x1 && points_left() > 0 &&
			    m_stats[row] < stat_maximum)
			{
				++m_stats[row];
				return;
			}
			if (x >= right_arrow_x0 && x <= right_arrow_x1 && m_stats[row] > stat_minimum)
			{
				--m_stats[row];
				return;
			}
		}

		if (y >= button_y && y <= button_y + button_height)
		{
			if (x >= create_x && x <= create_x + button_width)
			{
				m_context.audio.play_ui_click();
				on_create();
			}
			else if (x >= cancel_x && x <= cancel_x + button_width)
			{
				m_context.audio.play_ui_click();
				on_cancel();
			}
		}
	}

	void character_create_screen::on_create()
	{
		if (m_request.active() || m_name.get_value().empty() || points_left() != 0)
		{
			return;
		}

		// optimistic send: the server re-validates everything and answers with a
		// verdict plus the refreshed character list
		hb::shared::net::character_create_request request;
		request.account = m_context.session.account;
		request.password = m_context.session.password;
		request.name = m_name.get_value();
		request.look = m_preview.look();
		for (std::size_t i = 0; i < request.stats.size(); ++i)
		{
			request.stats[i] = static_cast<std::uint8_t>(m_stats[i]);
		}
		if (!m_request.begin(request.serialize()))
		{
			finish_request("charcreate.failed_connect", false);
			return;
		}
		m_overlay.show_busy(lang::get("charcreate.title"), lang::get("charcreate.creating"));
	}

	void character_create_screen::on_cancel()
	{
		m_context.manager.set_screen<character_select_screen>();
	}

	void character_create_screen::finish_request(std::string_view lang_id, bool success)
	{
		m_request.finish();
		if (success)
		{
			m_overlay.show_message(lang::get("charcreate.title"), lang::get(lang_id),
			                       [this]() { m_context.manager.set_screen<character_select_screen>(); });
		}
		else
		{
			m_overlay.show_message(lang::get("charcreate.title"), lang::get(lang_id));
		}
	}

	void character_create_screen::update(double step_seconds)
	{
		m_overlay.update(step_seconds);
		m_boxes.update(step_seconds);

		m_preview_doll.update(step_seconds);
		m_turn_elapsed += step_seconds;
		if (m_turn_elapsed >= preview_turn_seconds)
		{
			m_turn_elapsed -= preview_turn_seconds;
			m_preview.turn(1);
		}

		std::vector<hb::shared::net::message> received;
		const server_request::status state = m_request.update(step_seconds, received);
		for (const auto& incoming : received)
		{
			const auto response = hb::shared::net::character_create_response::deserialize(incoming);
			if (!response.has_value())
			{
				continue;
			}
			using result = hb::shared::net::character_create_result;
			if (response->result == result::ok)
			{
				m_context.session.characters = response->characters;
			}
			switch (response->result)
			{
			case result::ok:
				finish_request("charcreate.created", true);
				break;
			case result::name_taken:
				finish_request("charcreate.failed_exists", false);
				break;
			case result::invalid_input:
				finish_request("charcreate.failed_invalid", false);
				break;
			case result::account_full:
				finish_request("charcreate.failed_full", false);
				break;
			case result::bad_credentials:
				finish_request("login.failed_credentials", false);
				break;
			case result::server_error:
			default:
				finish_request("charcreate.failed_server", false);
				break;
			}
			return;
		}
		if (state == server_request::status::failed)
		{
			finish_request("charcreate.failed_connect", false);
		}
	}

	void character_create_screen::render(renderer& target)
	{
		target.clear(color{0, 0, 0, 255});
		// 16:9 backdrop, cover-fit to fill the whole window (full image at 16:9, central 4:3 region at 4:3)
		m_context.ui_screens[ui_screens::character_create].draw_screen_cover(target, 0);

		// the three semi-transparent, darkened panels (form, preview, hint/actions)
		sprite& box = m_context.ui_widgets[ui_widgets::content_box];
		const content_box_style panel_style{.thick_frame = true,
		                                     .header = 0,
		                                     .bottom_ornament = false,
		                                     .fill_opacity = panel_fill_opacity,
		                                     .fill_darken = panel_fill_darken};
		draw_content_box(target, box, form_panel, panel_style);
		draw_content_box(target, box, preview_panel, panel_style);
		draw_content_box(target, box, hint_panel, panel_style);

		font& body_font = m_context.font_regular;

		// the title on a standalone label plate above the panels (same spot as character select)
		draw_standalone_title_plate(target, box, m_context.font_title, lang::get("charcreate.title"), view_width / 2,
		                            top_panel_y, title_gap);

		// the name label + input box
		body_font.draw_text(target, lang::get("charcreate.name"), name_label_x, 110, ink);
		m_boxes.render(target);

		// a stepper button drawn (scaled) centred on the row's text line and lit by mouse state
		sprite& steppers = m_context.ui_widgets[ui_widgets::steppers];
		const int line_height = body_font.get_line_height();
		const auto draw_stepper = [&](int cx, int text_y, std::size_t base_frame, int hit_x0, int hit_x1)
		{
			const rect dst{cx - stepper_size / 2, text_y + (line_height - stepper_size) / 2, stepper_size,
			               stepper_size};
			const bool hovered = m_context.mouse_x >= hit_x0 && m_context.mouse_x <= hit_x1 &&
			                     m_context.mouse_y >= text_y && m_context.mouse_y <= text_y + line_height;
			std::size_t frame = base_frame;
			if (hovered)
			{
				frame = base_frame + (m_mouse_down ? 2 : 1);
			}
			steppers.draw_scaled(target, frame, dst);
		};

		// appearance rows: label, current value, < / > arrow steppers
		const char* gender_value = m_gender == 1 ? "charcreate.gender_female" : "charcreate.gender_male";
		const std::array<std::string, 5> values{std::string(lang::get(gender_value)),
		                                        std::format("{}", m_skin + 1), std::format("{}", m_hair_style + 1),
		                                        std::format("{}", m_hair_color + 1),
		                                        std::format("{}", m_underwear_color + 1)};
		for (int row = 0; row < 5; ++row)
		{
			body_font.draw_text(target, lang::get(appearance_lang_ids[row]), label_x,
			                    appearance_label_ys[row], ink);
			body_font.draw_text(target, values[row], appearance_value_x, appearance_label_ys[row], value_ink);
			draw_stepper(left_stepper_cx, appearance_label_ys[row], ui_widgets::step_arrow_left_n, left_arrow_x0,
			             left_arrow_x1);
			draw_stepper(right_stepper_cx, appearance_label_ys[row], ui_widgets::step_arrow_right_n,
			             right_arrow_x0, right_arrow_x1);
		}

		const int remaining = points_left();
		const std::string points =
			std::vformat(std::string(lang::get("charcreate.points_left")), std::make_format_args(remaining));
		body_font.draw_text(target, points,
		                    label_x + (value_x - label_x) / 2 - body_font.measure_text(points) / 2 + 40,
		                    points_y, ink);

		// stat rows: label, value, + / - steppers (left = +, right = -, the original polarity)
		for (int row = 0; row < stat_count; ++row)
		{
			body_font.draw_text(target, lang::get(stat_lang_ids[row]), label_x, stat_label_ys[row], ink);
			body_font.draw_text(target, std::format("{}", m_stats[row]), value_x, stat_label_ys[row], value_ink);
			draw_stepper(left_stepper_cx, stat_label_ys[row], ui_widgets::step_plus_n, left_arrow_x0,
			             left_arrow_x1);
			draw_stepper(right_stepper_cx, stat_label_ys[row], ui_widgets::step_minus_n, right_arrow_x0,
			             right_arrow_x1);
		}

		// derived points, each value framed like an input box (original level-1 formulas, Game.cpp:23557-23565)
		{
			const int health = m_stats[1] * 3 + 2 + m_stats[0] / 2;
			const int mana = m_stats[4] * 2 + 2 + m_stats[3] / 2;
			const int stamina = m_stats[0] * 2 + 2;
			constexpr std::array<std::string_view, 3> derived_ids{"charcreate.health", "charcreate.mana",
			                                                      "charcreate.stamina"};
			const std::array<int, 3> derived_values{health, mana, stamina};
			for (int row = 0; row < 3; ++row)
			{
				body_font.draw_text(target, lang::get(derived_ids[row]), derived_label_x, derived_ys[row], ink);
				const rect vbox = derived_box_rect(row);
				target.fill_rect(vbox, derived_box_fill);
				draw_outline(target, vbox, derived_box_border);
				const std::string value = std::format("{}", derived_values[row]);
				body_font.draw_text(target, value, vbox.x + (vbox.width - body_font.measure_text(value)) / 2,
				                    vbox.y + (vbox.height - body_font.get_line_height()) / 2, value_ink);
			}
		}

		// the form's current state, under the stats: what is still required
		{
			std::string status;
			const color* status_color = &ink;
			if (m_name.get_value().empty())
			{
				status = lang::get("charcreate.status_name");
			}
			else if (points_left() > 0)
			{
				const int remaining_points = points_left();
				status = std::vformat(std::string(lang::get("charcreate.status_points")),
				                      std::make_format_args(remaining_points));
			}
			else
			{
				status = lang::get("charcreate.status_ready");
				status_color = &status_ready_ink;
			}
			body_font.draw_wrapped_centered(target, status, status_left, status_right - status_left, status_y,
			                                hint_line_height, *status_color);
		}

		// hover context in the hint panel: what the pointed-at thing does
		if (const std::string_view hint_id = hover_hint_id(); !hint_id.empty())
		{
			body_font.draw_wrapped_centered(target, lang::get(hint_id), hint_left, hint_right - hint_left, hint_y,
			                                hint_line_height, ink);
		}

		// the live preview: a player entity walking in the porthole, exactly as in game
		m_preview_doll.render(m_context.entities);

		// the equipment-panel portrait beside it, driven by the same appearance
		{
			const appearance::appearance_tints tints = appearance::tints_for(m_preview.look());
			const hb::shared::sprite_sheet::sprite_frame body_frame = m_panel_doll[0].get_frame(0);
			const int base_x = panel_doll_center_x - body_frame.width / 2 - body_frame.pivot_x;
			const int base_y = panel_doll_center_y - body_frame.height / 2 - body_frame.pivot_y;
			m_panel_doll[0].draw_tinted(target, 0, base_x, base_y, tints.skin);
			m_panel_doll[1].draw_tinted(target, 0, base_x, base_y, tints.underwear);
			m_panel_doll[2].draw_tinted(target, static_cast<std::size_t>(m_hair_style), base_x, base_y,
			                            tints.hair);
		}

		sprite& buttons = m_context.ui_widgets[ui_widgets::buttons];

		// the OPTIONAL archetype buttons: one kit button per preset (name shown raw). Clicking one fills the
		// stats with its spread; the player may ignore them entirely and allocate by hand.
		for (std::size_t i = 0; i < m_preset_rects.size(); ++i)
		{
			const rect& button = m_preset_rects[i];
			const bool hovered = button.contains(m_context.mouse_x, m_context.mouse_y);
			// the archetype name localized through the content cache (key 'archetype.<internal>.name'); falls back
			// to the raw internal name until loc_archetype is delivered (.claude/design/plans/partial/cache-system.md)
			const std::string label = m_context.content.localization().resolve(
				hb::shared::game::localization::ns_archetype, m_presets[i].name,
				hb::shared::game::localization::field_name, m_presets[i].name);
			draw_kit_button(target, buttons, m_context.font_label, button, label,
			                ui_widgets::kit_btn_l_normal, hovered, hovered && m_mouse_down);
		}

		// Create / Cancel in the hint panel
		const bool in_button_row =
			m_context.mouse_y >= button_y && m_context.mouse_y <= button_y + button_height;
		const auto over = [&](int x)
		{ return in_button_row && m_context.mouse_x >= x && m_context.mouse_x <= x + button_width; };
		const std::array<int, 2> button_xs{create_x, cancel_x};
		const std::array<std::string_view, 2> button_labels{lang::get("charcreate.button_create"),
		                                                     lang::get("charcreate.button_cancel")};
		for (int i = 0; i < 2; ++i)
		{
			const bool hovered = over(button_xs[i]);
			draw_kit_button(target, buttons, m_context.font_label,
			                rect{button_xs[i], button_y, button_width, button_height}, button_labels[i],
			                ui_widgets::kit_btn_l_normal, hovered, hovered && m_mouse_down);
		}

		m_overlay.render(target);
	}

#ifdef DEF_CLAUDE_TESTING
	std::vector<agent_widget> character_create_screen::agent_widgets()
	{
		// Every rect here is the one handle_event tests against: the stepper bands are the same
		// [arrow_x0, arrow_x1] x [row top, row top + line height] boxes, expressed as a rect (rect::contains
		// is inclusive on all edges, so the two are exactly the same box, not an approximation of it).
		const bool live = !m_overlay.is_active();
		const int line_height = m_context.font_regular.get_line_height();
		const auto stepper_rect = [line_height](int x0, int x1, int row_top)
		{ return rect{x0, row_top, x1 - x0, line_height}; };

		std::vector<agent_widget> out;
		add_widget_value(out, "char_create.name", widget_kind::text_field, lang::get("charcreate.name"),
		                 m_name.bounds(), field_value(m_name.get_value(), m_name.is_masked()), live);

		// appearance rows: a prev / next stepper each, wrapping - so neither is ever inert
		const std::array<std::string_view, 5> appearance_ids{"char_create.gender", "char_create.skin",
		                                                     "char_create.hair_style", "char_create.hair_color",
		                                                     "char_create.underwear"};
		const std::array<int, 5> appearance_values{m_gender, m_skin, m_hair_style, m_hair_color, m_underwear_color};
		for (int row = 0; row < 5; ++row)
		{
			const std::string_view label = lang::get(appearance_lang_ids[row]);
			add_widget_value(out, std::string(appearance_ids[row]) + "_prev", widget_kind::button, label,
			                 stepper_rect(left_arrow_x0, left_arrow_x1, appearance_label_ys[row]),
			                 std::format("{}", appearance_values[row]), live);
			add_widget_value(out, std::string(appearance_ids[row]) + "_next", widget_kind::button, label,
			                 stepper_rect(right_arrow_x0, right_arrow_x1, appearance_label_ys[row]),
			                 std::format("{}", appearance_values[row]), live);
		}

		// stat rows: LEFT stud is +, RIGHT stud is -, and each goes inert at its bound. Reported disabled
		// rather than omitted, because "the pool is empty" is precisely what a stuck test needs told.
		const std::array<std::string_view, 7> stat_ids{"char_create.str",  "char_create.vit", "char_create.dex",
		                                               "char_create.int",  "char_create.mag", "char_create.spi",
		                                               "char_create.agi"};
		const int remaining = points_left();
		for (int row = 0; row < stat_count; ++row)
		{
			const std::string_view label = lang::get(stat_lang_ids[row]);
			const std::string value = std::format("{}", m_stats[row]);
			add_widget_value(out, std::string(stat_ids[row]) + "_up", widget_kind::button, label,
			                 stepper_rect(left_arrow_x0, left_arrow_x1, stat_label_ys[row]), value,
			                 live && remaining > 0 && m_stats[row] < stat_maximum);
			add_widget_value(out, std::string(stat_ids[row]) + "_down", widget_kind::button, label,
			                 stepper_rect(right_arrow_x0, right_arrow_x1, stat_label_ys[row]), value,
			                 live && m_stats[row] > stat_minimum);
		}

		// the OPTIONAL archetype buttons, in their laid-out order, labelled through the content cache exactly
		// as they are drawn (raw internal name until loc_archetype is delivered)
		for (std::size_t i = 0; i < m_preset_rects.size(); ++i)
		{
			const std::string label = m_context.content.localization().resolve(
				hb::shared::game::localization::ns_archetype, m_presets[i].name,
				hb::shared::game::localization::field_name, m_presets[i].name);
			add_widget(out, "char_create.preset" + std::to_string(i), widget_kind::button, label,
			           m_preset_rects[i], live);
		}

		// Create is a SILENT no-op with an empty name or points still unspent (on_create returns early), which
		// is the exact failure widget discovery exists to remove - so it reports its real enabled state.
		add_widget(out, "char_create.create", widget_kind::button, lang::get("charcreate.button_create"),
		           rect{create_x, button_y, button_width, button_height},
		           live && !m_name.get_value().empty() && remaining == 0);
		add_widget(out, "char_create.cancel", widget_kind::button, lang::get("charcreate.button_cancel"),
		           rect{cancel_x, button_y, button_width, button_height}, live);
		set_widget_owner(out, 0, "screen:character_create");
		return out;
	}
#endif

} // namespace hb::client
