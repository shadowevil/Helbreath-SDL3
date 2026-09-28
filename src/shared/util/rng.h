#pragma once

#include <cstdint>
#include <random>

namespace hb::shared::util
{

	// The project's single pseudo-random generator, replacing the original's iDice rolling. mt19937_64 is
	// high quality and fast - one instance per system that needs rolls (creature stat rolls, loot, ...).
	// Deterministic given a seed (test-friendly); seed from a clock for production variety. Not
	// thread-safe: each owner holds its own.
	class rng
	{
	public:
		rng() = default;
		explicit rng(std::uint64_t seed_value)
		{
			m_engine.seed(seed_value);
		}

		void seed(std::uint64_t seed_value)
		{
			m_engine.seed(seed_value);
		}

		// Inclusive integer in [low, high]. Returns low for a degenerate/inverted range (high <= low), so a
		// fixed value (low == high) round-trips and callers never have to special-case it.
		[[nodiscard]] int range(int low, int high)
		{
			if (high <= low)
			{
				return low;
			}
			std::uniform_int_distribution<int> distribution(low, high);
			return distribution(m_engine);
		}

		// Real in [low, high). Returns low for a degenerate/inverted range.
		[[nodiscard]] double range_real(double low, double high)
		{
			if (high <= low)
			{
				return low;
			}
			std::uniform_real_distribution<double> distribution(low, high);
			return distribution(m_engine);
		}

		// True with probability p (clamped to [0, 1]); p <= 0 is never, p >= 1 is always.
		[[nodiscard]] bool chance(double p)
		{
			if (p <= 0.0)
			{
				return false;
			}
			if (p >= 1.0)
			{
				return true;
			}
			std::uniform_real_distribution<double> distribution(0.0, 1.0);
			return distribution(m_engine) < p;
		}

	private:
		// fixed default seed: a fresh rng is reproducible until explicitly reseeded
		std::mt19937_64 m_engine{0x9e3779b97f4a7c15ull};
	};

} // namespace hb::shared::util
