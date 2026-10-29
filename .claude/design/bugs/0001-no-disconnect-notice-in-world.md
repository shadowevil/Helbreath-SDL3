# 0001 - a lost world connection is silent once you are in the world

> **Status (2026-10-29, HB-0773 sweep): FIXED - `in_game_screen::mark_connection_lost` opens `connection_lost_dialog`, whose acknowledge leaves to the menu (HB-0316, done). Code read, not re-run live.**

Logged 2026-09-04, seen by the user during a dev-server restart while standing in Aresden.

## What happens

The world server goes away - a restart, a crash, the network dropping - and the client **says
nothing and does nothing**. No disconnect message, no return to the menu, no timeout. The world
simply stops updating: creatures freeze, other players stop moving, and the local player still walks
around a world that is no longer there, because movement is predicted client-side. Nothing on screen
distinguishes this from a very quiet map.

## What should happen

The player is told the connection is gone, and is taken somewhere sensible - the login screen or the
character select - rather than left in a dead world. A timeout should also cover the case where the
socket stays open but the server stops answering, which is not the same failure and is not covered
either.

## Where it is

`src/client/in_game_screen.cpp`.

The connection already reports this correctly: `world_connection::pump()` returns a bool, and the
call site keeps it -

```cpp
// in_game_screen.cpp:6860
const bool alive = m_connection.pump(received);
```

but `alive` is read in exactly ONE place in the whole file -

```cpp
// in_game_screen.cpp:7596
if (!alive && m_phase == phase::connecting)
{
	hb::log::warning("world connection dropped before entry");
	mark_enter_failed();
}
```

`phase` is `connecting | entered | failed` (`in_game_screen.h:145`). So a drop is handled only while
still connecting. Once entry succeeds the phase is `entered`, that condition can never be true again,
and `alive` is computed every frame and thrown away for the entire in-world session.

So this is not a missing mechanism - the signal is already there and already plumbed to the call
site. What is missing is the `entered`-phase branch and whatever UI it should drive.

## Reproducing it

1. Log in and enter the world.
2. Stop the world server (`TaskStop` the dev-servers supervisor, or kill `worldserver.exe`).
3. Keep playing. The client stays in-world indefinitely, walks around, and reports nothing.

## Not known

- What the disconnect UI should be - a modal, a chat line, an immediate bounce to login. That is a
  design decision, not a defect detail.
- Whether the login server path has the same hole. Only the world connection was looked at.
- Whether a reconnect attempt is wanted, or a straight bounce to the login screen.
- Whether anything else silently ignores a `pump()` result the same way; only `in_game_screen` was
  checked.

## Notes

Reachable only in a debug/dev setting today because that is where servers get restarted under a
live client, but the fault is in shipping client code and a real player would hit it on any server
restart or network drop.
