# ambient audio: the world's day-night bed and weather layers (BUILT)

_Part of the decisions ledger. Index: `.claude/design/decisions.md`. New topic, filed from `ambient_director.cpp/h`
by the wave 2 batch 6b short-comments sweep (2026-09-28) - no existing doc covered the in-world ambience
director, which is a distinct system from the general sound engine (`sound-system.md`) and from the visual
weather it listens to (`shadows/sky-and-weather.md`)._

`ambient_director` owns the in-world time-of-day AMBIANCE bed and the weather layers on top of it - separate
from the persistent MENU bed the front-end screens own via `play_ambiance_bed`. It watches the server's day
fraction and crossfades the right nature bed in as the sky moves dawn -> day -> night, rotating between two
day and two night variations so the loop never feels static; three independent weather layers (rain, storm
rumble, positional thunderstrikes) fade in and out on top with the current map's precipitation. All fades
route through the mixer's per-voice director fade.

## the day/night bed

- **Phase boundaries are deliberately round, named, and easy to retune** - the server clock runs 0 at the
  start of the pre-dawn hour and wraps at the next dawn, so the day reads left-to-right with no wrap: a short
  dawn window, a long day, then night to the wrap. The user will tune the feel.
- **Every ambiance crossfade is >= 1s** (the user's rule) so a bed/variation swap is inaudible; the same window
  is the lead time the next variation begins before the current one ends, so day/night never sits on one
  track and a rotation never immediately repeats the same one.
- **Indoor and perpetual-night maps** (the `map_environments.json` classification) keep the time-of-day bed
  playing but heavily ducked - only a faint 15%-at-most bleed-through, since you are inside/underground and
  the outdoor nature ambiance should not dominate.
- A fresh voice fades in at its EFFECTIVE gain (enclosed-map floor x weather duck), not full, so a swap while
  indoors or mid-weather does not blare to 1 before ducking back down. The 1999 time-of-day stings play over
  the new bed but are skipped on the very first resolve, so entering the world does not announce a sunrise
  the player did not watch.
- Weather layers are updated BEFORE the bed re-applies its gain each frame, so the bed's duck reflects the
  current frame's rain/storm state rather than fighting it a frame later.

## the rain layer

Rain turns on at `rain_threshold` (0.40) and off at a lower `rain_stop_threshold` - hysteresis, so a value
hovering on the edge does not flicker the loop; a skyless map never rains (the screen zeroes `weather01` on
skyless maps). Rain-voice gain grows GRADUALLY with intensity on a curve exponent > 1 (keeps the light/medium
range quieter, pushing the swell toward heavy rain): the user's spec is "a few sprinkles ~ inaudible, heavy
rain at 1.0", so light rain stays a faint patter rather than a steady wash all the way to `rain_heavy_weather`
(0.85) where it reaches full gain.

The rain GROUP for a map differs by kind: outdoor cycle maps get the open curtain, indoor maps the muffled
variant, underground perpetual-night maps get none (there is no sky to rain from). The indoor route is
plumbed but DORMANT today, pending a future server "reference map" piece to feed sheltered rain from indoors
- it costs nothing to wire ready now.

## the storm rumble layer

The storm rumble rides the top precipitation band, turning on at `storm_threshold` (0.85) and fading out below
`storm_stop_threshold` (hysteresis against the on-threshold). Its gain scales by proximity: a building storm
(bottom of the band, `storm_distant_weather` 0.85) sounds DISTANT, an overhead one (`storm_overhead_weather`
1.00) is loud, linear between the two named endpoints.

## thunderstrikes

A real-thunder delay model: the strike's sound arrives `distance/speed` after the flash, approximated as a
per-tile delay so a far bolt cracks late and faint (the mixer also attenuates it by distance) while a near one
is almost immediate. `thunder_min_delay` (0.05s) guards against firing on the exact frame as the flash. A new
flash is a RISING EDGE of `flash_active`, gated to only fire during an actual storm so a stray flash outside
the storm band never cracks. Pending thunderstrikes are capped - past the cap, new strikes are dropped, since
a dense storm would only pile up overlapping cracks anyway.

A rain/storm/thunderstrike gain is only re-ramped when it moves by at least a minimum step, so the mixer is
not spammed with a fade every frame as `weather01` drifts.

## catalog groups (`sounds.json`, channel "ambiance")

The time-of-day bed groups: day and night each rotate between two tracks, dawn plays a single track once. A
held looping voice (the bed, and each of rain/storm) rotates between a group's variations the same way: pick
a random track, crossfade to the next `bed_crossfade_seconds` before it ends, avoid an immediate repeat.
