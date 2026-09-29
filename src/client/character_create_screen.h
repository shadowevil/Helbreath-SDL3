#pragma once

#include "doll.h"
#include "overlay.h"
#include "screen.h"
#include "server_request.h"
#include "sprite_collection.h"
#include "text_box.h"
#include "ui_colors.h"

#include "shared/game/direction.h"
#include "shared/game/player.h"
#include "shared/net/protocol.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::client
{

	// The create-character page: a name field, five appearance steppers, seven stats distributed from a
	// creation pool (optional archetype buttons fill a suggested spread), and a live preview of the player.
	class character_create_screen final : public screen
	{
	public:
		explicit character_create_screen(screen_context& context);

		void handle_event(const event& incoming) override;
		void update(double step_seconds) override;
		void render(renderer& target) override;
#ifdef DEF_CLAUDE_TESTING
		[[nodiscard]] std::vector<agent_widget> agent_widgets() override;
#endif

	private:
		// one built-in archetype: its raw internal name and its seven stats in the canonical order
		struct fallback_preset
		{
			std::string_view name;
			std::array<int, hb::shared::net::character_stat_count> stats{};
		};

		// the canonical stat order the wire, the rows and the presets share
		enum stat_index : std::size_t
		{
			stat_strength,
			stat_vitality,
			stat_dexterity,
			stat_intelligence,
			stat_magic,
			stat_spirit,
			stat_agility,
		};

		static constexpr color background_color{0, 0, 0, 255};

		// Three translucent panels (form, preview, hint + actions) under a title plate like character select;
		// the form content keeps the original page positions (Game.cpp:23489-23656).
		static constexpr int side_margin = 8;
		static constexpr int view_width = 640; // the logical view (the HD backdrop scales to fill it)
		static constexpr int top_panel_y = 72;    // the panels start here; the title plate rides just above
		static constexpr int panels_bottom = 470; // both columns end here, the button row well inside the frame
		static constexpr int title_gap = 2;
		static constexpr float panel_fill_opacity = 0.75f; // 25% transparent, like character select
		static constexpr float panel_fill_darken = 0.50f;  // then darkened 50%

		// the left FORM panel (name, appearance, stats, status, archetype buttons)
		static constexpr int form_panel_w = 314;
		static constexpr rect form_panel{side_margin, top_panel_y, form_panel_w, panels_bottom - top_panel_y};
		// the right column: the live preview over the hint / action panel
		static constexpr int column_gap = 4;
		static constexpr int right_x = side_margin + form_panel_w + column_gap;   // 326
		static constexpr int right_w = view_width - side_margin - right_x;         // 306
		static constexpr int preview_panel_h = 196;
		static constexpr rect preview_panel{right_x, top_panel_y, right_w, preview_panel_h}; // y 72..268
		static constexpr int hint_panel_y = 278;
		static constexpr rect hint_panel{right_x, hint_panel_y, right_w, panels_bottom - hint_panel_y}; // y 278..470

		// the form content, at the original page positions
		static constexpr rect name_rect{193, 108, 105, 18};
		static constexpr int label_x = 80;
		static constexpr int name_label_x = label_x;
		static constexpr int name_label_y = 110;
		static constexpr std::size_t name_max_length = hb::shared::net::character_name_size;
		static constexpr int value_x = 204;
		static constexpr int appearance_value_x = 190; // keeps "Female" clear of the steppers
		static constexpr std::size_t appearance_row_count = 5;
		static constexpr std::array<int, appearance_row_count> appearance_label_ys{156, 172, 188, 204, 220}; // text-line tops
		static constexpr int points_y = 245;
		static constexpr int points_nudge_x = 40; // the points line sits right of the label/value midpoint
		// the seven stat rows own the middle; the archetype buttons live at the panel bottom
		static constexpr std::array<int, hb::shared::net::character_stat_count> stat_label_ys{262, 278, 294, 310, 326, 342, 358};
		static constexpr int left_arrow_x0 = 236;
		static constexpr int left_arrow_x1 = 257;
		static constexpr int right_arrow_x0 = 259;
		static constexpr int right_arrow_x1 = 280;

		// the stepper buttons: the 30x30 art scaled down into the 16px row pitch with a small gap
		static constexpr int stepper_size = 14;
		static constexpr int left_stepper_cx = (left_arrow_x0 + left_arrow_x1) / 2;   // 246
		static constexpr int right_stepper_cx = (right_arrow_x0 + right_arrow_x1) / 2; // 269
		static constexpr std::size_t stepper_hover_frame = 1;   // frame offsets from a stepper's base frame
		static constexpr std::size_t stepper_pressed_frame = 2;

		// Create / Cancel in the hint panel
		static constexpr int button_width = 74; // kit L button size
		static constexpr int button_height = 17;
		static constexpr int button_y = 430;    // clear of the bottom frame
		static constexpr int action_gap = 16;
		static constexpr int actions_total = 2 * button_width + action_gap;
		static constexpr int create_x = hint_panel.x + (hint_panel.width - actions_total) / 2;
		static constexpr int cancel_x = create_x + button_width + action_gap;

		// The archetype buttons: a grid across the form panel's bottom band, as many per row as fit. The width
		// MUST be the kit button's native width - draw_kit_button does not stretch the art to the rect.
		static constexpr int preset_btn_w = 74;          // kit_btn_l native width (fits the longest name)
		static constexpr int preset_btn_h = 17;
		static constexpr int preset_btn_gap = 6;
		static constexpr int preset_row_gap = 4;
		static constexpr int preset_band_edge = 6;       // side inset within the form panel
		static constexpr int preset_band_bottom = 447;   // the bottom row's lower edge (level with Create/Cancel)

		// The built-in presets, used only when the cache carried none; they mirror the world.db
		// archetype_presets seed (each sums to 80) and show their raw internal names.
		static constexpr std::array<fallback_preset, 5> fallback_presets{{
			{"warrior", {16, 12, 12, 10, 10, 10, 10}},
			{"mage", {10, 12, 10, 15, 13, 10, 10}},
			{"archer", {10, 12, 13, 10, 10, 10, 15}},
			{"support", {10, 12, 10, 13, 10, 15, 10}},
			{"battlemage", {14, 13, 10, 13, 10, 10, 10}},
		}};

		// the live preview porthole and the equipment-panel portrait, inside the preview panel
		static constexpr int preview_x = 500;
		static constexpr int preview_y = 166;
		static constexpr int panel_doll_center_x = 410;
		static constexpr int panel_doll_center_y = 162;
		static constexpr double preview_turn_seconds = 1.1;
		static constexpr std::uint8_t facing_south = static_cast<std::uint8_t>(hb::shared::game::direction::south);
		static constexpr std::string_view panel_doll_group_male = "sprites/equip_doll_male";
		static constexpr std::string_view panel_doll_group_female = "sprites/equip_doll_female";
		// the portrait's layers: body, underwear, hair (one frame per hair style)
		static constexpr std::size_t body_layer = 0;
		static constexpr std::size_t underwear_layer = 1;
		static constexpr std::size_t hair_layer = 2;

		// The creation rules live with the wire format, so the steppers cannot build a character the server
		// would reject: every stat in [base, base + creation_points], the pool is the creation sum.
		static constexpr int stat_minimum = hb::shared::net::character_stat_base;
		static constexpr int stat_maximum = hb::shared::net::character_stat_base + hb::shared::net::character_creation_points;
		static constexpr int stat_pool = hb::shared::net::character_stat_creation_sum;
		static constexpr int stat_count = static_cast<int>(hb::shared::net::character_stat_count);

		static constexpr std::array<std::string_view, appearance_row_count> appearance_lang_ids{
			"charcreate.gender", "charcreate.skin", "charcreate.hair_style", "charcreate.hair_color",
			"charcreate.underwear"};
		static constexpr std::array<std::string_view, hb::shared::net::character_stat_count> stat_lang_ids{
			"charcreate.strength", "charcreate.vitality", "charcreate.dexterity", "charcreate.intelligence",
			"charcreate.magic", "charcreate.spirit", "charcreate.agility"};

		// text inks for the dark panel interior (like character select)
		static constexpr color ink = ui_colors::panel_hint;                // labels
		static constexpr color value_ink = ui_colors::panel_body;          // values
		static constexpr color status_ready_ink = ui_colors::dialog_good;  // "ready" - light green on dark

		// The derived Health / Mana / Stamina: the original's level-1 formulas (Game.cpp:23557-23565), each value
		// framed like the name input box.
		static constexpr std::size_t derived_row_count = 3;
		static constexpr int health_per_vitality = 3;
		static constexpr int mana_per_magic = 2;
		static constexpr int stamina_per_strength = 2;
		static constexpr int level_one_bonus = 2; // the original's level * 2, at level 1
		static constexpr int derived_box_w = 46;
		static constexpr int derived_box_h = 16;
		static constexpr int derived_box_inset_x = 6;
		static constexpr int derived_box_inset_y = 2;
		static constexpr color derived_box_fill{0, 0, 0, 170};
		static constexpr color derived_box_border{110, 104, 96, 255};
		static constexpr int derived_label_x = 445;
		static constexpr int derived_value_x = 550;
		static constexpr int derived_hover_width = 40; // past the value's x, the hover band's reach
		static constexpr int derived_row_height = 14;  // the hover band per row
		static constexpr std::array<int, derived_row_count> derived_ys{192, 208, 224};

		// the form-state lines under the stats, and the hover-context area in the hint panel
		static constexpr int status_left = 64;
		static constexpr int status_right = 282;
		static constexpr int status_y = 376; // below the seventh stat row, above the archetype-button band
		static constexpr int hint_left = 375;
		static constexpr int hint_right = 575;
		static constexpr int hint_y = 330;
		static constexpr int hint_line_height = 16;

		// the row whose band [top, top + height] contains y, or -1: the steppers and the hover hints share it
		[[nodiscard]] static int band_at(int y, std::span<const int> tops, int height);
		// the framed box behind a derived value
		[[nodiscard]] static rect derived_box_rect(int row);

		[[nodiscard]] int points_left() const;
		[[nodiscard]] std::string_view hover_hint_id() const;
		[[nodiscard]] std::string preset_label(std::size_t index) const; // localized, or the raw internal name
		void build_presets();            // adopt the server-sent archetype presets, or the built-in fallback
		void layout_preset_buttons();    // flow the archetype buttons across the form panel's bottom band
		void apply_archetype(int index); // fill m_stats from the preset at index (a no-op if out of range)
		void apply_preview_appearance();
		void load_panel_doll();
		void on_create();
		void on_cancel();
		void finish_request(std::string_view lang_id, bool success);

		void render_derived_points(renderer& target);
		void render_form_status(renderer& target);
		void render_panel_doll(renderer& target);

		hb::shared::game::player m_preview;
		doll m_preview_doll;
		sprite_collection m_panel_doll; // the equipment-panel portrait (equip_doll_*.pak)
		int m_panel_doll_sex = -1;      // which sex the loaded portrait belongs to
		double m_turn_elapsed = 0.0;

		text_box m_name;
		text_box_group m_boxes;
		overlay m_overlay;
		server_request m_request;

		int m_gender = 0; // 0 male, 1 female
		int m_skin = 0;
		int m_hair_style = 0;
		int m_hair_color = 0;
		int m_underwear_color = 0;
		// the seven primary stats, each from the base floor with the creation pool distributed on top
		std::array<int, hb::shared::net::character_stat_count> m_stats{stat_minimum, stat_minimum, stat_minimum,
		                                                               stat_minimum, stat_minimum, stat_minimum,
		                                                               stat_minimum};
		// the archetype buttons: from the cache (dev-authored in world.db) or the built-in fallback, each with
		// its laid-out rect in m_preset_rects (parallel to m_presets)
		std::vector<hb::shared::net::archetype_preset> m_presets;
		std::vector<rect> m_preset_rects;

		bool m_mouse_down = false; // left button held, so steppers/buttons can show a pressed state
	};

} // namespace hb::client
