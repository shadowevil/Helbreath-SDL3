#pragma once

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

	// which pair of glyphs the studs carry
	enum class stepper_glyphs : std::uint8_t
	{
		minus_plus, // a value stepper: - decrements, + increments
		arrows,     // a cycler: < previous, > next
	};

	// one step the stepper fired: -1 / +1, and whether it came from the hold (which always steps by one)
	struct stepper_step
	{
		int direction = 0;
		bool from_hold = false;
	};

	class kit_stepper
	{
	public:
		// the hold-repeat cadence: one step every 100 ms while the middle button is held
		static constexpr double repeat_interval = 0.1;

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
		bool handle_event(const event& incoming, stepper_step& fired);
		// the hold's repeat steps accrued this frame: a signed count (0 when nothing is held)
		[[nodiscard]] int update(double step_seconds);
		// a middle hold is live (the owner keeps the event stream so the release is heard anywhere)
		[[nodiscard]] bool holding() const { return m_hold_direction != 0; }
		// lets go of an armed press and stops a hold without stepping (a modal took the pointer)
		void cancel_press();
		void clear_hover();

		// `kit` is the ui_kit sheet carrying the stepper frames; each stud is drawn into its placed rect
		void render(renderer& target, sprite& kit) const;

	private:
		struct stud
		{
			rect box{};
			rect hit{};
			bool enabled = true;
			press_state pointer;
		};

		// the frame offsets after a stud's normal frame
		static constexpr std::size_t hover_frame_offset = 1;
		static constexpr std::size_t pressed_frame_offset = 2;

		bool handle_stud(stud& target, const event& incoming, int direction, stepper_step& fired);
		void render_stud(renderer& target, sprite& kit, const stud& which, std::size_t normal_frame) const;

		stepper_glyphs m_glyphs = stepper_glyphs::minus_plus;
		bool m_hold_repeat = false;
		stud m_decrement;
		stud m_increment;
		int m_hold_direction = 0; // -1 / +1 while a middle hold repeats
		double m_hold_accum = 0.0;
	};

} // namespace hb::client
