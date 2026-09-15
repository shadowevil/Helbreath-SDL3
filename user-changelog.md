## Working rules brought up to date, the Wizard Tower magic shop planned, and server latency fixed and load-tested on this branch

**Fixed**
- The game server answers your actions noticeably faster, because it no longer oversleeps between checks for new messages.
- Two players can no longer end up standing on the same tile - arriving on a taken spot puts you on the nearest free one.
- The weather on a map you travel to shows the moment you arrive.
- Losing the connection while in the world now tells you so and lets you return to the menu, instead of leaving the world frozen.
- If entering the world fails, pressing Escape takes you back to character select instead of leaving you stuck.

Summary: the magic shop is planned but not built yet, and this branch also carries a server speed-up, load testing ahead of later networking work, and fixes for shared tiles, weather on arrival and dropped connections. (2026-09-15)
