#pragma once

#include "shared/util/claude_testing.h"

#ifdef DEF_CLAUDE_TESTING

#include "content_box.h" // kit_button
#include "dialog.h"
#include "object_shadows.h"
#include "ui_controls.h" // slider, toggle
#include "ui_stepper.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The in-game Object Editor (HB-0755, merging the HB-0680 shadow editor), a DEF_CLAUDE_TESTING authoring tool with two
// tabs for the picked object. Shadow: its display's shadow knobs as steppers, add / remove shadow, a time-of-day
// slider that previews the sun everywhere, and Save / Revert; edits preview live through
// object_shadows::set_session_edit and Save writes data/object_shadows.local.json. Footprint: which tiles its catalog
// type blocks; the owner toggles tiles from world clicks and saves data/object_footprints.local.json at once.
namespace hb::client
{

	struct screen_context;

	class object_editor_dialog : public closable_dialog
	{
	public:
		// what the Footprint tab reads; the owner pushes it after every change
		struct footprint_view
		{
			bool cache_held = false; // the footprint resource has arrived, so the type's tiles are known
			std::size_t tiles = 0;
			bool edited = false;     // an override replaces the type's footprint
			std::size_t edited_types = 0;
		};

		object_editor_dialog();

		// per pick: the object being edited and the sky t the slider starts at
		void configure(std::uint16_t display_id, std::uint32_t gameobject_id, std::size_t placements, double time01);
		// the slider moved: the owner freezes the sky at this t
		void set_on_time(std::function<void(double)> on_time) { m_on_time = std::move(on_time); }
		// Revert type / Clear all were pressed (Clear asks first)
		void set_footprint_actions(std::function<void()> on_revert_type, std::function<void()> on_clear_request);
		void set_footprint_view(const footprint_view& view);
		void set_status(std::string text) { m_status = std::move(text); }

		[[nodiscard]] std::uint16_t display_id() const { return m_display_id; }
		[[nodiscard]] std::uint32_t gameobject_id() const { return m_gameobject_id; }
		[[nodiscard]] bool footprint_page() const { return active_page() == footprint_page_index; }

		void on_open(screen_context& ctx) override;
		void update(double step_seconds) override;
		// world clicks reach the owner (picks and footprint toggles); the world stays undimmed so shadows can be judged
		[[nodiscard]] bool blocks_world_input() const override { return false; }
		[[nodiscard]] bool dims_world() const override { return false; }

	protected:
		[[nodiscard]] std::vector<std::string> tab_labels() const override;
		[[nodiscard]] int page_content_height(int page) const override;
		void layout_page(int page, const rect& area, int top_y, screen_context& ctx) override;
		void render_contents(renderer& target, int page, const rect& area, screen_context& ctx) override;
		bool handle_page_event(const event& incoming, int page, screen_context& ctx) override;
		void cancel_page_press() override;
		[[nodiscard]] bool page_is_capturing() const override;
		void agent_page_widgets(std::vector<agent_widget>& out, screen_context& ctx) override;

	private:
		// One stepper row: a knob read and written as an integer (percent for the scales).
		struct knob_row
		{
			std::string_view id;       // the bridge widget stem ("offset_x" -> offset_x_minus / offset_x_plus)
			std::string_view lang_key; // the row label
			int low = 0;
			int high = 0;
			int step = 1;
			int (*get)(const object_shadows::caster&) = nullptr;
			void (*set)(object_shadows::caster&, int) = nullptr;
			kit_stepper stepper{stepper_glyphs::minus_plus, true}; // the middle-button hold repeats
			rect field{};
		};

		static constexpr int shadow_page_index = 0;
		static constexpr int footprint_page_index = 1;
		static constexpr std::size_t knob_count = 7;
		// 0 reads as "no override" for the two row knobs (auto-detected contact row, no crop)
		static constexpr int row_knob_high = 4096;
		static constexpr float time_step = 0.01f; // the sky t moves in whole percent
		static constexpr int percent_step = 5;
		static constexpr int percent_low = 5;
		static constexpr int footprint_text_lines = 5; // heading, tiles, two hint lines, status

		// panel geometry, measured once in on_open and shared with layout_page
		static constexpr int content_w = 340;
		static constexpr int pad = 8;
		static constexpr int row_h = 24;
		static constexpr int field_w = 56;
		static constexpr int line_gap = 4;
		static constexpr int placeholder_width = 360;
		static constexpr int placeholder_height = 420;

		void layout_shadow(const rect& area, screen_context& ctx);
		void layout_footprint(const rect& area, screen_context& ctx);
		void render_shadow(renderer& target, const rect& area, screen_context& ctx);
		void render_footprint(renderer& target, const rect& area, screen_context& ctx);
		bool handle_shadow_event(const event& incoming, screen_context& ctx);
		bool handle_footprint_event(const event& incoming, screen_context& ctx);
		void apply_knob(knob_row& row, int steps);
		void push_edit();        // the entry changed: preview it
		void pull_entry();       // m_entry from the live table (after a revert or a configure)
		void add_shadow();
		void remove_shadow();
		void save();
		void revert();
		void revert_type();
		void clear_request();
		void refresh_buttons();
		void rebuild_footprint_text();
		[[nodiscard]] static std::string time_text(double time01);

		std::uint16_t m_display_id = 0;
		std::uint32_t m_gameobject_id = 0;
		std::size_t m_placements = 0;
		object_shadows::caster m_entry{};
		std::function<void(double)> m_on_time;
		std::function<void()> m_on_revert_type;
		std::function<void()> m_on_clear_request;
		footprint_view m_footprint{};
		std::string m_status;
		std::string m_heading;   // "Object <id>", built when the target changes
		std::string m_time_text; // the slider's reading, built when it moves
		std::string m_type_text; // the Footprint tab's heading, built when the target changes
		std::string m_tiles_text; // its tile count, built when the view changes
		int m_content_h = 0;

		std::array<knob_row, knob_count> m_knobs;
		toggle m_casts;
		slider m_time;
		kit_button m_add{ui_widgets::button_width::l};
		kit_button m_remove{ui_widgets::button_width::l};
		kit_button m_revert{ui_widgets::button_width::l};
		kit_button m_save{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_close{ui_widgets::button_width::l};
		kit_button m_revert_type{ui_widgets::button_width::l, kit_button_role::primary};
		kit_button m_clear{ui_widgets::button_width::l};
		kit_button m_footprint_close{ui_widgets::button_width::l};
	};

} // namespace hb::client

#endif
