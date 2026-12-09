# snow (HB-0905)

PLAN, no code written (2026-12-08, branch `dev-61-snow`). Seasonal snow that follows the grass, with snow caps
painted on fixtures and buildings, footprints and trails, and snowfall in place of rain.

Contents: 1 decisions - 2 where snow lies - 3 how much snow - 4 snow caps - 5 interaction - 6 drawing - 7 the
painter preview - 8 phases and owners - 9 open questions.

## 1. decisions (user, 2026-12-08)

- "This shader would only be active during set months ... all of November to February. November and February being
  lighter snow months. December and January being the heavier snow months."
- Clock: the server's real date, sent to every client (multiple choice: "Server's real date").
- "Honestly, the snow shader can follow the grass shader. Whever there is grass, we want 'variable depth snow'.
  Wherever there is not grass, we want transitions into light snow if transitioning near grass."
- "During those months, any rain would transform into snow fall. The snow then would accumulate over time during
  snow falls."
- "The only real painting I would need is the object painting so I can paint snow on fixtures" "And buildings".
- Footprints in light snow; snow "semi-permanently parted when walking through deeper snow, filling back in within
  5s"; footprints on the same 5 s clock (multiple choice: "Same 5 s").
- Bodies sink by depth: snow draws over the feet and lower legs, more in deeper snow (multiple choice).
- Snow dims with the weather like the rest of the world (multiple choice: "Dim with weather", 2026-12-08): ground snow
  and caps take the client's cloud and gloom light, so the client reads a few percent darker than the painter, which has
  no weather.
