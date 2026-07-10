## An effects previewer and the first spell, plus under-the-hood cleanup

**Added**
- A developer spell book, opened from the action bar, with two tabs. "Effects" lists every spell and combat effect recovered from the original game: click a name to arm it, click a spot in the world to play it there, with Clear to disarm and Default / Additive / Alpha / None buttons to preview each effect in a different blend. "Magic" lists the game's spells; click one, then click a target tile to cast it.
- The first spell, Magic Missile: a missile launches from the caster toward the clicked tile, faces the right one of eight directions (the same way the character turns), flies there in a straight line at a set speed, and plays a short one-shot impact on arrival. Spells are built from the effect pieces and described in a data file, so new spells can be authored without new code - which effect flies and how fast, whether it loops, how many bolts and where they spawn on the caster, which impact effect, and an optional blend override. Client-side for now, ahead of the server driving it.
- While a spell or effect is armed the pointer becomes a casting cursor and the click casts without moving your character.
- A level-up effect: when your character gains a level, a warm flame burst rises from their feet and fades over about a second, casting a soft light. It plays once (a new one-shot playback mode) and is built on the same data-driven effect pipeline as the spells.
- Effects can now be light sources and cast shadows. An effect can emit a coloured light (tint, intensity, size) that travels with it - lighting the ground and throwing shadows off nearby objects, reusing the world's existing lighting. A non-light effect can instead cast a drop shadow of its own sprite that leans with the sun and offsets with the effect's height, so a flying bolt's shadow shows how high off the ground it is. A spell can override an effect's light tint and intensity. Magic Missile now carries a soft blue light as it flies.

**Changed**
- The game now renders at the display's true pixel density: on a high-resolution or scaled (high-DPI) monitor, text and pixel art are crisp at native resolution instead of a blurry upscaled image - most noticeable in windowed mode.
- Magic Missile's impact now lands as a bright flash of light: the hit throws a strong, wide burst of light into the world instead of the previous dim, washed-out glow.
- Effects and spell projectiles now depth-sort into the world (a bolt passes behind a tree that's in front of it and over one behind it) instead of always drawing on top of everything.
- Effects now draw with no blending by default (a blank canvas), so blends are chosen deliberately per spell going forward rather than guessed per effect.
- Internal simplification pass across the client: removed dead and development-only test code, folded repeated logic into shared helpers, and cached some per-frame work. No gameplay, visuals, sound, or behavior change.
- Build-tool cleanup: folded the separate effect-sheet packer into the main asset packer (one tool now builds every archive); the effects list and the new spell list both live inside the effects archive, not as loose files. The art, sound, and effects archive files were renamed to read naturally. Asset archives now pack at a faster compression setting (much quicker to build for a few percent larger files). Developer tooling only.
- Developer tooling: the running game can now be driven live by an automated test agent. A small bridge, present only in development builds and on by default, lets a helper take screenshots (saved to the project's build/screenshots folder), move and click the mouse (either in the game's own coordinates or straight from a screenshot's pixels), press keys, type or replace field text, scroll the wheel, read which screen is showing, and check exactly what a given screen point points at (a menu button, a world tile, or a creature) - all while the game runs, so tests no longer relaunch the game for every check. Enough to play through login, character creation, entering the world, moving, and fighting. This bridge is now the single way the game is tested. Release builds contain none of it.

**Removed**
- The old batch screenshot-capture mode and the assorted developer trigger switches it relied on, a developer shop test screen, and several test scripts - all superseded by the live test agent.
- The standalone effect-sheet packer tool, now part of the main asset packer.

**Docs**
- New developer guides for driving the running game and the archive workbench from an automated agent, plus a design note on the effects system.

Summary: The spell book gains a Magic tab and the first data-driven spell (Magic Missile), built from the catalogued effect pieces, alongside a maintenance pass that tidies the codebase and a new development-only bridge for driving the running game from an automated test agent. (2026-07-10)
