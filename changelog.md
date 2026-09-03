## Spells now charge before they cast, plus a kanban board and a sweep of retired testing tools

**Added**
- Casting a spell now takes a moment to gather. Choosing a spell begins the charge at once: your character stands still, holds the casting pose, and a glow pulses at their feet while a wait cursor shows. A click then releases the spell at whatever you point at.
- A gathering spell can be thrown away with a right click. Casting it or cancelling it both clear the spell, so it no longer stays loaded for a stray click to fire again.
- Your character now cries out as they gather a spell, the cry stretched or squeezed to match how long the cast takes.
- Spells can have voices of their own for the first time: one as the spell leaves the caster and one where it lands, each played from the spot it happens so it carries the right distance and side. Magic Missile is the first bound, using the two sounds the 1999 game played for it.
- The same sound can no longer stack more than twice at once. A volley firing eight bolts in one instant used to pile eight copies of one noise on top of each other; the original game had the same limit for the same reason.

- Panel and dialog titles across the whole game - the login and account screens, character select and creation, the settings screen and every movable window - now use a decorative script lettering instead of the plain body text, and NPC names in the dialogue bar match.
- Damage numbers now draw at the screen's own resolution. They were pre-drawn pictures of letters that had to be blown up with the world, so they softened as you zoomed; the same lettering is now drawn fresh at whatever size it appears, and stays sharp.

**Fixed**
- The glow that plays at a caster's feet was pinned to the wrong point and sat off-centre. It now uses the original game's own alignment, so it pulses squarely underneath them, and it is paced to fill the cast however long that is.
- That same glow drew over the top of the caster, hiding them behind their own spell. It now passes behind them.
- Taking a hit was far louder than anything else in the world and turning the effects volume down did not help, because it lowered everything together. Sounds happening to you are the only ones that carry no distance to soften them, and the moment you are struck plays two at once - the blow and your own cry. Both are quieter now.
- Attacking in peace stance while carrying a weapon played a swing sound, even though the peace pose is a restrained bow that never swings the weapon. It is silent now, while a real swing that happens to do no harm - inside a town, say - still sounds.
- The game claimed a command-line option for turning sound off that it never accepted. The option had been dropped, but the message advising it stayed behind, along with the unused machinery. Turning sound off is what the sound settings are for.

**Docs**
- Bugs, tasks and who they are assigned to are now tracked on a shared kanban board. The board hands out its own guide, so the working rules point straight at it instead of keeping a copy that could drift out of date.
- Some compiled Python files had been committed by mistake, including one belonging to a tool that no longer exists. They are gone, and that kind of file is now ignored so it cannot be committed again.
- The developer notes no longer explain how to use testing tools that were retired last month - capture options, environment switches and standalone test screens that no longer exist. Driving the running game is now the only method described, and the notes say plainly that nothing else is coming back.
- The notes on the shelved seamless-world experiment moved to the archive alongside the map editor they described, which a separate finished tool has replaced.

Summary: Spells now gather for a moment before they can be cast, with a charging pose, a glow at the caster's feet, a matching cry, and a right click to abandon one - all timed to the original game's own casting speed. Alongside that, bugs and issues moved onto a shared kanban board and the developer notes were swept clean of retired testing tools. (2026-08-01)
