#pragma once

#include "entity_renderer.h"

#include "shared/game/entity.h"

namespace hb::client
{

// A stationary entity presenter for UI screens: character-select slots, the
// creation preview, and anywhere else a character stands inside the interface
// looking exactly as it would in-game. The doll is agnostic about what it
// shows - it holds a reference to any entity and draws whatever that entity's
// state and appearance say, animating on the entity's own clock.
class doll
{
public:
	doll(hb::shared::game::entity& subject, int x, int y) : m_subject(&subject), m_x(x), m_y(y) {}

	hb::shared::game::entity& subject() { return *m_subject; }
	void set_subject(hb::shared::game::entity& subject) { m_subject = &subject; }
	void set_position(int x, int y) { m_x = x; m_y = y; }

	void update(double step_seconds) { m_subject->advance(step_seconds); }

	void render(renderer& target, entity_renderer& sprites)
	{
		sprites.draw(target, *m_subject, m_x, m_y);
	}

private:
	hb::shared::game::entity* m_subject;
	int m_x;
	int m_y;
};

} // namespace hb::client