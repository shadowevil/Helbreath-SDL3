#pragma once

#include "entity_renderer.h"

#include "shared/game/entity.h"

namespace hb::client
{

	// A stationary entity presenter for UI screens (character-select slots, the creation preview): it draws
	// whatever entity it holds exactly as in-game, animating on the entity's own clock.
	class doll
	{
	public:
		doll(hb::shared::game::entity& subject, int x, int y) : m_subject(&subject), m_x(x), m_y(y) {}

		hb::shared::game::entity& subject() { return *m_subject; }

		void update(double step_seconds) { m_subject->advance(step_seconds); }

		void render(entity_renderer& sprites)
		{
			sprites.draw(*m_subject, m_x, m_y);
		}

	private:
		hb::shared::game::entity* m_subject = nullptr;
		int m_x = 0;
		int m_y = 0;
	};

} // namespace hb::client
