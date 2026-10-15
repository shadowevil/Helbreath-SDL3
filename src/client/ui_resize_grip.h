#pragma once

#include "renderer.h"

// The UI kit's resize grip (HB-0560): the corner notches a resizable surface shows and the drag gesture behind
// them. The chat log and every resizable dialog (dialog.h min_size) draw and drive the same pieces.
namespace hb::client
{

	// a width and a height in logical px
	struct size_px
	{
		int width = 0;
		int height = 0;
	};

	inline constexpr int resize_grip_size = 9;
	inline constexpr int resize_grip_notch_gap = 3; // pitch of the diagonal notch lines drawn in it
	inline constexpr int resize_grip_notches = 3;
	inline constexpr int resize_grip_notch_thickness = 1;

	// the grip's square with its bottom-right corner at (right, bottom)
	[[nodiscard]] rect resize_grip_rect(int right, int bottom);

	// Three L-shaped notches running to the grip's bottom-right corner, `thickness` px wide in `ink` (the caller
	// folds any fade into the colour's alpha).
	void draw_resize_grip(renderer& target, const rect& grip, const color& ink,
	                      int thickness = resize_grip_notch_thickness);

	// One drag from a grab to a release: the size follows the pointer's travel from where it was grabbed.
	class resize_drag
	{
	public:
		void begin(int pointer_x, int pointer_y, const size_px& start);
		void end() { m_active = false; }
		[[nodiscard]] bool active() const { return m_active; }
		[[nodiscard]] const size_px& start_size() const { return m_start; }
		// The size the pointer asks for now; `scale` is the surface's draw scale, so a scaled window grows by the
		// logical travel and its corner stays under the cursor.
		[[nodiscard]] size_px size_at(int pointer_x, int pointer_y, float scale = 1.0f) const;

	private:
		static constexpr float min_draw_scale = 0.01f; // below this a scale is a caller fault; never divide by zero

		bool m_active = false;
		int m_grab_x = 0;
		int m_grab_y = 0;
		size_px m_start{};
	};

} // namespace hb::client
