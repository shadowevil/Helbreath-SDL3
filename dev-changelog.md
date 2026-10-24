## Fish-free canals, lamp glow fix, a light tone setting, and less rain

### Server (login/world)

**Changed**

- `sky.weather_weights` default (`sky_service.h`) and `bin/server/worldserver.json` go from `[45,20,18,10,7]` to `[58.75,15,13.5,7.5,5.25]`: each rain band is cut 25% and the difference goes to `none`, so rain's share drops from 55% to 41.25%. It is a live key, applied by the config reloader without a restart.

### Client

**Fixed**

- HB-0736: ambient fish spawn and pick goals only in visual water bodies that contain a map-water-flagged tile (`water_surface::build_fish_bodies`, a per-body 4-neighbour flood fill at map load; `water_surface::hosts_fish`). The Aresden and Elvine canals have no fish. The unflagged bodies on dglv2, fightzone5, fightzone7, middled1n and middled1x lose theirs too (user decision). Catching was already refused on canal tiles.
- HB-0739: authored object and tile lights draw their flame at the authored flame `x` instead of above the pool centre (`light_emitter::source_offset_x = x - ambient_x`, used by the visible-source draw and the shadow source). Building 1022's wall-lamp glows now sit on the lamp heads at every zoom; lamps 480 and 583 (offset 0) are unchanged.

**Added**

- HB-0737: a sky look for the kit slider (`slider_look::sky`: sun and moon over a midnight-noon-midnight well, HH:MM read-out). The Debug "Time of day" row uses it and holds the sky through the existing `agent_set_time_of_day` override. A kit "Server time" button releases it, and the newest writer wins over the shadow editor.
- HB-0740: Graphics "Light tone" dropdown (Warm default / Neutral, client.json `graphics.light_tone`, live). Neutral swaps `sun_tint()`'s day colours for `light_sun_fill_neutral` (white at noon) and `light_sun_horizon_neutral` (a faint peach at dawn and dusk); lamps, moon and night are unchanged. The enum lives in the new `light_tone.h`.
- HB-0737: session-only Debug toggles `debug_light_shafts` and `debug_clouds`; clouds off hides the cloud shadows and the shafts.

**Changed**

- `slider` gains a look, a read-out formatter, `set_enabled`, an arrow-key step and a read-out cached per step. The settings catalog gains `kind::sky_time` and `kind::action`, and both Settings surfaces route row events through one `handle_bound_event`. Front-end slider bridge reports carry `track`, `thumb` and `enabled`.

### Project

**Changed**

- The UI kit catalogue (`ui-kit.md`, `ui-kit/toggles-sliders-and-choices.md`) documents the slider's look, formatter, enable and key-step properties and the new row kinds.
- `water_painter/painter_data.py`: the comment no longer claims that a collision-apply step exists.
- `plans/worldserver_config_audit.md` records the new weather weights.

Summary: Client ambient fish are limited to fishable water bodies, the world's rain weights are cut 25%, and the Debug tab gains a sun and moon time-of-day slider with Server time, light-shaft and cloud toggles, built on a kit slider look. (2026-10-23)
