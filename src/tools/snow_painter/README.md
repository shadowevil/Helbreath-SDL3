# snow painter (HB-0905, phase 1)

A local browser preview of winter snow on real maps: ground snow that is deep on grass and fades to nothing
beside it, footprints and trails that refill within seconds, snow caps painted per object art, and glints
that shine only in direct sun or moon light. It is a look-and-feel prototype for `.claude/design/plans/snow.md`
(sections 2-5 and 7). It changes no game data; it writes only its own caps file, its look file and its caches.

## 1. run

```
python src/tools/snow_painter/serve.py            # http://127.0.0.1:18570/
python src/tools/snow_painter/serve.py --stop     # stops the copy on that port (checks its health pid)
```

Options: `--port` (default 18570), `--world auto|mysql|seed` (where placed objects come from, as the grass
painter), `--hbacli <path>` (or the grass painter's env variable). The server binds to 127.0.0.1 only, checks the
Host header, and refuses any write without the `X-Snow-Painter: 1` header. Caches, the pid file and the log go
to `build/snow_painter/`.

`hbacli.exe` is not on this machine. The server falls back to `hbacs.exe`
(`hba-lib/projects/hbatool/Hba.Cli/bin/Release/net8.0/`), which takes the same inspect and extract commands.

## 2. what it does

The layout follows the grass painter: the object list on the left (`l` folds it), the cap editor in the middle, the
game view and the controls on the right. The splitters are remembered; `m` (or Full width) gives the editor the
whole window.

**Season clock.** A date slider over the whole year (snow lies 1 Nov .. end of Feb), a snowing toggle with a precipitation level, and a speed-up.
The level is `min(1, base(date) + accumulation x storm_cap(date))`; out of season it is 0. The starting
values come from snow.md section 3: Nov 0 -> 0.30 eased; Dec 1-7 0.30 -> 0.65 eased, then 0.65 through January;
Feb 0.65 -> 0 eased; storm cap +0.25 in Nov/Feb and +0.30 in Dec/Jan; build-up 2 h; settle-back 4 h (eased).
While it snows, accumulation builds by `precip / buildup_hours` per game hour, and it settles back afterwards.

**Ground snow.** Built per 256 px chunk from the client's own grass table (`data/grass_tiles.json` in
`general.hba`):
- Grass takes the full depth; ground beside grass takes light snow (`edge_light`) that eases to nothing over
  `fade_reach` tiles (a chamfer distance field, with a 96 px reach margin around the chunk).
- Drift noise, seeded per map, scales the depth (`drift_strength`, `drift_scale`).
- Shading takes slopes from the depth grid (clamped, so no dark outline at grass edges), with grain and a cool
  shadow tint.

**Blades bury.** The grass painter's bake is wrapped so each blade loses the snow depth at its root. Blades
under deep snow vanish, and the rest are shortened. The snow parameters are part of the bake key, so a change
re-bakes, debounced 400 ms.

**Interaction.** WASD or the arrows steer a body, and a click walks it. Three wanderers roam.
- **Footprints** (light snow, below `threshold`): alternating left and right, facing the direction of travel.
- **Trails** (deep snow): a pressed capsule with raised ridges either side.
- **Sinking**: bodies sink by `sink x depth`, with a snow fringe at the cut.

Marks go into a disturbance field of about 2 world px per texel (a 512x512 ring). Each mark fades out eased and
is gone `refill_s` (5 s) after it was made. **The bodies are stand-in sprites** (the UI says so); no character art
is used.

**Snow caps.** Pick an object in the list, Alt+click a placed one, or type a display id. The game view jumps to a
placed instance and outlines it (prev / next walk the instances, "k of N"; it says so when the map has none).
- **View**: Rendered (the cap exactly as the scene draws it, updated while you paint), Values (early red .. late
  blue over the art) or Art. Wheel zooms at the cursor; Fit, 1:1; pan with the middle or right button or space+drag.
- **Follow editor** (on by default, remembered): the game view shows the same part of the same placed instance the editor
  shows, so zooming or panning the editor zooms and pans the game view with it (at Fit the whole object is in view).
  Scaling is nearest neighbour. The game view's own limits (a smallest and a largest clip) hold it back and the status
  line says so. Off, the game view keeps its own scale. Steering the body hands the view back to the body.
- **Brush**: paints a value from early (it shows at shallow depth) to late (it shows only at deep snow), plus an
  erase brush, on opaque pixels only. **Softness** fades the brush from its hard core (inner ring) to its radius
  (outer ring); **Strength** is how far one stroke moves a pixel toward the brush value, so repeated strokes build
  up. The soft rim gathers snow later, so a soft edge shows as the cap growing outward with depth. Wand and Snap
  pick by colour. The brush settings are remembered.
