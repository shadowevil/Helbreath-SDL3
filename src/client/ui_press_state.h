#pragma once

// The kit's pointer state for a press-and-release control (icon button, return pill, toggle chip): `hot` follows the
// pointer, `armed` is a press that began inside and fires only if the release lands inside too.
namespace hb::client
{

	class press_state
	{
	public:
		[[nodiscard]] bool hot() const { return m_hot; }
		[[nodiscard]] bool armed() const { return m_armed; }
		[[nodiscard]] bool pressed() const { return m_armed && m_hot; } // the held look

		void track(bool inside) { m_hot = inside; }
		// a left press: arms when it began inside, and a press anywhere else cancels a held one. Returns `inside`.
		bool press(bool inside)
		{
			m_armed = inside;
			return inside;
		}
		// a left release: false when nothing was armed; else disarms and sets `activated` when it landed inside
		bool release(bool inside, bool& activated)
		{
			activated = false;
			if (!m_armed)
			{
				return false;
			}
			m_armed = false;
			activated = inside;
			return true;
		}
		void disarm() { m_armed = false; }
		void clear()
		{
			m_hot = false;
			m_armed = false;
		}

	private:
		bool m_hot = false;
		bool m_armed = false;
	};

} // namespace hb::client
