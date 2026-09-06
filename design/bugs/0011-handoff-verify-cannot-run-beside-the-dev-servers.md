# 0011 - handoff_verify.ps1 hardcodes the dev servers' own ports, so it cannot run while they are up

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

## what is NOT known

- Whether `world_boot_verify.ps1` and `world_self_test_verify.ps1` share the fault. Both PASSED with
  the dev servers up, which suggests they either use different ports or do not bind at all, but
  neither was read.
- Whether anything runs these scripts unattended today. If something does, it has been capable of
  reporting a false pass for as long as the dev servers have been left running.
