#include "object_editor_dialog.h"

#ifdef DEF_CLAUDE_TESTING

#include "ui_slots.h"
#include "lang.h"
#include "renderer.h"
#include "screen.h" // screen_context
#include "sprite.h"
#include "ui_colors.h"
#include "ui_count_stepper.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace hb::client
{

	namespace
	{
		using object_shadows::caster;

		constexpr float percent_factor = 100.0f; // a scale knob is edited as whole percent

		int percent_of(float value)
		{
			return static_cast<int>(std::lround(value * percent_factor));
		}

		float scale_of(int percent)
		{
			return static_cast<float>(percent) / percent_factor;
		}

		// The knob accessors a row points at, one template per kind of member. 0 reads as "no override" for the
		// two optional row knobs (auto-detected contact row, no crop).
		template <std::optional<int> caster::* member>
		int row_of(const caster& entry)
		{
			return (entry.*member).value_or(0);
		}

		template <std::optional<int> caster::* member>
		void set_row(caster& entry, int value)
		{
			entry.*member = value > 0 ? std::optional<int>(value) : std::nullopt;
		}

		template <int caster::* member>
		int offset_of(const caster& entry)
		{
			return entry.*member;
		}

		template <int caster::* member>
		void set_offset(caster& entry, int value)
		{
			entry.*member = value;
		}

		template <float caster::* member>
		int percent_get(const caster& entry)
		{
			return percent_of(entry.*member);
		}

		template <float caster::* member>
		void percent_set(caster& entry, int value)
		{
			entry.*member = scale_of(value);
		}

		// one press-and-release kit button: true when it took the event, the action run on activation. The owner type
		// comes from the action alone, so a base-class action (request_close) binds the derived dialog.
		template <typename owner_type>
		bool press_button(kit_button& button, const event& incoming, screen_context& ctx,
		                  std::type_identity_t<owner_type>& owner, void (owner_type::*action)())
		{
			bool activated = false;
			if (!button.handle_event(incoming, ctx.audio, activated))
			{
				return false;
			}
			if (activated)
			{
				(owner.*action)();
			}
			return true;
		}
	} // namespace

	object_editor_dialog::object_editor_dialog()
		: closable_dialog(dialog_id::object_editor, std::string(lang::get("object_editor.title")), dialog_tier::normal),
		  m_knobs{{
			  {"contact_row", "shadow_editor.contact_row", 0, row_knob_high, 1, &row_of<&caster::contact_row>,
			   &set_row<&caster::contact_row>},
			  {"crop_top", "shadow_editor.crop_top", 0, row_knob_high, 1, &row_of<&caster::crop_top>,
			   &set_row<&caster::crop_top>},
			  {"offset_x", "shadow_editor.offset_x", -object_shadows::max_offset, object_shadows::max_offset, 1,
			   &offset_of<&caster::offset_x>, &set_offset<&caster::offset_x>},
			  {"offset_y", "shadow_editor.offset_y", -object_shadows::max_offset, object_shadows::max_offset, 1,
			   &offset_of<&caster::offset_y>, &set_offset<&caster::offset_y>},
			  {"length", "shadow_editor.length", percent_low, percent_of(object_shadows::max_length), percent_step,
			   &percent_get<&caster::length>, &percent_set<&caster::length>},
			  {"squash", "shadow_editor.squash", percent_low, percent_of(object_shadows::max_squash), percent_step,
			   &percent_get<&caster::squash>, &percent_set<&caster::squash>},
			  {"strength", "shadow_editor.strength", 0, percent_of(object_shadows::max_strength), percent_step,
			   &percent_get<&caster::strength>, &percent_set<&caster::strength>},
		  }}
	{
		set_size(placeholder_width, placeholder_height);
		m_time.set_range(0.0f, 1.0f, time_step);
	}

	void object_editor_dialog::configure(std::uint16_t display_id, std::uint32_t gameobject_id, std::size_t placements,
	                                     double time01)
	{
		m_display_id = display_id;
		m_gameobject_id = gameobject_id;
		m_placements = placements;
		m_heading = std::vformat(lang::get("shadow_editor.target"), std::make_format_args(m_display_id));
		m_type_text = std::vformat(lang::get("object_editor.footprint_type"),
		                           std::make_format_args(m_gameobject_id, m_display_id, m_placements));
		m_status.clear();
		m_time.set_value(static_cast<float>(time01));
		m_time_text = time_text(m_time.value());
		pull_entry();
		rebuild_footprint_text();
	}

	void object_editor_dialog::set_footprint_actions(std::function<void()> on_revert_type,
	                                                 std::function<void()> on_clear_request)
	{
		m_on_revert_type = std::move(on_revert_type);
		m_on_clear_request = std::move(on_clear_request);
	}

	void object_editor_dialog::set_footprint_view(const footprint_view& view)
	{
		m_footprint = view;
		rebuild_footprint_text();
	}

	void object_editor_dialog::rebuild_footprint_text()
	{
		if (!m_footprint.cache_held)
		{
			m_tiles_text = std::string(lang::get("object_editor.footprint_no_cache"));
		}
		else
		{
			m_tiles_text = std::vformat(lang::get(m_footprint.edited ? "object_editor.footprint_tiles_edited"
			                                                         : "object_editor.footprint_tiles"),
			                            std::make_format_args(m_footprint.tiles));
		}
		m_revert_type.set_enabled(m_footprint.edited);
		m_clear.set_enabled(m_footprint.edited_types > 0);
	}

	void object_editor_dialog::pull_entry()
	{
		const caster* live = object_shadows::find(m_display_id);
		m_entry = live != nullptr ? *live : caster{};
		if (live == nullptr)
		{
			m_entry.casts = false; // an unlisted id casts nothing until Add
		}
		m_casts.set_value(m_entry.casts);
		refresh_buttons();
	}

	void object_editor_dialog::refresh_buttons()
	{
		m_add.set_enabled(!m_entry.casts);
		m_remove.set_enabled(m_entry.casts);
	}

	void object_editor_dialog::push_edit()
	{
		object_shadows::set_session_edit(m_display_id, m_entry);
		m_status.clear();
		refresh_buttons();
	}

	void object_editor_dialog::apply_knob(knob_row& row, int steps)
	{
		const int low = std::min(row.low, row.high); // a clamp with low above high is undefined
		const int value = std::clamp(row.get(m_entry) + steps * row.step, low, row.high);
		row.set(m_entry, value);
		push_edit();
	}

	void object_editor_dialog::add_shadow()
	{
		m_entry.casts = true;
		m_casts.set_value(true);
		push_edit();
	}

	void object_editor_dialog::remove_shadow()
	{
		m_entry.casts = false;
		m_casts.set_value(false);
		push_edit();
	}

	void object_editor_dialog::save()
	{
		std::string error;
		if (object_shadows::save_local_overlay(error))
		{
			m_status = std::string(lang::get("shadow_editor.saved"));
		}
		else
		{
			m_status = std::vformat(lang::get("shadow_editor.save_failed"), std::make_format_args(error));
		}
		pull_entry();
	}

	void object_editor_dialog::revert()
	{
		static_cast<void>(object_shadows::reload()); // the overlay file over the archive: every unsaved edit gone
		pull_entry();
		m_status = std::string(lang::get("shadow_editor.reverted"));
	}

	void object_editor_dialog::revert_type()
	{
		if (m_on_revert_type)
		{
			m_on_revert_type();
		}
	}

	void object_editor_dialog::clear_request()
	{
		if (m_on_clear_request)
		{
			m_on_clear_request();
		}
	}

	std::string object_editor_dialog::time_text(double time01)
	{
		return std::to_string(static_cast<int>(std::lround(time01 * percent_factor)));
	}

	std::vector<std::string> object_editor_dialog::tab_labels() const
	{
		return {std::string(lang::get("object_editor.page_shadow")), std::string(lang::get("object_editor.page_footprint"))};
	}

	void object_editor_dialog::on_open(screen_context& ctx)
	{
		// the Shadow tab's rows stack with layout_shadow's walk: id line, casts, the knobs, time, status, two button
		// rows; the Footprint tab is shorter, so the Shadow tab sizes the panel
		const int label_h = ctx.dialog_font_label.get_line_height();
		const int button_h = m_save.frame_size().height;
		m_content_h = pad + label_h + line_gap + row_h + static_cast<int>(knob_count) * row_h + row_h + line_gap +
		              label_h + line_gap + button_h + line_gap + button_h + pad;
		const int footprint_h = pad + footprint_text_lines * (label_h + line_gap) + button_h + pad;
		m_content_h = std::max(m_content_h, footprint_h);
		set_content_size(content_w, m_content_h, ctx);
	}

	void object_editor_dialog::update(double step_seconds)
	{
		dialog::update(step_seconds);
		for (knob_row& row : m_knobs)
		{
			const int steps = row.stepper.update(step_seconds);
			if (steps != 0)
			{
				apply_knob(row, steps);
			}
		}
	}

	bool object_editor_dialog::page_is_capturing() const
	{
		return std::ranges::any_of(m_knobs, [](const knob_row& row) { return row.stepper.holding(); });
	}

	int object_editor_dialog::page_content_height(int /*page*/) const
	{
		return m_content_h;
	}

	void object_editor_dialog::layout_page(int page, const rect& area, int /*top_y*/, screen_context& ctx)
	{
		if (page == footprint_page_index)
		{
			layout_footprint(area, ctx);
		}
		else
		{
			layout_shadow(area, ctx);
		}
	}

	void object_editor_dialog::layout_shadow(const rect& area, screen_context& ctx)
	{
		int y = area.y + pad + ctx.dialog_font_label.get_line_height() + line_gap;

		m_casts.set_bounds(rect{area.x + pad, y, area.width - 2 * pad, row_h});
		m_casts.set_box_on_right(true);
		y += row_h;

		const int group_x = area.x + area.width - pad - count_stepper::group_width(field_w);
		for (knob_row& row : m_knobs)
		{
			row.field = rect{group_x + count_stepper::stud_size + count_stepper::stud_gap,
			                 y + (row_h - count_stepper::stud_size) / 2, field_w, count_stepper::stud_size};
			row.stepper.place_around(row.field, count_stepper::stud_size, count_stepper::stud_gap);
			row.stepper.set_enabled(row.get(m_entry) > row.low, row.get(m_entry) < row.high);
			y += row_h;
		}

		// the time-of-day slider takes the right two thirds, its label the rest
		const int slider_x = area.x + area.width / 3;
		m_time.set_bounds(rect{slider_x, y, area.x + area.width - pad - slider_x, row_h});
		y += row_h + line_gap;
		y += ctx.dialog_font_label.get_line_height() + line_gap; // the status line

		const int button_h = m_save.frame_size().height;
		std::array<kit_button*, 2> first_row{&m_add, &m_remove};
		kit_button::place_centred_row(std::span<kit_button* const>(first_row), area, y, kit_button::pair_gap);
		y += button_h + line_gap;
		std::array<kit_button*, 3> second_row{&m_revert, &m_save, &m_close};
		kit_button::place_centred_row(std::span<kit_button* const>(second_row), area, y,
		                              kit_button::pair_gap);
	}

	void object_editor_dialog::layout_footprint(const rect& area, screen_context& ctx)
	{
		const int label_h = ctx.dialog_font_label.get_line_height();
		const int y = area.y + pad + footprint_text_lines * (label_h + line_gap);
		std::array<kit_button*, 3> row{&m_revert_type, &m_clear, &m_footprint_close};
		kit_button::place_centred_row(std::span<kit_button* const>(row), area, y, kit_button::pair_gap);
	}

	void object_editor_dialog::render_contents(renderer& target, int page, const rect& area, screen_context& ctx)
	{
		if (page == footprint_page_index)
		{
			render_footprint(target, area, ctx);
		}
		else
		{
			render_shadow(target, area, ctx);
		}
	}

	void object_editor_dialog::render_shadow(renderer& target, const rect& area, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		font& body = ctx.dialog_font_regular;

		label.draw_text_centered(target, m_heading, area.x, area.width, area.y + pad, ui_colors::panel_hint);

		m_casts.render(target, checkbox_font(ctx.fonts, window_scale(ctx)), body, lang::get("shadow_editor.casts"));

		sprite& steppers = ctx.ui_widgets[ui_widgets::steppers];
		for (const knob_row& row : m_knobs)
		{
			body.draw_text(target, lang::get(row.lang_key), area.x + pad,
			               row.field.y + (row.field.height - body.get_line_height()) / 2, ui_colors::panel_body);
			row.stepper.render(target, steppers);
			draw_count_readout(target, label, row.field, row.get(m_entry));
		}

		body.draw_text(target, lang::get("shadow_editor.time"), area.x + pad,
		               m_time.bounds().y + (row_h - body.get_line_height()) / 2, ui_colors::panel_body);
		m_time.render(target, ctx.ui_widgets[ui_widgets::scrollbar], label);

		const int status_y = m_time.bounds().y + row_h + line_gap;
		label.draw_text_centered(target, m_status, area.x, area.width, status_y, ui_colors::panel_hint);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_add.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.add"));
		m_remove.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.remove"));
		m_revert.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.revert"));
		m_save.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.save"));
		m_close.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.close"));
	}

	void object_editor_dialog::render_footprint(renderer& target, const rect& area, screen_context& ctx)
	{
		font& label = ctx.dialog_font_label;
		font& body = ctx.dialog_font_regular;
		const int step = label.get_line_height() + line_gap;
		int y = area.y + pad;
		label.draw_text_centered(target, m_type_text, area.x, area.width, y, ui_colors::panel_hint);
		y += step;
		body.draw_text_centered(target, m_tiles_text, area.x, area.width, y, ui_colors::panel_body);
		y += step;
		body.draw_text_centered(target, lang::get("object_editor.footprint_hint"), area.x, area.width, y,
		                        ui_colors::panel_body);
		y += step;
		body.draw_text_centered(target, lang::get("object_editor.footprint_pick_hint"), area.x, area.width, y,
		                        ui_colors::panel_body);
		y += step;
		label.draw_text_centered(target, m_status, area.x, area.width, y, ui_colors::panel_hint);

		sprite& buttons = ctx.ui_widgets[ui_widgets::buttons];
		m_revert_type.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.footprint_revert"));
		m_clear.render(target, buttons, ctx.dialog_button_faces(), lang::get("object_editor.footprint_clear"));
		m_footprint_close.render(target, buttons, ctx.dialog_button_faces(), lang::get("shadow_editor.close"));
	}

	bool object_editor_dialog::handle_page_event(const event& incoming, int page, screen_context& ctx)
	{
		return page == footprint_page_index ? handle_footprint_event(incoming, ctx) : handle_shadow_event(incoming, ctx);
	}

	bool object_editor_dialog::handle_footprint_event(const event& incoming, screen_context& ctx)
	{
		return press_button(m_revert_type, incoming, ctx, *this, &object_editor_dialog::revert_type) ||
		       press_button(m_clear, incoming, ctx, *this, &object_editor_dialog::clear_request) ||
		       press_button(m_footprint_close, incoming, ctx, *this, &object_editor_dialog::request_close);
	}

	bool object_editor_dialog::handle_shadow_event(const event& incoming, screen_context& ctx)
	{
		if (press_button(m_add, incoming, ctx, *this, &object_editor_dialog::add_shadow) ||
		    press_button(m_remove, incoming, ctx, *this, &object_editor_dialog::remove_shadow) ||
		    press_button(m_revert, incoming, ctx, *this, &object_editor_dialog::revert) ||
		    press_button(m_save, incoming, ctx, *this, &object_editor_dialog::save) ||
		    press_button(m_close, incoming, ctx, *this, &object_editor_dialog::request_close))
		{
			return true;
		}
		bool changed = false;
		if (m_casts.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_entry.casts = m_casts.value();
				push_edit();
			}
			return true;
		}
		if (m_time.handle_event(incoming, changed))
		{
			if (changed)
			{
				m_time_text = time_text(m_time.value());
			}
			if (changed && m_on_time)
			{
				m_on_time(static_cast<double>(m_time.value()));
			}
			return true;
		}
		for (knob_row& row : m_knobs)
		{
			stepper_step fired;
			if (row.stepper.handle_event(incoming, fired))
			{
				if (fired.direction != 0)
				{
					apply_knob(row, fired.direction);
				}
				return true;
			}
		}
		return false;
	}

	void object_editor_dialog::agent_page_widgets(std::vector<agent_widget>& out, screen_context& /*ctx*/)
	{
		if (footprint_page())
		{
			add_widget(out, "footprint_revert", widget_kind::button, lang::get("object_editor.footprint_revert"),
			           m_revert_type.bounds(), m_revert_type.enabled());
			add_widget(out, "footprint_clear", widget_kind::button, lang::get("object_editor.footprint_clear"),
			           m_clear.bounds(), m_clear.enabled());
			add_widget(out, "done", widget_kind::button, lang::get("shadow_editor.close"), m_footprint_close.bounds());
			return;
		}
		add_widget_value(out, "casts", widget_kind::checkbox, lang::get("shadow_editor.casts"), m_casts.bounds(),
		                 std::string(checkbox_value(m_casts.value())));
		for (const knob_row& row : m_knobs)
		{
			const std::string stem(row.id);
			const std::string value = std::to_string(row.get(m_entry));
			add_widget_value(out, stem + "_minus", widget_kind::button, lang::get(row.lang_key),
			                 row.stepper.decrement_bounds(), value, row.get(m_entry) > row.low);
			add_widget_value(out, stem + "_plus", widget_kind::button, lang::get(row.lang_key),
			                 row.stepper.increment_bounds(), value, row.get(m_entry) < row.high);
		}
		add_widget_value(out, "time", widget_kind::slider, lang::get("shadow_editor.time"), m_time.bounds(),
		                 m_time_text);
		if (!out.empty())
		{
			out.back().track = m_time.track_rect();
			out.back().thumb = m_time.thumb_rect();
		}
		add_widget(out, "add", widget_kind::button, lang::get("shadow_editor.add"), m_add.bounds(), m_add.enabled());
		add_widget(out, "remove", widget_kind::button, lang::get("shadow_editor.remove"), m_remove.bounds(),
		           m_remove.enabled());
		add_widget(out, "revert", widget_kind::button, lang::get("shadow_editor.revert"), m_revert.bounds());
		add_widget(out, "save", widget_kind::button, lang::get("shadow_editor.save"), m_save.bounds());
		add_widget(out, "done", widget_kind::button, lang::get("shadow_editor.close"), m_close.bounds());
	}

	void object_editor_dialog::cancel_page_press()
	{
		m_add.cancel_press();
		m_remove.cancel_press();
		m_revert.cancel_press();
		m_save.cancel_press();
		m_close.cancel_press();
		m_revert_type.cancel_press();
		m_clear.cancel_press();
		m_footprint_close.cancel_press();
		m_casts.cancel_press();
		m_time.cancel_press();
		for (knob_row& row : m_knobs)
		{
			row.stepper.cancel_press();
		}
	}

} // namespace hb::client

#endif
