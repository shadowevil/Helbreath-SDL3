## GM spell, level and stat commands for GMs and bots; test kits retired

**Added**

- Game Masters can set a player's level with /setlevel, set all seven stats at once with /setstats, teach spells with /learnspell (one spell or all of them, with an optional force that skips the INT and Spirit requirements) and remove one with /forgetspell. Each works on yourself or on another player in the world, and stays within what normal play allows.
- A forgotten spell leaves your spellbook and its spell slot clears; a spell your gear still grants stays castable.

**Changed**

- Command options that switch something on, like force on /createitem and /learnspell, can be typed as -force or --force anywhere after the command, and the command box suggests them as you type.
- Agent-driven test characters now equip themselves with these commands and /createitem instead of pre-made test kits.

Summary: New GM commands to set level and stats and to teach or remove spells. (2026-10-23)
