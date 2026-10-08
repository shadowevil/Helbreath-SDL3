#include "server/scripts/hook_context.h"

#include "server/scripts/script_entry.h"

#include "shared/util/units.h"

#include <cmath>
#include <stdexcept>

namespace hb::server::scripts
{

	const creature_view& hook_context::self() const
	{
		if (m_creature == nullptr)
		{
			throw std::logic_error("context.self() asked on a hook with no creature");
		}
		return *m_creature;
	}

	std::int64_t hook_context::now_ms() const
	{
		return std::llround(m_now_seconds * hb::shared::units::milliseconds_per_second);
	}

	const script_entry& hook_context::require_caller() const
	{
		if (m_caller == nullptr)
		{
			throw std::logic_error("a script's text call came from outside its subscriber");
		}
		return *m_caller;
	}

	void hook_context::set_subtitle(std::string_view key, std::optional<subtitle_colour> colour) const
	{
		m_world.set_subtitle(self().guid(), require_caller(), key, colour);
	}

	void hook_context::clear_subtitle() const
	{
		m_world.clear_subtitle(self().guid(), require_caller());
	}

	void hook_context::notify(std::uint32_t player_id, std::string_view key) const
	{
		m_world.notify(player_id, require_caller(), key);
	}

	void hook_context::announce(std::string_view key) const
	{
		m_world.announce(require_caller(), key);
	}

} // namespace hb::server::scripts