- Step-down risers shade softly at every sun angle (multiple choice: "Soften risers only", 2026-12-08): the step-down
  slopes shade less than drifts and blend where the slope ends; drifts, trails and caps keep their shading. Found when
  light from the lower left turned whole terraces into hard grey bands in client and painter alike. Refined (user,
  2026-12-08: "adding a shadow like the "worse" one would be nice, just maybe not as wide of a shadow. Something to
  denote a change in elevation"): walkways keep soft mottled hints, and each step edge gets a narrow soft shadow band. The band reads as a RAISED ledge,
  never a groove (user, 2026-12-08: "it looks like the snow has an inset and not a raised elevation of snow"): a slight
  highlight at the upper lip, a crisp drop, then a soft shadow fading down onto the lower walkway. The camera-facing edge carries the thick line and
  the edge facing away the thin one (user, 2026-12-08: "the thicker line needs to be the edge facing the camera, the
  thinner line being away").
- A sunk body shows it is in the snow (user, 2026-12-08: "the snow we are standing it should have a slight shadow
  fading upward so it shows that there is something there"): a soft shadow at the sink line fading upward into the
  snow, and the cast shadow starting at the snow surface.
- No lightning while it snows (user, 2026-12-08: "No lightning when snowing, thunder is fine but no lightning"); the
  rain sound bed is muted while snow falls, and snowfall drifts with the world's one wind, the way rain blows.

## 2. where snow lies

No ground painting. The grass table (`data/grass_tiles.json`, per-pixel masks per tile art) decides it:

- **Grass pixels:** variable-depth snow. Depth = the snow level x a smooth world-space drift noise (seeded per map like
  the grass patchiness), so a field shows drifts and thinner patches. Painted Dense grass may hold deeper drifts.
- **Non-grass near grass:** the snow steps down from the thick snow on the grass in a few distinct levels, not one
  smooth fade (user, 2026-12-08: "the non-grass tiles should have a few steps down from the thick snow on the
  grass"): proposal 3 steps over about 2 tiles (thick edge -> medium -> thin blanket), each step's edge broken by
  noise so it never reads as a tile line. Baked per chunk as a distance field, next to the grass bake.
  **Softer** (user, 2026-12-08: "Can we make the transition pieces a bit more faded so it doesn't have a harsh
  edge?"). The steps stay, but each step's edge is a wide soft fade, several px of feathering at 1x plus a broken,
  thinning fringe, not a crisp line. The outermost edge onto the thin blanket and the stone fades most. There is a
  look-file slider for edge feather.
- **Every other ground tile:** a thin blanket of snow (user, 2026-12-08: "And every tile that is not grass should have a
  thin blanket of snow"), the floor the step-down lands on. Roads, dirt and stone read as evenly dusted, their art
  faintly showing through. PM assumption until the user says otherwise: water stays open, and indoor and dungeon maps
  (no sky) get no snow; outdoor maps without grass still get the thin blanket.
- **Grass under snow** (user, 2026-12-08: "The grass should be reduced by half or to none while the snow is visible -
  and the clumps should behave naturally"): while snow lies, the blades are cut to half (height and count) in light
  snow and to none in deep snow, scaling with the local depth. With fewer blades, footprints read in light snow.
  Superseded in part by the later review ("The grass should be covered by the snow, small patches can come through"):
  once the blanket has settled, grass is covered and shows only as a few small, sparse patches where the snow is
  thinnest; the half-blade rule applies only to the thinnest early dusting.
  **Current rule** (user, 2026-12-08, supersedes the two above: "we should hide the grass when the snow is covering
  it. light snow can still allow grass to poke through, but it should be tinted with the snow pixel slightly. 25%
  snow, 75% grass pixel"):
  - Where snow covers the grass (deep snow, the settled blanket), the grass is hidden: no blades are drawn.
  - In light snow, blades may poke through, but every grass pixel drawn is blended 25% toward the snow pixel under it
    and kept 75% its own colour, so the grass reads as frosted.
  - The 25% is a look-file tunable whose default is 0.25.
- **An even blanket** (user, 2026-12-08, on the first painter pass: "The grass should be covered by the snow, small
  patches can come through - but the snow needs to look good. Right now it looks clumpy, like it didn't fall
  evenly"). Snow reads as one smooth fallen layer: only broad, low undulation (wind-shaped, metres across), no domes,
  cells or round dents; grass clumps barely lift it. Grass shows through only as a few small, sparse patches where the
  snow is thinnest. The earlier "snow mounds over each clump" reading made it lumpy and is withdrawn.

## 3. how much snow

One server-owned value per map, the **snow depth**, sent with the map weather (`map_weather`, `0x00D1`,
`src/shared/net/protocol.h`) on entry, warp and change. Snow only ever arrives by falling (user, 2026-12-08: "when
moving from October 28th to Nov. 1st - it immediately has snow - the first snowfall should accumulate snow gradually -
so it's natural"):

- **The season** (the server's real date, November to February) decides two things only: whether precipitation falls
  as snow ("any rain would transform into snow fall"), and the month's **hold level** and **storm cap**. It never puts
  snow on the ground by itself, so 1 November looks exactly like 31 October until the first snowfall.
- **Snowfall** raises the depth at a rate set by the precipitation level, up to the month's storm cap.
- **Between snowfalls** the depth settles back toward the month's hold level, but only from above: snow that has
  fallen stays up to that level, any excess settles back over hours (settled, user, 2026-12-08: "The settle-back
  assumption is fine, go with it"). Below the hold level nothing is added without snowfall. So the first snows of
  November start thin and build up storm by storm, and December's heavy cover is whatever the storms laid down.
- **As the hold level falls** (late February) and **after the season** (March on), the snow melts away gradually over
  days, never vanishing on a date.
- The depth is per map and survives a server restart, stored in the database (user, 2026-12-08: "We can store it in
  the database under season_* whatever you want to suffix it with"). Proposal for the sql agent: `season_map_state`
  in `hb_gamedata` (runtime state, beside `spawned_creatures`), one row per map: a row-id primary key
  (auto-increment, the table standard), `map_id` UNIQUE, `snow_depth` (0..1), `snowing_since` (nullable, so a storm
  in progress survives a restart) and `updated_at`. The world server reads it at boot and writes it on change,
  throttled (at most about once a minute per map). The exact shape is the server <-> sql contract, agreed first.

**Starting values, all adjustable** (user, 2026-12-08: "Pick your best, make them adjustable like the grass"). Depth
runs 0 (bare) .. 1 (the deepest drift the look allows); the PM's picks, to be tuned by eye:

| value | start |
|---|---|
| hold level, 1 Nov -> 30 Nov | 0 -> 0.30, eased (a ceiling on what stays, never added without snowfall) |
| hold level, 1 Dec -> 7 Dec | 0.30 -> 0.65, eased; 0.65 through January |
| hold level, 1 Feb -> 28 Feb | 0.65 -> 0, eased (light by mid-February) |
| storm cap above the hold level | +0.25 in Nov and Feb, +0.30 in Dec and Jan; never above 1.0 |
| build-up | heavy snowfall fills the cap in 2 h; the rate scales with the precipitation level |
| settle-back | from the cap to the hold level in 4 h after snowfall stops, eased |
| melt when the hold level is below the depth (late Feb, March on) | 0.1 depth per day, eased |
| footprint / trail refill | 5 s (user rule; adjustable, but 5 s is the decision) |
| step-down past grass | 3 steps over about 2 tiles, ending on the thin blanket |
| thin blanket on every other ground tile | up to depth 0.12, growing with the map's snow depth (none before the first snowfall) |
| grass under snow | hidden where snow covers it; in light snow blades poke through, each pixel 25% snow / 75% grass |
| light vs deep threshold (footprints vs trails) | depth 0.35 |

Where they live, mirroring the grass split:
- **Server values** (the month curve, caps, build-up, settle-back) in the world server's config file, live-reloadable
  like `chat.link_cache_seconds` (servers are configurable; user rule 2026-10-31).
- **Client look** (drift strength and scale, fade reach, shading, sparkle, the light/deep threshold, refill, sinking)
  in a look file with named presets, read by the snow painter and a Debug in-game look menu, exactly as
  `dev/grass_look.local.json` works for grass (`plans/grass_look_menu.md`); the approved preset is exported into the
  archive as the shipped defaults.
- The painter has a slider for every value above, including the server ones, so a whole season can be previewed.

## 4. snow caps (the only painting)

- Painted per object ART (display id), like footprints (`footprint-is-display-id`), on fixtures and buildings:
  roof ridges, ledges, lamp tops, fences.
- The mask is a value per art pixel, not a yes/no: the value is how early that pixel gathers snow, so caps grow
  gradually as the depth rises (a dusting on the ridges first, then the whole roof).
- Shipped as baked mask sheets beside the art, frame for frame, like the rock tint masks (HB-0722,
  `dynamic_objects/rocks/<name>_mask`): baked, never sliced client-side.
- The client blends snow into the object's pixels where mask value <= current depth, lit by the light layer, with a
  soft edge.

- **Roofs are mostly covered** (user, 2026-12-08: "The snow should mostly cover the roof"). In heavy snow the cap
  covers nearly the whole roof surface, with only the steepest pitches, chimneys and a few broken patches showing.
  Light months start as a dusting on the ridges and fill in from there. Suggest masks cover whole roof planes, not
  just ridges and edges.
- **Snow takes the art's shading, never a flat white** (user, 2026-12-08: "it should adopt the shadowing under the
  object not just cover it"). The snow colour is modulated by the underlying art's own light and shade: its
  luminance relative to the art's local average, plus the art's baked shadow side. So a roof plane facing away from
  the light stays a shaded blue-grey snow, the lit plane is bright, and tile rows, ridges and seams still read
  faintly through as soft relief. The same applies to drifts and bulges against walls, which pick up the shadow the
  object casts. It is lit by the light layer on top of that.
  **Refined** (user, 2026-12-08: "the object shouldn't show through the snow unless it's a light coverage - so it
  should only show a shadow to make it look natural"; "The snow on the roof should also have the blue hue"):
  - Under full cover the snow is opaque: none of the art's colour, texture, tile rows or seams show through.
  - Only the art's large-scale light and shadow carry into the snow, as smooth broad shading. That means the
    shadowed plane, the shadow under a chimney or the shade below a ridge, blurred so no detail survives.
  - In light coverage, a dusting, the art may show through, fading out as the cover thickens.
  - Caps take the same faint blue hue as the ground snow, deeper in their shaded parts.
- **Caps have depth, painted by hand** (user, 2026-12-08: "We should add a bit more depth to the snow on top of
  buildings, but that will need to come with painting each object by hand - so effectively we just need to make sure
  it gets it right look wise, then I will paint").
  - A cap reads as a layer of snow with thickness, not a white film. It is raised a few px above the roof surface,
    with a visible lit top and a shaded side and lip along the edges that face the camera.
  - The renderer, editor and look sliders are built and proven on one or two objects; the user then paints every
    object.
  - The editor must make that painting fast: zoom and pan, fit, brush and erase, a preview at any depth, and Suggest
    as a starting point.
  - It needs a live rendered preview (user, 2026-12-08: "The painter needs serious work and we need to be able to
    see a preview"). The editor shows the object with its rendered snow, the real cap look, updating on every
    stroke, with a toggle to the values view and to the bare art. A depth scrubber sits in the editor, and the
    scene view updates live too.
  - Selecting an object moves the world view to a placed instance of it and highlights it (user, 2026-12-08: "when
    we select an object or building we should be able to see on the world preview of the object in play"). Prev and
    next cycle through the instances; if it is placed nowhere on the map, the editor says so.
  - Brush softness and strength (user, 2026-12-08: "a softness setting of the brush - so we can paint gently on edges
    instead of hard edges"). The falloff runs from a hard core to the radius, and paint builds up with repeated
    passes. Erase works the same way.
- **Caps keep every face's relative brightness** (user, 2026-12-08, on the church tower's pyramid roof rendering as one
  flat white: "The snow still needs to take on the depth which is lost on some area's - we want to match the
  relative brightness of the underlying pixels - the snow edges are great though").
  - The snow is shaded from the art's luminance relative to the cap's own range, through an edge-preserving smooth
    (bilateral or guided filter). Each face, hip and ridge keeps its brightness against its neighbours (a pyramid
    shows its lit face, its shaded face and the hip lines between them), and the tile texture is removed.
  - Brightness is not limited to two planes. Snow stays bright overall: the art's range is remapped into the snow's
    range, never copied.
- **Caps have volume like the ground slopes** (user, 2026-12-08: "Can we also add depth to the snow on the roof?
  Similar to the sloped sections"). A cap carries its own height field: thicker mid-plane and toward the eave,
  rounding down at ridges and edges, with gentle broad undulation. It is shaded like the ground snow's slopes and
  drifts. Fine relief comes from that height field, never from the art showing through.
- **Cap edges avoid hard right angles** (user, 2026-12-08: "We also want to mitigate the hard right angles as much as
  possible"). Mask edges follow the art's own lines, with no box cuts or stair steps, and the drawn edge is
  anti-aliased and feathered.
- **Caps bulge over their edges** (user, 2026-12-08: "Snow on top of the roofs should also bulge over the edges").
  Where a cap meets the edge of a roof, ledge or lamp top (the eaves and gable edges, the lower front edges most of
  all), the snow does not stop at the art's edge. It rolls over it as a rounded overhang a few pixels past the
  silhouette, with a lit top and a soft shadow underneath on the wall below. It has a slightly wavy, uneven lip, and
  at full depth a few small icicle-like sags. The overhang grows with the cap's depth (none at a dusting) and is
  derived from the cap mask's boundary against the art's alpha, never painted separately.

### one rule for every snow edge

User, 2026-12-08, on the front-drift target: "This effectively breaks up the edge of the object - this logic can be
moved to all aspects". Wherever snow meets something, the edge is a small soft volume that overlaps and breaks up the
line, never a flat painted boundary. It has a rounded, slightly wavy crest, a lit top, a darker shaded face with the
faint blue, and a contact shadow. That covers:

- every object's base (buildings, trees, lamps, fences, rocks, fixtures), not only buildings;
- cap edges on roofs, ledges and lamp tops, which roll over as an overhang;
- snow against paths and stone (the step-down from deep grass snow to the thin blanket);
- snow against open water, as a soft rim along the shore;
- the walls of trails and footprints;
- body feet sinking into the snow.

One shared edge routine drives all of them, with the same look-file sliders for crest height, waviness, shade and
contact shadow, scaled by local depth and by the intensity slider.

### drifts against objects (not painted)

User, 2026-12-08: "Around objects we should also create a depth effect where snow accumulates more along an objects
edge, and since it's a 3D object we should naturally wrap the snow around the edge".

- **Deeper along the edge:** the ground snow banks up against every object's base, deepest at the edge and easing
  out to the map's depth over about half a tile to a tile. Derived from data, never painted: the object's footprint
  (`object_footprints`) gives the base outline, and the bottom rows of its art's alpha give the silhouette, so a
  round tree trunk gets a round bank and a wall gets a long straight one.
- **The bank follows the outline:** it curves around corners and trunks instead of stopping square, is a little
  uneven along its length (wind-piled, not a ruler line), and is deeper on the windward side when snow is falling at
  an angle.
- **It wraps the object:** because the object is solid, the drift climbs onto the lower edge of its art, drawn over
  the object's bottom few pixels with a soft, irregular top edge, so the object reads as standing IN the snow, not
  pasted on top (the same draw-over-the-base trick grass uses, HB-0808). The wrap height scales with depth; at
  the thin blanket it is a dusting at the very base.
- **Front edges bulge over the object** (user, 2026-12-08, on a screenshot of a building's base sitting flat on the
  snow: "we should make sure we slightly bulge the front facing edges overlapping the objects so it looks more
  realistic"). On the camera-facing edges of the base (the lower, front sides on screen) the snow rises in a soft,
  rounded lip that overlaps the bottom of the art. It has a lit top, a faint shadow line where it meets the wall,
  and a slightly wavy crest, so the wall disappears into the snow instead of ending in a hard line. Back edges are
  hidden behind the object and get only the bank. Pillars, posts and arches get their own small bulge at each foot.
  **It is a volume in front, not frost on the wall** (user, 2026-12-08: "make the snow sit actually in front of the
  building not just painted frost/snow so it looks like it's part of the object").
  - A heightfield strip along the front base edges, about 4-12 px high at depth 0.65.
  - It is drawn after the object in the object's own depth slot (sorted at the base row), so it occludes the wall's foot
    while bodies still sort correctly against it.
  - Shading: a lit top, a slightly darker front face, and a contact shadow darkening the wall just above the crest.
  - It blends into the ground snow without a seam.
  - Target look: `snow/front-drift-target.png` (user, 2026-12-08: "Like this almost"). The snow rises over the wall
    and pillar feet with a soft rounded crest, and a broad soft shaded hollow runs along in front of the bank.
- **Scaled by the map's depth** (no drift on a bare map, the biggest drift at the storm cap), lit and glinting like
  the rest of the ground snow, and covered by the intensity slider (at 0.0 a flat, cheap bank; no wrap texture).
- Bodies walking into a drift sink deeper and leave a deeper trail there, like any deep snow.
- Tunable in the look file: bank width, bank height over the map depth, wrap height, unevenness.

## 5. interaction

A disturbance field (world space, about 2 world px per texel, a ring texture following the camera so its size is the
view's, not the map's):

- Every frame it refills toward smooth so a mark is gone 5 s after it was made (eased), then every body presses in:
  players, NPCs and creatures, the same set grass presses take (`grass_presses`).
- **Light snow:** a footprint stamp per footstep, placed on the animation's footfalls, facing the body's direction.
- **Deep snow:** a body carves a trail along its path, with a small raised ridge either side.
- **They must look natural** (user, 2026-12-08: "the snow walking through and footprints do not look nice"; the first
  pass drew straight, hard-edged channels with bright outlines). A trail is a soft, slightly irregular furrow that
  follows the path actually walked (curves when the walker turns), about body-width, with a soft shadowed wall on the
  side away from the light, a low rounded shoulder of pushed snow, faint bluish-grey compacted snow at the bottom and
  a few kicked-up crumbs; in shallower snow single footprints show inside it. A footprint is a small soft oval dent
  with a little shade on its light-facing edge, in alternating left/right pairs at stride spacing. No crisp outlines
  or rim highlights anywhere.
- **The trail takes the shape of the walker's legs** (user, 2026-12-08: "The snow trail should take on the legs of the
  entity sprite"). Each frame, the walker's own sprite frame is measured in its leg band (the opaque pixels in the
  bottom part of the frame, near the feet) and that shape is pressed into the disturbance field at the body's
  position. So a trail is as wide as that creature's legs and stance (a chicken leaves a narrow furrow, a player a
  body-wide one, a four-legged beast a wide one), and its edges follow the legs' swing as the walk animation plays.
  Footprints in light snow likewise come from where the leg band touches the ground on the footfall frames. The
  measurement is per sprite frame, taken once when the frame is loaded and cached. **Only the body and worn equipment
  layers are sampled, never the weapon or shield** (user, 2026-12-08: "it should only sample the equipment not the
  weapon/shield"), so a sword held low does not widen or streak the trail.
- **Trails and footprints approved** (user, 2026-12-08: "The trail footprints look good now too"). The painter's
  trail and footprint code as of that day is the reference for the client port. One later change, softer edges
  (user, 2026-12-08: "The trails should have softer edges too"): the furrow's rim and walls fade softly into the
  surrounding snow, wider feathering and no crisp outline. Shape, width, leg band and footprints are unchanged.
- **Turns are rounded in the trail only** (user, 2026-12-08, multiple choice: "Round the trail only"). Bodies keep
  the client's straight tile-to-tile movement; the furrow is smoothed through the corner so a turn reads as a bend.
- **Sinking:** snow draws over the bottom of each body by the local depth, the way grass covers feet
  (`feet_cover`, HB-0827), using the depth stamp.
- Client-only and cosmetic: no wire change; every client sees others' marks because it sees them move. Marks off
  screen are forgotten (they would refill in 5 s anyway).

## 6. drawing

- Ground snow: one pass after the ground (with the grass ground tint) and before the sprites; white with fine
  noise, shaded from the depth and disturbance gradient against the sun or moon direction (the shadow system's), lit
  by the light layer so it takes shadows and day/night.
  - Blue-ish hue (user, 2026-12-08: "right now it looks too white/bright which is fine, but in real life snow has a
    blue-ish hue to it"; "A very faint blue - but blue none the less"). The base snow colour is a very faint cool
    blue white, not pure white: noticeable beside pure white, but never reading as blue snow. The blue deepens in
    shade, in furrows, footprints and drift walls, and on the shadow side of caps and bulges (sky light filling the
    shadows), and it grows stronger at night and dusk. Lit tops and glints stay nearly white, so the snow keeps its
    brightness. This applies to ground snow, caps, drifts, bulges and trails alike. Tunables in the look file: base
    tint, shadow tint, tint strength.
  - Shine (user, 2026-12-08: "the snow on the ground should shine when hit by sunrays" "Or moonrays"): fine glints
    scattered over the snow, each a tiny facet with its own angle, lighting up only where direct sun or moon light
    lands (not in shadow, not under clouds), brightest inside the weather's sun and moon shafts. Glints twinkle as
    the camera moves and as the light angle changes, with a soft bloom on the brightest. Moon glints are cooler and
    dimmer, by the moon's own strength against the sun (as the moon shafts are); lamps may add a faint warm glint.
- Snow caps: in the object draw, from the cap mask.
- Snowfall: the weather's rain particles become flakes in the season (`weather.cpp`), as realistic as we can make
  them (user, 2026-12-08: "make the snow fall look as realistic as we can ... snowflake art at least 6 variations
  with 3 sizes each").
  - Art: 6 flake designs x 3 sizes (small, medium, large) = 18 sprites, each size drawn at its own native size, never
    scaled in code. Large flakes show a crystal shape; small ones read as soft specks. Made by a generator script
    (symmetric six-fold crystals rendered large and reduced with a high-sharpness filter, never plain linear), shown
    to the user as a contact sheet, then baked into the archive.
  - Motion: three depth layers. Near flakes are large, faster, slightly soft and drift more; far ones are small, slow
    and dim (parallax against the camera). Each flake sways on its own phase and tumbles (rotation, plus a flip read
    as a width squash). The map's wind pushes them all, with gusts shared with the grass wind. Fall speed scales with
    size, density with the precipitation level.
  - Each flake has a landing point, like the rain (user, 2026-12-08: "similar to the rain it should pick a tile and
    fall toward that tile"): it picks a world point on a tile when it spawns (as `weather.cpp`'s drops pick
    `impact_x` / `impact_y`) and its whole path is worked out back from that point, wind and drift included, so it
    always lands exactly there and the landing can mark the snow (a faint settle) or fade on a roof line.
  - Flakes float, not fall (user, 2026-12-08: "It also looks like the snow is just falling not floating to the
    bottom"): a slow, gentle descent (real snow sinks at about 1 m/s, a fraction of rain), each flake drifting side to
    side on its own slow sway and flutter, some spiralling, with small speed changes so a flake seems to hang a
    moment, catch a breath of wind and drift on. Gusts lift and carry them along the ground axis. Near the ground the
    sway calms and the flake settles softly onto its point.
  - Like real snow drifting (user, 2026-12-08, after the first float pass: "The snowfall should look more like real
    snow drifting"): the air carries the flakes more than gravity does. A slow, shared wind field (smooth noise
    over space and time) moves neighbouring flakes together in lazy currents, so the snowfall drifts as a body and
    is not a set of separate wobbling paths. Sideways drift is as large as the fall or larger, with no regular
    sine-wave rhythm. Depth layers drift at different apparent speeds (near flakes faster and larger, far ones slow
    and faint). A flake may rise briefly in an updraft, and light flakes tumble.
  - **Approved** (user, 2026-12-08: "snowfall is approved"). The painter's snowfall (`snowfall.js` as of that day)
    is the reference the client port must match.
  - Light: lit by the light layer, so flakes glow near lamps and dim at night.
  - Look (user, 2026-12-08: "the flakes to have a shimmer/glassy/reflective see-through kind of look"): flakes are
    see-through ice, not white paper. The art keeps a mostly transparent body with bright edges and facet lines, plus
    a separate highlight layer per flake. As a flake tumbles, its highlight flashes when its facets face the sun, the
    moon or a lamp, so the fall shimmers; small flakes twinkle as single bright points.
  - Landing: ground flakes fade into the snow instead of splashing; flakes falling over roofs fade at the roof line.
  - Drawn in output pixels (like High grass) so small flakes stay crisp at high resolutions.
  - Camera angle (user, 2026-12-08: "Now make the animation match the angle so it looks realistic", with their own
    references `snow/camera-axes.png` and `snow/camera-reference.png`). Measured from `camera-axes.png`: up is exactly
    screen-vertical, and both ground axes run 33.8 / 34.1 deg from horizontal (slope 0.67). That is an orthographic view
    looking down about 42 deg (sin 42.3 deg = 0.673), turned 45 deg to the ground axes, so:
    - a flake falls straight down the screen, its height drawn at cos 42.3 deg = 0.74 of a ground px;
    - wind blows along the ground, so drift runs along the ground axes' screen directions (a wind along one axis drifts
      at 34 deg, never flat sideways), and a flake's shadow-free landing point is where its fall line meets the ground;
    - near and far layers differ by their distance along the view, so a nearer flake lands lower on the screen;
    - a flat crystal lying level shows squashed to 0.67 of its height; as it tumbles it varies between that and full
      size, so the tumble reads in this view.
    - Flake sizes are 3 / 6 / 12 px (user, 2026-12-08: "Make the snowflakes 25% smaller", from 4 / 8 / 16).
    - A flake shrinks as it nears the ground, down to about one pixel at touchdown (user, 2026-12-08: "the closer to
      the tile/ground they get, it should get even smaller, almost down to a pixel small"): its drawn size scales
      with its height, stepping down through the smaller sprites (12 -> 6 -> 3 px, then a single soft pixel), so it
      never blurs from being scaled in code.
- Graphics setting "Snow intensity", a 0.0 .. 1.0 slider, default 1.0 (user, 2026-12-08: "The client should also be
  able to adjust how intense the snow coverage is, for performance sake. 0.0 would be minimal, being as minimal but
  still visible while being highly efficient. Maximum would be what we default to"). There is no Off: snow always
  shows in the season. It scales cost, never where snow lies (that stays the grass table and the server's level, the
  same for everyone).
  - 1.0: everything in this plan (drift detail, footprints and trails, sinking, soft cap edges, all three flake
    layers at full density).
  - In between: fewer flakes (far layer first), coarser drift and disturbance texels, trails and footprints thinned
    out, fewer and simpler glints. Each feature's cut-off is a named threshold, tuned when measured.
  - 0.0: one cheap pass: flat lit snow over the same coverage with the light fade at the grass edge, caps as a hard
    mask, a sparse single layer of small flakes, and a sparse cheap glint in direct sun or moon light; no
    disturbance field, no trails, no sinking.
  - Like grass, a change never rebakes: the drawn values ease to the new setting.
- Vulkan GPU path like grass; measured Debug and Release (`performance_measurement.md`).

## 7. the painter preview (first step)

A browser tool, `src/tools/snow_painter/`, built like the grass painter and reusing its data layers and grass
simulation, so the snow sits on the real grass and real maps:

- Ground: snow depth over the grass masks, the light fade near grass, the drift noise, a month slider and an
  accumulation slider; grass shortening under the snow.
- Interaction: a steerable body (keys or click-to-walk) leaving footprints in light snow and trails in deep snow,
  refilling in 5 s; bodies sinking by depth.
- Object caps: pick an object art, paint its cap mask (value brush: "early" to "late"), preview it at any depth,
  save per display id.
- The user approves the look here before the client port, as with grass (HB-0816 flow).

## 8. phases and owners

1. Plan + painter preview (PM tooling). User approves the look. **Approved 2026-12-08** ("But so far, approved. Go
   ahead and start working on the client side implementation"); client work started with phase 3, with a Debug
   depth override until phase 2 feeds the real depth.
2. Server: season level + accumulation + rain-to-snow, on `map_weather` (server; client <-> server contract first).
3. Client: ground snow from the grass table, buried grass, the Snow setting (client).
4. Client: disturbance field, footprints, trails, sinking (client).
5. Snow caps: export from the painter to baked mask sheets in the archive, client draw (client-assets + client).
6. Snowfall particles; measure Debug and Release; settle the setting tiers.

## 9. open questions

- The numbers for the accumulation rate, the per-month cap and the settle-back time (the model is settled, section 3).
- Server time zone for the month boundary (default: the server's local time).
- The `season_map_state` shape (section 3), agreed between the server and sql agents before either writes it.
- The light-snow fade reach near grass (painter).
