## Thirty-three new spells, two staged effects, and an effect-alignment pass

**Fixed**
- Nine spell effects were drawing off their mark. Earth spikes slid sideways instead of erupting from the ground, the armour-break burst and the dispel ring sat down and to the right of the tile they were cast on, and the shield and protection bubbles hung beside the caster rather than around them. Each now sits where it belongs, with the original game's own frame-by-frame motion restored rather than flattened to a fixed point.
- The Defense Shield and Great Defense Shield stars spin in place on the ground at the caster's feet, growing outward with their rays climbing. Defense Shield also lost the glow it was casting, which had been washing out the star underneath it so badly the shape could not be made out at all.
- A spell that stacks several effects on one tile no longer flickers. Their draw order was being decided arbitrarily each frame, so a solid layer kept jumping above and below the glows around it.
- The rising wind vortex effect now actually rises: it starts as a wisp at the caster's feet, spirals up the body, and finishes above the head, instead of pulsing in place on the ground.
- Spell effects no longer follow you through a teleport - they used to keep playing, and lighting the scene, on the map you had just left.
- A spell that lands on several tiles at once no longer washes the area out: its lights now share the glow between them instead of each burning at full strength on top of the others.

**Added**
- Stamina Recovery, a lower tier of Great Stamina Recovery with the same green sparkle burst - matching the original game, where both tiers shared one visual.
- Protection From Arrows: a ring of light, washed lightly green, that throws a strong green glow across the scene.
- Hold Person and Paralyze: a rising vortex of binding energy at the target, icy blue for the weaker tier and violet for the stronger - two tiers of one effect, as in the original.
- Fire Strike: a single fireball that bursts into five blasts on landing - one on the tile you aimed at and one on each tile north, east, south and west of it, rolling out a fraction of a second apart.
- Lightning Arrow: a fast train of four magic missiles that streak out in a connected line and land as one bolt burst.
- Tremor: fourteen puffs of dust burst from the ground across a wide patch around the target, as in the original.
- Lightning: a forked bolt called down from the heavens. It gropes downward in flickering steps, and the instant it touches the ground a surge races back up the channel, freezing it at blinding white before it fades - the way a real strike reads. The bolt lights the world around it the whole way down - one continuous glow that follows the bolt's own jagged shape, rather than a string of oval blobs up its length - and leaves a quick burst of sparks where it earths.
- Cure, Detect Invisibility, Summon Creature, Invisibility and Protection From Magic - each reusing an existing effect, recolored where it needs to read differently.
- Spells can now recolor a shared effect's artwork per spell, so one effect can serve several spells in different colors.
- Running now kicks up little puffs of dust behind you, alternating side to side like footfalls - and water splashes instead once it is raining. Walking raises none, and indoors stays dry.
- Fire Pillar, Fire Wall and Fire Field: a new flame that catches, burns for thirty seconds, then dies down to embers - the first effect in the game with a real beginning, middle and end rather than a single burst. Fire Pillar lights one tile, Fire Wall lays a line of five across the way you are facing, and Fire Field covers a three-by-three block.
- A fire wall now catches along its length rather than all at once, and burns out in the same order it lit.
- Casting fire onto a tile that is already burning re-lights that fire for its full duration instead of stacking a second one on top - so overlapping walls and pillars stay one flame per tile, at one flame's brightness.
- Effects can now be authored with named stages - an opening, a middle that repeats for as long as the spell lasts, and a closing - so future spells can hold a pose instead of playing once and stopping.
- Nineteen more spells joined the book: Confuse Language, Confusion, Mass Confusion, Scan, Berserk, Great Defense Shield, Absolute Magic Protection, Cancellation, Earthworm Strike, Armor Break, Mass Poison, Poison Cloud, Cloud Kill, Triple Energy Bolt, Mass Fire-Strike, Mass Lightning Arrow, Mass Magic Missile, Lightning Bolt and Lightning Strike.
- Poison Cloud and Cloud Kill lay a three-by-three bank of green fog that gathers, hangs, then thins away - the second effect with a real beginning, middle and end. Like fire, one cloud to a tile: casting over a standing cloud re-seeds it rather than doubling it up.
- Lightning Bolt is thrown from the caster's own hands rather than called down from the sky, and Lightning Strike drops six of them around the target, one after another.
- A spell can now send each of its shots to an exact tile, so Triple Energy Bolt and Mass Fire-Strike fan three shots across the way you are facing, and Mass Magic Missile puts one missile on every tile of a three-by-three block.
- Armor Break draws two effects at once - a burst over the target and streaks climbing off the ground beneath it.
- Earthworm Strike stacks four effects on the target tile, the way the original built its burrowing worm: the erupting spikes, a ring of sparks rising off them, and a doubled slashing arc.

**Changed**
- Celebrating Light's fireworks now go off one after another instead of all at once, and can be cast on the move.
- Spell timing is now authored directly - a spell says how far apart its shots or bursts land, and separately how long the caster is rooted - replacing the four fixed presets that tied the two together.
- A spell can now place its bursts on an exact pattern of tiles, so players can learn precisely which ground a spell covers.
- The fireball blast is twice as quick.
- The energy-ball ring and the wind vortex now glow additively; the vortex casts a faint light that climbs with it, subtle enough to only show after dark.

**Removed**
- Stray files at the project root left over from an earlier stray server run.

**Docs**
- The effect catalog now records that the original game drew plain and Great Stamina Recovery with the same effect.
- The archive-tool guide covers its new editing and save features, plus a recipe for aligning an effect's animation.

Summary: Thirty-three spells joined the book, most of them reusing existing effect art recolored per spell, and a batch of effects that had been drawing off their tile were realigned against the original game's own artwork. Fire and the new poison clouds are the first effects with a real beginning, middle and end, and spell timing and coverage are now authored directly instead of chosen from fixed presets. (2026-07-26)
