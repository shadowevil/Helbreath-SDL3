#include "ui_badges.h"

#include "content_box.h"
#include "font.h"
#include "ui_math.h" // scaled_length, with_alpha

#include <algorithm>
#include <cmath>
#include <utility>

namespace hb::client
{
	namespace
	{
		constexpr double chip_hover_lift = 0.35; // how far a hovered chip's ink moves toward the panel's
	} // namespace

	std::string unread_badge_text(int count)
	{
		if (count <= 0)
		{
			return {};
		}
		if (count > badge_max_shown)
		{
			return std::to_string(badge_max_shown) + std::string(badge_overflow_suffix);
		}
		return std::to_string(count);
	}

	// ---------------------------------------------------------------- chips

	chip_metrics scaled_chip_metrics(float factor)
	{
		return chip_metrics{chip_face_height * factor, scaled_length(chip_pad_x, factor), chip_border,
		                    scaled_length(chip_height, factor)};
	}

	chip_metrics fitted_chip_metrics(int height)
	{
		const float box = static_cast<float>(height);
		return chip_metrics{box * chip_face_share, static_cast<int>(std::lround(box * chip_pad_share)), chip_border,
		                    height};
	}

	int measure_chip(font& face, std::string_view word, const chip_metrics& metrics)
	{
		return face.measure_text(word) + (metrics.pad_x + metrics.border) * 2;
	}

	void draw_chip(renderer& target, font& face, const rect& box, std::string_view word, const color& ink,
	               chip_look look, bool hovered, const chip_metrics& metrics)
	{
		color line = look == chip_look::off ? ui_colors::toggle_chip_off : ink;
		if (hovered)
		{
			line = ui_colors::mix_color(line, ui_colors::panel_body, chip_hover_lift);
		}
		color wash = ink;
		wash.a = look == chip_look::on ? ui_colors::toggle_chip_wash_alpha : 0;
		draw_pill_frame(target, box, wash, line, metrics.border);
		face.draw_text_shadowed(target, word, box.x + metrics.pad_x + metrics.border,
		                        box.y + (box.height - face.get_line_height()) / 2, line, ui_colors::text_shadow);
	}

	void toggle_chip::set_label(std::string label)
	{
		m_label = std::move(label);
		m_width = 0;
	}

	void toggle_chip::measure(font& face)
	{
		m_width = measure_chip(face, m_label, m_metrics);
		m_box.width = m_width;
	}

	void toggle_chip::render(renderer& target, font& face) const
	{
		draw_chip(target, face, m_box, m_label, m_ink, m_on ? chip_look::on : chip_look::off, m_pointer.hot(),
		          m_metrics);
	}

	bool toggle_chip::handle_event(const event& incoming, bool& changed)
	{
		changed = false;
		const bool inside = m_box.contains(incoming.x, incoming.y);
		if (incoming.type == event_type::mouse_move)
		{
			m_pointer.track(inside);
			return false; // the page's other hover hints need the same stream
		}
		if (incoming.button != mouse_button::left)
		{
			return false;
		}
		if (incoming.type == event_type::mouse_button_down)
		{
			return m_pointer.press(inside);
		}
		bool fired = false;
		if (incoming.type == event_type::mouse_button_up && m_pointer.release(inside, fired))
		{
			if (fired)
			{
				m_on = !m_on;
				changed = true;
			}
			return true;
		}
		return false;
	}

	// ---------------------------------------------------------------- unread badge

	badge_size measure_unread_badge(font& face, int count)
	{
		return measure_unread_badge(face, unread_badge_text(count));
	}

	badge_size draw_unread_badge(renderer& target, font& face, int count, int x, int y)
	{
		return draw_unread_badge(target, face, unread_badge_text(count), x, y);
	}

	badge_size measure_unread_badge(font& face, std::string_view text)
	{
		if (text.empty())
		{
			return badge_size{};
		}
		const int height = face.get_line_height();
		return badge_size{std::max(height, face.measure_text(text) + badge_pad_x * 2), height};
	}

	badge_size draw_unread_badge(renderer& target, font& face, std::string_view text, int x, int y)
	{
		if (text.empty())
		{
			return badge_size{};
		}
		const int text_width = face.measure_text(text); // measured once for the size and the centring
		const int height = face.get_line_height();
		const badge_size size{std::max(height, text_width + badge_pad_x * 2), height};
		// fully round: a badge is a disc and a long count a pill
		fill_rounded_rect(target, rect{x, y, size.width, size.height}, ui_corner_radius_round,
		                  ui_colors::unread_badge_fill);
		face.draw_text(target, text, x + (size.width - text_width) / 2, y, ui_colors::unread_badge_ink);
		return size;
	}

	// ---------------------------------------------------------------- presence dot

	void draw_presence_dot(renderer& target, int center_x, int center_y, bool online)
	{
		const rect dot{center_x - presence_dot_size / 2, center_y - presence_dot_size / 2, presence_dot_size,
		               presence_dot_size};
		if (online)
		{
			fill_rounded_rect(target, dot, ui_corner_radius_round, ui_colors::presence_online);
		}
		else
		{
			stroke_rounded_rect_crisp(target, dot, ui_corner_radius_round, ui_colors::presence_offline);
		}
	}

} // namespace hb::client
