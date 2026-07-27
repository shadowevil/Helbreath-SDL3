## Seventeen spells join the spell book, plus a design-doc numbering fix

**Added**
- Blizzard: two dozen shards of ice form in the sky and fall, hanging for a moment before they plummet, scattered at random down a three-tile-wide band running the whole way to the target. Each shatters into a burst of ice, a spray of white sparks and a puff of ground dust, and no two casts land the same way.
- Spells can now drop something onto a target from above rather than throw it across the ground: an effect can be given a height to fall from and a time to fall in, and it accelerates on the way down like a real falling object.
- Ice Strike: twenty-one chunks of ice, in five shapes and two sizes, rain onto a small patch around the target over a third of a second, each bursting into white sparks and kicked-up dust where it lands.
- Mass Ice-Strike: the same storm at half again the size - thirty-three chunks over a wider patch, mostly broad slabs of ice rather than the slender shards of its lesser form.
- Chill Wind and Mass Chill-Wind: banks of freezing white vapour that bloom around the target one after another. The lesser form lays four; the greater lays those same four and scatters four more around them.
- Earth Shock-Wave: the ground tears open in a line running out from the caster to the target, each eruption throwing up rock and a cloud of dust, the whole wave crossing in about a fifth of a second. It starts a pace clear of the caster's own feet - unless the cast is aimed closer than that, which is the caster choosing to stand in it.
- Illusion, Illusion Movement, Mass Illusion and Mass Illusion-Movement: runic glyphs flare over the target - green for the lesser pair, blue for the greater - above a turning circle of light on the ground, a ring for the plain forms and a wider mandala for the Movement ones.
- Inhibition Casting: a four-pointed star at the target's feet, green over cyan.
- Resurrection: a pillar of violet light rising over the fallen, scattered with gold sparks.
- Bloody Shock-Wave: four waves of red energy rings tear out from the caster one after another, each running its own slightly different line to the target so the whole thing writhes rather than marching straight.
- Meteor Strike: a burning rock falls out of the sky on a long slant, striking the target in a blossom of fire and a ring of flame across the ground.
- Spike Field: a three-by-three patch of blue spines bristles up out of the ground, holds for thirty seconds, then settles.
- Ice Storm: a single whirling column of ice gathers on the target, turns for thirty seconds, then breaks apart.
- A falling effect can now come down at a slant rather than straight, which is what the meteor needed.
- A spell can now lay its effects evenly along the whole way to its target, however far that is, rather than only around the point it was aimed at.
- A spell can also scatter its shots down the length of its own cast rather than around the point it was aimed at. Where it does, the ice keeps clear of the caster's own footing unless the cast was deliberately aimed close, and it always covers a patch at least as wide as the band itself - so aiming at your own feet no longer stacks every shard on one tile.
- Energy Strike: eight bolts of blue energy stream out one after another over two-thirds of a second, scattered across the ground around the target, each trailing sparks and bursting into a violet shockwave where it lands. The bolts, their sparks and the bursts all light the ground they pass over, and the pattern is drawn fresh every cast, so no two look alike.

**Fixed**
- The violet energy burst and the small spark it scatters were both drawing down and to the right of the tile they belonged to. They now sit where the original game placed them, with the burst's own frame-by-frame drift restored rather than flattened.
- The three ice shards, the ice burst, the white spark and the ice-chunk sheet had the same fault and were corrected the same way, so the ice now stands on the ground it lands on instead of hovering beside it.

**Docs**
- The effects and spells design doc now documents the five new ways a spell can place an effect - falling from the sky, spawning overhead, and running down the length of the cast - and records that a mis-anchored sprite is corrected on the artwork, never with an offset in the spell.
- The effects and spells design doc had two sections both numbered 8, so a reference to "section 8" was ambiguous; the later one and its five sub-sections were renumbered to 10.

Summary: Seventeen spells were rebuilt from the original game - the ice line, the illusions, the shock-waves and Meteor Strike among them - and spells gained the ability to drop an effect out of the sky, which is what the falling ice and the meteor needed. (2026-07-26)