- **Suggest**: asks the server (`/api/caps/suggest`, `cap_suggest.py`) for a whole cap in one undoable step. It tells
  roof from wall per art (seed bands under the silhouette top and above its foot, scored on blurred colour, texture
  and long vertical lines), drops windows and doors by shape, smooths the edge with disk shapes, and fills values
  per roof run: early at the ridge, later toward the eave, with broad noise. Narrow spires get a late dusting; trees
  get early canopy tops. **Suggest (simple)** is the old local fill (tops and ledges first).
- **Roof pick** (R): click a roof plane to fill it with run-based values (`/api/caps/pick`); Shift+click adds planes
  to the same pick; with Erase on it clears them. The region grows on blurred colour and texture and stops at plane
  edges; the Wand slider widens or narrows it. One pick holds up to 12 distinct clicks. An edit made after a pick
  (a stroke, Suggest, Undo, Revert, Wand) ends it, so the next Shift+click starts a new pick and the edit stays.
- Suggest and Roof pick need **numpy, Pillow and scipy** (`pip install numpy pillow scipy`). serve.py loads
  `cap_suggest.py` on the first request (a missing module answers 503: Roof pick reports it, Suggest falls back to
  Suggest (simple)), but the painter needs all three to start anyway: it reads maps through the grass painter's
  `grass_data.py`, which imports numpy, Pillow and (via `grass_classify.py`) scipy. The server caches each art's features per art version (re-exported art is rebuilt) for the last
  4 display ids and about 3 M art px in all.
- Undo / redo, Revert, and a saved / unsaved badge.
- **Depth**: a scrubber with 0.30 / 0.65 / 1.00 buttons, or follow the scene.
- **Bank shade**: how dark this object's drift bank shades (0.20 when unset), stored in its cap entry.
- **Shading**: every roof face keeps its brightness relative to its neighbours (a pyramid shows its lit face, its
  shaded face and the hip between them). The capped pixels' light, read as a ratio, goes through a median and an
  edge-preserving bilateral smooth (tile texture and weathering go, face edges stay as soft creases), then the cap's
  own range maps into the snow's: the main lit face near white, darker faces down to a soft blue-grey. A low height
  field adds the snow's own volume.
- **Save** writes `painted_snow_caps.json`. The caps also draw on every placed object of that display id.

**Shine.** Glints are facets on a jittered grid. One lights only when the sun or moon reaches it directly: it
is not in shadow (a short march toward the light), not under a blade, not pressed, and not under a body. It is
brightest inside the movable stand-in shaft (Shift+click). Glints twinkle with pan and light angle, and the
brightest ones get a soft bloom. Moon glints are cooler and dimmer.

**Snow intensity** (0..1, a client cost setting). It never changes where the snow lies; each cut-off is a named
constant in `snow_layer.js`.

| constant | value | below it |
|---|---|---|
| `DRIFT_FINE_FROM` / `DRIFT_MID_FROM` | 0.75 / 0.35 | coarser drift and depth texels |
| `DISTURB_FINE_FROM` | 0.6 | coarser disturbance texels |
| `FOOTPRINT_THIN_BELOW` / `TRAIL_THIN_BELOW` | 0.5 / 0.5 | every other print or trail stamp |
| `GLINT_CROSS_FROM` / `GLINT_BLOOM_FROM` | 0.7 / 0.5 | glints lose their cross, then their bloom |
| `FLAT_BELOW` | 0.05 | a flat lit pass that keeps the grass-edge fade; hard caps; no disturbance, trails or sinking; sparse cheap glints (`GLINT_SPARSE_SCALE` 3) |

The frame-cost readout under the view is a **browser measurement**, not a client number.

**Scenes** (used for the proof screenshots): URL parameters `map, x, y, date=MM-DD, acc, intensity, moon, theta,
blades, shaft, still=1, walk=dx,dy;..., shots=ms,..., capture=name, cap=<display id>, capdepth, caption`. The page
waits for its bakes, runs the walk, then posts each capture to `/api/capture`, which writes
`build/screenshots/snow_painter_<name>.png`.

## 3. files and formats

| file | what |
|---|---|
| `serve.py` | HTTP server: static files, the grass painter's JS (served read-only), map, atlas and frame routes, caps and looks writes, captures |
| `snow_data.py` | data layer: grass table extract, map views, caps load and save, look specs and the look file writer |
| `snow_core.js` | pure maths shared by the page and the worker: season curve, drift noise, blade burial and the bake patch |
| `snow_worker.js` | the bake worker: loads the grass painter's worker, then patches its bake for burial |
| `snow_layer.js` | ground snow chunks, the disturbance field, caps on objects, glints, intensity tiers |
| `caps.js` | the cap editor |
| `app.js`, `index.tpl`, `style.css` | the page |
| `painted_snow_caps.json` | authored caps per display id |
| `bin/client/dev/snow_look.local.json` | the look file with named presets (created on the first save) |

