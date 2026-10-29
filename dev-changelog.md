## Entering the world: grass and water tables read once a session (HB-0768)

### Client

**Fixed**
- HB-0768: the grass and water tile tables were re-parsed on every world entry: their read-once flags were `in_game_screen` members, and character select builds a new `in_game_screen` per entry. The tables, their read state and the grass cost log now live in `world_assets` (session lifetime), and a new loading stage (`loading.step_world_tables`, "grass and water") reads them before `assets_ready` when the matching setting is on; the map load keeps `ensure_*` as an on-demand fallback (a setting turned on later). Measured, Debug: the grass read (513.8 ms) now lands on the loading screen once per launch; a re-entry takes 163 ms Start-to-world (was ~554 ms of table read on top), a warp's map load 38.9 ms, and the first elvinecity entry 705 ms (incl. the 114.8 ms water scan). Release not measured. Audit ideas left open on the ticket: a per-tile water-mask cache, the holiday overlay per entry, warming lazy shaders.
