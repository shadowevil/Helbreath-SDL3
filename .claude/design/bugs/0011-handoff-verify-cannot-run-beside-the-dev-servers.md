# 0011 - handoff_verify.ps1 hardcodes the dev servers' own ports, so it cannot run while they are up

> **Status (2026-10-29, HB-0773 sweep): UNKNOWN - `handoff_verify.ps1` was replaced by `handoff_verify.py` (via `verify_servers.py`); whether it still uses the dev servers' ports was not re-read.**

Logged 2026-09-05. Hit for real by the server agent during the player-state streaming work: the
script reported a failure that was a PORT COLLISION, not a defect in the code under test.

## what happens

`src/tools/scripts/handoff_verify.ps1` stands up its own login + world pair on fixed ports:

    handoff_verify.ps1:51   port                   = 18100
    handoff_verify.ps1:57   world_interserver_port = 18301
    handoff_verify.ps1:58   world_game_port        = 18201
    handoff_verify.ps1:62   port             = 18201
    handoff_verify.ps1:63   interserver_port = 18301

Those are the same ports the long-running dev servers hold. With the dev pair up, the script's own
instance fails to bind (`winsock error 10048`) and aborts.

**The dangerous part is not the failure - it is the shape of the failure.** The script's probe still
connects, because the port it dials is answered by the LIVE server, and it duly reports `HANDOFF OK`.
The assertion that then fails is a read of the aborted instance's log. So the run mixes a real
success against the wrong process with a failure against a process that never started, and the
verdict is meaningless in both directions.

## what should happen instead

Either the script picks free ports (or takes them as parameters, defaulting to an offset well clear of
the dev range), or it detects the collision up front and refuses to run with a clear message. Silently
probing a different server than the one it launched is the behaviour to eliminate, whichever route is
taken.

## how to reproduce

1. Start the dev servers (`src/tools/scripts/dev_servers.ps1`).
2. Run `src/tools/scripts/handoff_verify.ps1`.
3. Expect: `bind to port 18301 failed (winsock error 10048)`, a `HANDOFF OK` line from the probe, and
   then an assertion failure reading the log of the instance that never came up.

Confirmed on 2026-09-05 against worldserver PID 9928 / loginserver PID 18436, which held 18100, 18201
and 18301.

## what this cost, and why it is filed

The agent correctly reported `UNVERIFIED, not a pass` rather than reading `HANDOFF OK` and calling it
green. A less careful reader - or the same script in CI - would have recorded a pass. The script is a
verification tool, so a mode in which it can report success against the wrong process is worse than a
script that simply refuses to run.

## ANSWERED 2026-09-08: `world_boot_verify.ps1` SHARES THE FAULT, and it is worse there

Both open questions below were resolved by two independent findings on 2026-09-08, and they explain
each other.

- **`world_boot_verify.ps1:54` hardcodes 18201.** Same defect, same cause. Confirmed against
  worldserver pid 24052 holding 18201 and 18301.
- **`world_self_test_verify.ps1` does NOT share it.** It writes 18201 into its config, but
  `--self-test` never opens a listener, so it never binds. That is why it has always run clean beside
  the dev servers - luck of the code path, not a different port.

**AND THE TWO FAULTS COMPOUND INTO A FALSE PASS, which handoff_verify at least avoided.** A separate
agent found the same day that `world_boot_verify.ps1` printed `PASS: world registry seeded...` while
its own log held `[ERROR] world: inter-server listen failed on port 18301`. The reason the assertion
survived a server that never served: **every line the script asserts on is logged during
CONSTRUCTION**, before `run()` is entered. So the port collision kills the server, `run()` returns
early, and every string the script looks for has already been printed.

That is strictly worse than the handoff case this bug was filed for. There, the agent got an honest
`UNVERIFIED`. Here the script reports **PASS** - and it does so precisely when a developer is most
likely to run it, with the dev servers up.

## what is NOT known

- Whether anything runs these scripts unattended today. If something does, it has been capable of
  reporting a false pass for as long as the dev servers have been left running.

## Filed 2026-09-29: the probe half of the same defect, from the `handoff_probe` code comment

THE LOGIN PORT IS AN ARGUMENT, NOT A CONSTANT, and that is the whole point of the parameter. It defaulted to
`hb::shared::net::login_server_port` (18100) - the port the DEV PAIR holds - so this probe could not be pointed
anywhere else, and `handoff_verify.ps1` could not run beside the running dev servers. It did not fail cleanly
either: on 2026-09-09 its own servers died with winsock 10048 and the probe then walked into the LIVE world,
creating 'probehero' and entering the real map (worldserver.log, 23:58:51). A test that silently retargets
production is worse than one that refuses to start. This is the same defect, now fixed in all three scripts.