**Reused from the grass painter, unchanged and read-only**: `grass_core.js`, `sim.js`, `sim_worker.js` (blade
bake and draw, WebGL2), and the Python `grass_data` / `painter_data` / `frame_data` modules (map, world and atlas
loading). Their cache paths are redirected to `build/snow_painter/`. Everything in the table above is new.

**`painted_snow_caps.json`** is authored JSON: tab indent, no empty lines, one line ending, one cap per line.

```
{
	"version": 1,
	"caps": [
		{"display_id": 387, "w": 56, "h": 169, "rle": "<base64>"}
	]
}
```

`rle` is base64 over (run, value) byte pairs, row-major across the frame's `w x h`. The value is 0 for no cap,
and 1..255 for the depth at which the pixel turns white (1 = earliest, 255 = latest). The server checks the size
against the frame's metadata. An empty mask removes the cap. The two caps in the file now (387, a lamp; 1021, a
building) are script-generated samples for the proofs (roof planes and ledges only), not authored art: the user
paints the real ones. A cap draws on a canvas `CAP_PAD` (8) px larger than the frame on every side, so its overhang
and raised top can pass the silhouette.

**Client export** (`export_caps.py`, phase 5): `python src/tools/snow_painter/export_caps.py` bakes every cap for the
game into `build/snow_painter/export/snow_caps.bin`, which goes into `general.hba` as `data/snow_caps.bin` (Workbench
`add_file`, then `save_archive` with the archive named). It reads each capped object's art from `tiles.hba` (its own
frame cache under `build/snow_painter/export/`, so the painter's cache is untouched) and runs the depth-independent half
of the cap look offline, number for number with `snow_layer.js`: `smoothValues`, `rimCover`, `faceMap` + `softenFace`,
the dusting relief and `capHeight`'s slopes. The face plane was checked against `capRange` run in node on 1028 (all
315,099 px identical). The client (`src/client/snow_caps.*`) only thresholds those fields against the depth and
composites `capRender`, `overhangs` and `edgeStrip` per depth step on a worker. The format (little endian): `HBSC`, u16
version 1, u16 count; per cap u16 display id, u16 art w and h, i16 rect left and top, u16 rect w and h (the capped px
plus 16 px, clipped to `CAP_PAD` past the art), u8 bank shade x255, u8 flags (0), u32 capped px; then two rect-sized
planes, the art's alpha and the threshold (0 uncapped, else the smoothed value), and six per-capped-px planes in raster
order: rim x255, face light x255, relief (int8, +-0.06), slope x and y (int8, +-0.25) and the eave slope (int8, +-1).
It prints each cap's bake cost (1028: about 5.3 s and 4.2 MB raw, about 0.8 MB once the archive compresses it).

The same run writes the drifts' bases (`--bases-out`, default `build/snow_painter/export/snow_bases.bin`), added to
`general.hba` as `data/snow_bases.bin` the same way. It holds `baseOf`'s art half and `baseLip`'s wall light for every
object display id that is not only a decal; the footprint gate stays in the client (`src/client/snow_bases.*`), which
owns the footprints. The format (little endian): `HBSB`, u16 version 1, u16 count, u8 strip rows up (41) and down (2);
per entry u16 display id, u16 art w and h, u8 bank shade x255, u8 flags (0), u16 column count; per column u16 art x and
i16 its lowest px with alpha >= 128; then per column a strip of up + 1 + down bytes, top down from `up` rows above that px, each 0 (no art) or
1 + the wall light min(1, mean / ref) x 254. The whole table bakes in about 2.1 s (666 entries, 3.1 MB raw).
Re-run it and re-add the entry after any cap is saved.

