#pragma once

#include "ui_slots.h" // stepper_kind
#include "content_box.h" // kit_button - the optional Max button
#include "events.h"
#include "renderer.h"
#include "ui_press_state.h"

#include <cstddef>
#include <cstdint>

// The UI kit's -/+ stepper (HB-0620): a decrement and an increment stud on the baked kit stepper art, each a
// press_state pressable. A left press steps once on the RELEASE inside (the kit's activation rule); with the
// hold_repeat property a middle press steps at once and then every repeat_interval until the middle button is let go
// anywhere (the Level-Up window's hold). The owner places the two studs (its rows put them in different orders and
// around different value read-outs), feeds the bounds, and reads the step back.
namespace hb::client
{

	class sprite;
	class sound_manager;

	// which pair of glyphs the studs carry
	enum class stepper_glyphs : std::uint8_t
	{
		minus_plus, // a value stepper: - decrements, + increments
		arrows,     // a cycler: < previous, > next
	};

	// one step the stepper fired: -1 / +1, whether it came from the hold (which always steps by one), and how far a
	// click goes (kit_stepper::click_amount of the modifiers handed to handle_event; 1 when none were)
	struct stepper_step
	{
		int direction = 0;
		bool from_hold = false;
		int amount = 1;
	};

	class kit_stepper
	{
	public:
		// the hold-repeat cadence: one step every 100 ms while the middle button is held
		static constexpr double repeat_interval = 0.1;

		// How far one click goes by the modifiers held: 1, Ctrl 5, Shift 10, Ctrl+Shift 100 (the kit's one step rule)
		static constexpr int step_plain = 1;
		static constexpr int step_ctrl = 5;
		static constexpr int step_shift = 10;
		static constexpr int step_ctrl_shift = 100;
		[[nodiscard]] static constexpr int click_amount(const input_modifiers& held)
		{
			if (held.ctrl && held.shift)
			{
				return step_ctrl_shift;
			}
			if (held.ctrl)
			{
				return step_ctrl;
			}
			return held.shift ? step_shift : step_plain;
		}

		// The optional Max button (HB-0784): a kit XS button right of the increment stud that the owner answers with
		// "the most there is" (the stepper only reports the click). Off until enabled.
		static constexpr int max_gap = 6; // the + stud -> the Max button
		void enable_max(bool enabled) { m_max_on = enabled; }
		[[nodiscard]] bool has_max() const { return m_max_on; }
		// the width a Max button adds to a group (gap + button), for centring
		[[nodiscard]] static int max_extent() { return max_gap + kit_button::frame_size(ui_widgets::button_width::xs).width; }
		void set_max_enabled(bool enabled) { m_max.set_enabled(enabled); }
		[[nodiscard]] const rect& max_bounds() const { return m_max.bounds(); }
		// seats the Max button after the increment stud, centred on its height (call after place)
		void place_max();
		// the Max click: true = consumed; `activated` is set on the firing release
		bool handle_max(const event& incoming, sound_manager& audio, bool& activated);
		void render_max(renderer& target, sprite& buttons, const kit_button_faces& faces) const;

		kit_stepper() = default; // a minus/plus stepper with no hold
		explicit kit_stepper(stepper_glyphs glyphs, bool hold_repeat = false)
			: m_glyphs(glyphs), m_hold_repeat(hold_repeat)
		{
		}

		// seats each stud: it draws into its rect, which is also what the pointer hits
		void place(const rect& decrement, const rect& increment)
		{
			place(decrement, increment, decrement, increment);
		}
		// the hit-area property: a stud drawn small inside a wider row band (character creation) takes the
		// pointer over the whole band
		void place(const rect& decrement, const rect& increment, const rect& decrement_hit, const rect& increment_hit)
		{
			m_decrement.box = decrement;
			m_increment.box = increment;
			m_decrement.hit = decrement_hit;
			m_increment.hit = increment_hit;
		}
		// the two studs flanking a field, each `size` square and centred on the field's height, `gap` clear of its
		// sides (a count field's layout: the one rule behind every -/+ box)
		struct flanking_studs
		{
			rect decrement{};
			rect increment{};
		};
		[[nodiscard]] static flanking_studs flank(const rect& field, int size, int gap)
		{
			const int stud_y = field.y + (field.height - size) / 2;
			return flanking_studs{rect{field.x - gap - size, stud_y, size, size},
			                      rect{field.x + field.width + gap, stud_y, size, size}};
		}
		// seats the studs `flank`ing `field`
		void place_around(const rect& field, int size, int gap)
		{
			const flanking_studs studs = flank(field, size, gap);
			place(studs.decrement, studs.increment);
		}
		// the rects the pointer hits (the drawn rects unless a wider hit area was placed)
		[[nodiscard]] const rect& decrement_bounds() const { return m_decrement.hit; }
		[[nodiscard]] const rect& increment_bounds() const { return m_increment.hit; }
		[[nodiscard]] bool decrement_hot() const { return m_decrement.pointer.hot(); }
		[[nodiscard]] bool increment_hot() const { return m_increment.pointer.hot(); }
		// an inert stud draws unlit and never steps; a press on it is still the stepper's
		void set_enabled(bool can_decrement, bool can_increment);

		// The pointer: true = consumed. `fired.direction` is set on a left release inside the stud that took the
		// press, or on a middle press when hold_repeat is on (which then repeats in update until the middle release).
		// `held` (the owner's modifiers) sets fired.amount for a click; the hold's steps are always one.
		bool handle_event(const event& incoming, stepper_step& fired, const input_modifiers& held = {});
		// the hold's repeat steps accrued this frame: a signed count (0 when nothing is held)
		[[nodiscard]] int update(double step_seconds);
		// a middle hold is live (the owner keeps the event stream so the release is heard anywhere)
		[[nodiscard]] bool holding() const { return m_hold_direction != 0; }
		// lets go of an armed press and stops a hold without stepping (a modal took the pointer)
		void cancel_press();
		void clear_hover();

		// `steppers` is the steppers sheet (ui_widgets::steppers); each stud is drawn into its placed rect
		void render(renderer& target, sprite& steppers) const;

	private:
		struct stud
		{
			rect box{};
			rect hit{};
			bool enabled = true;
			press_state pointer;
		};

		bool handle_stud(stud& target, const event& incoming, int direction, stepper_step& fired, int click_amount);
		void render_stud(renderer& target, sprite& steppers, const stud& which, ui_widgets::stepper_kind kind) const;

		stepper_glyphs m_glyphs = stepper_glyphs::minus_plus;
		bool m_hold_repeat = false;
		stud m_decrement;
		stud m_increment;
		bool m_max_on = false;
		kit_button m_max{ui_widgets::button_width::xs};
		int m_hold_direction = 0; // -1 / +1 while a middle hold repeats
		double m_hold_accum = 0.0;
	};

} // namespace hb::client
