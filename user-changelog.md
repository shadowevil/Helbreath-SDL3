## Regen as a share of the pool, an HP pause in combat, one spell request at a time, new class presets, and the 1999 special items

**Fixed**
- Special ability items now say "Unique - Equipped: Special Ability (1)" in their tooltip, since only one can be worn at a time.
- The ability slot's tooltip shows its effect in green and the item's name in its colour, as the item's own tooltip does.
- Spamming a spell from a hotkey or the spell book no longer floods the server; the next cast waits until the first one is wound up.

**Added**
- The legendary weapons and Merien armour return: Xelima, Medusa, Ice Elemental, Blood, Kloness, Storm Bringer, Dark Executor, Lighting Blade, Demon Slayer, Excaliber, and the Merien Shield and Plate Mail.
- Press Page Up to activate a special item's ability for 60 seconds; it then needs 20 minutes to recharge, shown in a slot above your health bar. Only one ability item can be worn at a time.
- The recharge belongs to your character: logging out, swapping items or putting one back on never restarts it, and time offline counts. Taking the item off while its ability is active ends the ability.
- New GM command `/reset stat|mastery|profession|level`, for yourself or `--player Name`.
- Xelima blows take at least half your foe's health, Medusa paralyzes, Ice Elemental chills, the Merien Shield makes you untouchable by other players, and the Merien Plate breaks the weapon of whoever strikes you.
- Blood weapons hit hard but cut your maximum health by a fifth; Demon Slayer deals 20% more to demons; Dark Executor is stronger at night and Lighting Blade by day; Storm Bringer reaches four tiles with a whirlwind that leaves your feet as a combat blow lands and races to your target.
- Special weapons and armour glow red, green or blue on your character. At night the item itself lights up in its own shape and casts a soft halo of that shape onto the ground around it, rising and falling with the pulse. Weapons glow a little brighter than armour.
- Activating an ability wraps you in an aura and plays its sound, and everyone nearby sees it. Weapons get an attack aura and Merien armour a protect aura, and the aura lights the area too.
- The ability slot is smaller and counts down in minutes, then seconds. Hover over it for the item, its state and what it does.
- Every tooltip, including those over the health bar, status icons and action bar, now grows and shrinks with your UI scale setting.
- New armour, shield and boot affixes from the original: Mana Converting turns part of the damage you survive into mana, and Health, Mana and Stamina Recovery speed up that pool's regeneration by up to 21% per piece (7% on boots).
- Health stops regenerating for 3 seconds after you deal or take damage, then picks up where it left off; mana and stamina keep regenerating.

**Changed**
- Damage now rolls as in the original: a weapon's dice make middle values common and its extremes rare, Strength adds 1% per 5 points, and bare hands hit for 1 to Strength/12.
- Agile is a single affix again, as in the original: every Agile item gives the same one step of attack speed.
- Health, mana and stamina now regenerate a share of your maximum on a steady beat (health every 15 s, mana every 20 s, stamina every 8 s), so bigger pools refill in about the same time.
- Spirit shortens how long health and mana take to refill; stamina refills at the same pace for everyone.
- Maximum health, mana and stamina now weigh your stats differently: Vitality and Strength for health, Magic for mana, Agility and Strength for stamina. A new character starts with 22 stamina, as in the original.
- The Battlemage preset now puts points into Magic, and the Support preset splits its Intelligence with Magic.

Summary: Regeneration is now a share of your pools on a steady beat, health pauses during fights, spell spam is fixed, two class presets were rebalanced, and the 1999 special items return with their abilities. (2026-11-04)
