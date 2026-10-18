#pragma once

#include <utility>

// Sets a bool for one scope and puts back what it held before, on every exit path (a re-entrant handler nests).
namespace hb::client
{

	class scoped_flag
	{
	public:
		explicit scoped_flag(bool& flag) : m_flag(flag), m_outer(std::exchange(flag, true)) {}
		~scoped_flag() { m_flag = m_outer; }
		scoped_flag(const scoped_flag&) = delete;
		scoped_flag& operator=(const scoped_flag&) = delete;

	private:
		bool& m_flag;
		bool m_outer = false;
	};

} // namespace hb::client