**How a cap looks** (snow.md sect. 4, `capImage`): under full cover the snow is opaque. Its light comes from the
art's luminance blurred wide (`CAP_SHADE_RADIUS`, twice), so you see the shadowed plane and the shade under ridges
and beside chimneys, never tile rows or seams. The art's own detail shows only while the cover is a dusting
(`CAP_OPAQUE_SPAN` past a pixel's value). The layer is `cap_thickness` px thick at full cover, built from the
painted value plus the depth: it stands proud of the roof's upper edges and shows as the overhang's side face on
the lower edges.

**One rule for every snow edge** (`edgeStrip`): a boundary is drawn as a small soft volume, never a painted line.
It has a lit crest, a face that falls off gradually toward `edge_shade` with the faint blue, anti-aliased ends
and a thin contact line where it meets the art. The four shared sliders are `edge_height`, `edge_wave`,
`edge_shade` and `edge_contact`. Users so far:
- the front mound at every object's base (`baseLip`);
- the cap overhang and the cap's raised top (`overhangs`).

Ground edges are not yet on it: the step-down onto stone, the shore against water, trail walls and body feet are
still shaded by the heightfield shader. Moving them onto the same profile is open.

**Drifts against objects**: a bank on the ground (`bank_width`, `bank_height`, `unevenness`) falls as
(1 - d / width)^2 from the object's base. It widens with depth (x 0.7 .. 1.3) and shades at its object's bank shade
(`bank_shade` in the cap entry, set with the cap editor's Bank shade slider; `BANK_SHADE_DEFAULT` 0.2 without one)
of its height, added after the surface blur so its face stays attached to the wall. In front of the base stands
a mound (`wrap_height`), drawn after the object in its depth slot. Its crest is capped at `MOUND_MAX_PX` x
`edge_height` (14 art px; up to 1.3x where the base steps, `MOUND_OVER_CAP`) and averaged along the base, so the art's stair-stepped bottom never shows. A post or
pillar foot gets a dome.

**`snow_look.local.json`** follows the grass look file (`grass_look_menu.md`): `{format, revision, active, base,
presets: [{name, look: {server: {...}, client: {...}}}]}`. The writer re-reads the file, checks the revision,
makes one change, adds 1 to the revision, writes a temp file and replaces the original. **Server values**:
`nov_end_depth, peak_depth, peak_ramp_days, feb_end_depth, cap_light, cap_heavy, buildup_hours, settle_hours`.
**Client values**: `depth_px, drift_strength, drift_scale, fade_reach, edge_light, cover_px, grain, shade, glint,
glint_density, bloom, threshold, refill_s, trail_depth, ridge, sink, cap_edge`.

## 4. proposed client mapping

- **Level**: the server owns the season curve and accumulation (the server values above, in its world config)
  and sends one level per map. The client turns the level into pixels with `depth_px`.
- **Burial**: subtract the root depth in the existing grass chunk bake, as `snow_core.bury` does. The level,
  quantised to 0.02, becomes part of the bake key.
- **Fade and drift**: a per-chunk distance field built next to the grass bake, plus a world-space noise uniform
  seeded per map; the ground snow is one baked texture per chunk.
- **Disturbance**: a ring texture about 2 px per texel around the player, holding (amount, stamp time). The
  shader shows `amount x ease(1 - age / refill_s)`, so a refill costs nothing on the CPU. `threshold` picks
  footprint or trail.
- **Caps**: baked per display id into a mask sheet beside the art (the value channel as above). The shader
  shows a pixel when the level passes its value, with a soft edge.
- **Cap look**: the blurred-luminance shade and the per-column edge strips are baked once per (display id, level
  step) into the cap sheet, just as `capCanvas` caches them here. The game only blits them.
- **Front mound** (for snow.md): bake it per (display id, level step) from the object's base line (per column,
  the lowest opaque px inside its footprint). Draw it as a second sprite right after the object, in the
  object's own depth slot, so a body in front still covers it and it hides the wall's foot. The ground bank is
  part of the chunk's depth texture: a distance field to the base pixels, added after the surface blur. The
  mound's feathered foot then meets it with no seam.
- **Shine**: a sparse glint pass gated by the light map's direct-light term, scaled by the shaft.
- **Intensity**: the constants in section 2 become client settings tiers.

## 5. measured cost

A browser measurement in the hidden in-app pane (rAF throttled, so a rough number): frame 57 ms, made of snow
10.2 ms, glints 1.5 ms and the grass blades 32.8 ms (the grass painter's WebGL2 submit). Snow plus glints come to
about 12 ms of that. It is not a client figure and was not measured in a visible tab.

## 6. unbuilt, approximated

- The bodies are stand-ins (16x40 boxes); they are not covered by grass, and object occlusion over them is
  approximate (nearer object rows are redrawn).
- Grass blades are not softened at the edge of the burial; the snow-side edge is.
- Glint shadow is a 6-step march heuristic, not the client's light map.
- Bare holes inside the grass mask give soft shaded patches; the share blur softens but keeps them.
- Water beside grass gets the light fade like any other ground.
- Suggest misses some steep or small roof faces (the 1028 tower pyramid's lit face, a front spire) and can take
  trim or a platform strip as roof; check and touch up by hand or with Roof pick.

## 7. open questions (for the user)

1. **Light-snow footprints are hidden by the grass.** Client blades are 9-20 px tall, so prints on grass in
   Nov/Feb barely show (`snow_painter_footprints_grass.png` against `_noblades_*`). Should blades flatten under a
   print, or should light snow shorten the blades more?
2. Should water and cliff edges stay bare instead of taking the light fade?
3. Should drifts pile deeper in dense grass, or follow the noise only?
4. Should snow caps on walls (vertical faces) be allowed at all, or tops and ledges only?
5. Is a 1-tile fade reach right, or should roads beside grass keep a wider dusting in deep winter?
