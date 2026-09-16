## Working rules brought up to date, the Wizard Tower magic shop built, and server latency fixed and load-tested on this branch

**Added**
- Gandalf in the Wizard Tower now teaches magic: choose Study and your spell book opens as his shop, listing every spell with its price and requirements.
- A spell you cannot learn yet shows in red what you are short of - intelligence, spirit or gold - while spells you already know read "Known" and spells earned only as rewards read "Not for sale".
- Once a circle has nothing left you can learn, the book turns to the next circle that does - switch it off with "Auto-advance circle" in the study window, and it remembers your choice.
- Resting on a spell while studying shows its price, or that you already know it, at the foot of the tooltip.
- Learning a spell asks you to confirm, takes the gold, plays a success sound and lets you cast it straight away.

**Fixed**
- A long window title no longer runs off its plaque and disappears - the plaque grows to fit the words, as when you study with a teacher whose name is long.
- Clicking someone to talk to them, then travelling elsewhere, no longer opens that conversation by itself when you come back.
- Right-clicking a window's title bar closes it, the same as right-clicking its body.
- The game server answers your actions noticeably faster, because it no longer oversleeps between checks for new messages.
- Two players can no longer end up standing on the same tile - arriving on a taken spot puts you on the nearest free one.
- The weather on a map you travel to shows the moment you arrive.
- Losing the connection while in the world now tells you so and lets you return to the menu, instead of leaving the world frozen.
- If entering the world fails, pressing Escape takes you back to character select instead of leaving you stuck.

Summary: Gandalf in the Wizard Tower now teaches spells for gold, and this branch also carries a server speed-up, load testing ahead of later networking work, and fixes for shared tiles, weather on arrival and dropped connections. (2026-09-15)
