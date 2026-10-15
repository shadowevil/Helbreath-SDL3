#include "server/scripts/script_entry.h"

#include "shared/util/log.h"

#include <format>

namespace hb::server::scripts
{

	script_entry::script_entry(script_type type, std::uint16_t id, std::string_view name, script_flags flags)
		: m_type(type), m_id(id), m_name(name), m_file_stem(std::format("{}_{}", script_type_prefix(type), name)),
		  m_flags(flags)
	{
	}

	bool script_entry::mark_faulted(std::string_view what)
	{
		if (m_faulted)
		{
			return false;
		}
		m_faulted = true;
		m_fault = what;
		return true;
	}

	void script_entry::record_fault(std::string_view what)
	{
		if (!mark_faulted(what))
		{
			return;
		}
		log::error("scripts: '{}' (id {}) disabled until restart - {}; its creatures, items and maps fall through to "
		           "the next script or the default code",
		           m_file_stem, m_id, what);
	}

	void script_entry::record_absent(std::string_view what)
	{
		if (!mark_faulted(what))
		{
			return;
		}
		log::debug("scripts: '{}' (id {}) skipped - {}", m_file_stem, m_id, what);
	}

	bool script_entry::take_slow_report()
	{
		const bool first = !m_slow_reported;
		m_slow_reported = true;
		return first;
	}

} // namespace hb::server::scripts
