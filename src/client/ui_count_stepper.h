#pragma once

#include "events.h"
#include "font.h"
#include "renderer.h"
#include "text_box.h"
#include "ui_stepper.h"

#include <cstddef>

// The UI kit's count field (HB-0672): a digits-only text box between a -/+ stepper pair, one number in [low, high].
// The modal "how many?" picker and the cooking window's count both stand on it, so the box, the studs, the clamping
// and the pointer routing live here once. The owner places it, feeds the events and reads value() back.
namespace hb::client
{

	class sprite;
	class sound_manager;

	class count_stepper
	{
	public:
		// the stud footprint and its gap to the field (the studs are drawn from the baked kit stepper frames)
		static constexpr int stud_size = 16;
		static constexpr int stud_gap = 8;
		// the field's height, one for every count field
		static constexpr int field_height = 20;

		explicit count_stepper(font& field_font);
		count_stepper(const count_stepper&) = delete;
		count_stepper& operator=(const count_stepper&) = delete;

		// the width of the whole group (stud, field, stud) for a field `field_width` wide
		[[nodiscard]] static constexpr int group_width(int field_width)
		{
			return stud_size + stud_gap + field_width + stud_gap + stud_size;
		}

		// the whole group with the optional Max button after it
		[[nodiscard]] static int group_width_with_max(int field_width) { return group_width(field_width) + kit_stepper::max_extent(); }

		// The optional Max button: it fills `set_max_target`'s number, or the top of the range when none was set.
		void enable_max() { m_stepper.enable_max(true); }
		void set_max_target(int target) { m_max_target = target; }
		void set_max_enabled(bool enabled) { m_stepper.set_max_enabled(enabled); }
		[[nodiscard]] const rect& max_bounds() const { return m_stepper.max_bounds(); }
		void render_max(renderer& target, sprite& buttons, const kit_button_faces& faces) const
		{
			m_stepper.render_max(target, buttons, faces);
		}

		// The field holds as many digits as `high` needs. The value in the field is NOT re-clamped: call set_value
		// (or commit) after changing the range if the typed number may now be out of it.
		void set_range(int low, int high);
		// the typed number clamped to the range; an empty field reads as `low`
		[[nodiscard]] int value() const { return m_field.number_value(m_low, m_high); }
		// clamps to the range and writes it into the field
		void set_value(int value);
		// Enter commits what was typed: the clamped number replaces the text
		void commit() { set_value(value()); }
		// whether each stud would step now (inert at the range ends and while locked)
		[[nodiscard]] bool can_decrement() const { return value() > m_low && !m_locked; }
		[[nodiscard]] bool can_increment() const { return value() < m_high && !m_locked; }
		// the studs go inert (a craft in hand); the field stays editable
		void set_locked(bool locked) { m_locked = locked; }

		// seats the field; the studs flank it
		void place(const rect& field);
		// Seats the whole group with its left stud at `group_x` (the field is field_height tall, `field_width` wide).
		void place_group(int group_x, int y, int field_width);
		// Seats the group, with the Max button, centred across `area` at row `y`.
		void place_centred(const rect& area, int y, int field_width);
		[[nodiscard]] const rect& field_bounds() const { return m_field.bounds(); }
		[[nodiscard]] const rect& decrement_bounds() const { return m_stepper.decrement_bounds(); }
		[[nodiscard]] const rect& increment_bounds() const { return m_stepper.increment_bounds(); }
		[[nodiscard]] const text_box& field() const { return m_field; }

		// Focus: the field owns the keys while active. A press elsewhere in the owner calls release_focus().
		void focus() { m_boxes.activate(0); }
		void release_focus() { m_boxes.deactivate_all(); }
		[[nodiscard]] bool focused() const { return m_field.is_active(); }

		// The pointer (true = consumed): a stud's release-inside steps the value, a press in the field focuses it and
		// places the caret, a move extends a drag-selection.
		// `held` sets how far a stud click steps (Ctrl 5, Shift 10, Ctrl+Shift 100); the Max button needs `audio`
		bool handle_event(const event& incoming, const input_modifiers& held, sound_manager& audio);
		// a key or typed character for the focused field (true = consumed)
		bool handle_key(const event& incoming) { return m_boxes.handle_event(incoming); }
		// only the field's share of the pointer (a drag-select extends past the field); the studs are not offered it
		bool handle_field_pointer(const event& incoming) { return m_boxes.handle_event(incoming); }
		void update(double step_seconds) { m_boxes.update(step_seconds); } // the caret blink
		void render(renderer& target, sprite& stepper_sheet);
		void cancel_press();
		void clear_hover() { m_stepper.clear_hover(); }

	private:
		void sync_studs(); // inert at the range ends and while locked

		int m_low = 1;
		int m_high = 1;
		int m_max_target = 0; // what Max fills; 0 = the top of the range
		bool m_locked = false;
		text_box m_field;
		text_box_group m_boxes;
		kit_stepper m_stepper;
	};

	// A read-only count box (a shop card's quantity between its studs): the number centred in a flat box.
	void draw_count_readout(renderer& target, font& face, const rect& box, int value);

} // namespace hb::client
