# 0005 - the "lost connection while entering the world" dialog cannot be dismissed

> **Status (2026-10-29, HB-0773 sweep): FIXED - every popup, disconnect included, has a clickable button that leaves to the menu (HB-0316, done). Code read, not re-run live.**

Logged 2026-09-04, found by the `test` agent during the chat system's phase 7 verification. Not
being fixed now because it is unrelated to the chat work that found it.

## What happens

When a connection is lost while entering the world, the client raises a notice and then strands the
player on it. There is no visible or clickable dismissal, and no automatic return to character
select - **despite the dialog's own text promising one**. The client has to be killed and relaunched.

Observed for 500+ seconds of repeated Enter, Escape and click attempts before the client was killed.

**Re-confirmed 2026-09-06 by the user, and it is worse than first logged.** The dialog also appears
when world entry is REJECTED rather than when a connection is genuinely lost - see bug 0016, where a
character with out-of-range stats is refused and the client reports it as a lost connection. So the
message is wrong about the cause AND the player cannot get back to character selection to try
another character. The two bugs compound: a single bad character row strands the client entirely,
and killing the process is the only way out.

## What should happen

Either the dialog dismisses to character select on any of the keys it implies, or - better, since
its text already says so - it returns there on its own after the stated delay. A notice that
promises an action it does not perform is worse than one that says nothing.

## How to reproduce

Not reduced to a reliable recipe. It was reached during multi-client testing, where a client was
mis-driven into character select with coordinates borrowed from a differently-sized window (see the
harness note in `.claude/docs/agent_bridge_playbook.md`) and lost its world connection mid-enter.
Any interruption of the world-enter handshake is the likely trigger.

## Where it lives

Unknown beyond "the client's world-enter failure path". Not located in source - the finding is
behavioural. `.claude/design/bugs/0001` is adjacent and may share a cause: it records that a lost world
connection is silent once you are already in the world, because `pump()`'s liveness result is only
read during the `connecting` phase. This one is the same handshake seen from the other side, so
whoever fixes either should read both.

## What is NOT known

- Which dialog it is, and whether it is a `dialog_manager` window or a screen-level notice.
- Whether the promised auto-return is implemented and failing, or was never wired at all.
- Whether the stuck state is the dialog or the screen underneath it - no input at all appeared to
  reach anything.
