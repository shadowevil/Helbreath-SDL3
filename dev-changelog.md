## Fishing splashes on the result and waits 10-30 seconds for a bite

### Server (login/world)

**Changed**

- Fishing wait widened from about 3-10 s to 10-30 s (HB-0730): `first_bite_min_seconds`/`first_bite_max_seconds` 2/5 -> 10/12 (the minimum wait) and `chance_gain_divisor` 40 -> 200 in `fishing_rules.h`.
- New `forced_pull_seconds` = 30 (stored per line in `fishing_job`) and `cap_bite_chance_percent` = 50: the dip due at the cap is a real pull or ends the line `lost`/`missed` on a 50/50 roll, and nibble gaps clamp to the cap, so every line resolves by 30 s with no wire change.
- World self-test block 8c2 asserts that 40 easy and 40 hard casts each resolve between 10 s and 30 s and that both cap outcomes occur; the chance-cap check now uses a 20 s dip; 3163/3163 pass.

### Client

**Added**

- `fishing_cast_splash` also plays at the bobber when a line ends `caught` or `lost` (`in_game_screen_fishing.cpp`, `handle_fishing_state`); `cancelled` stays silent (HB-0729).

**Changed**

- A viewer's first cosmetic bobber dip waits 10-12 s (`fishing_bobber::first_fake_min_seconds`/`first_fake_max_seconds`, `first_fake_gap()`), in step with the server's `first_bite_min/max_seconds`.

### Project

**Changed**

- `.claude/design/plans/fishing_profession.md` sect. 2 carries the new wait, divisor and 50/50 cap.

Summary: World fishing timing retuned to a 10-30 s band with a 50/50 cap in fishing_rules.h and self-test 8c2; the client adds the result splash and delays viewer fake dips to match (2026-10-22)
