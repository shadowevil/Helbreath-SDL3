## Death waits for you to Revive, characters gain a seven-stat build you grow with level-up points, items and places show their proper names, combat gains Strength-scaled damage and armour/clothing defense, a first wardrobe of clothing plus stackable resource drops arrives, and a wave of interface fixes lands alongside gold, food, and stamina/hunger systems

**Fixed**
- Hovering an item no longer lights up items in a window hidden behind the one you are pointing at.
- Item tooltips now draw above the action bar instead of being hidden behind it.
- The Character window remembers which stat categories you had chosen when you close and reopen it.
- Clicking Level Up now brings the Level Up window to the front (it used to open behind the Character window).
- Equipped pieces on the Character doll now layer in the correct order and no longer spill outside their slots.
- The drop-amount and drop-confirmation dialogs no longer show a dead close (X) button.
- Holding the mouse no longer sticks to the first target: the action now follows the cursor, so moving off a target stops it and moving onto another switches to that target's action.
- Right-click is now a pure action (never a move): it follows the cursor to switch or drop its target and no longer sticks to whatever you first clicked.
- Moving a single tile no longer leaves your character frozen in the walking pose.
- Food (Meat, Bread) can now actually be eaten from the bag to restore hunger.
- Gold can always be picked up, even when your bag is full.
- A worn cape now layers in front of or behind your character depending on which way you face, instead of always sitting behind.
- Stack counts now sit just below their item's icon, right-aligned so a long amount flows leftward.

**Added**
- A Gold currency, shown with thousands separators (e.g. 100,000), plus Meat and Bread you can eat to restore hunger.
- Hovering a piece worn on the Character doll now shows its tooltip, just like the equipment slots do.
- Running now costs stamina, and spending stamina slowly eats into your hunger; eat food to top hunger back up.
- Healing - natural regeneration or a drunk potion - now shows a green "+N" floating up from your character.
- The stamina and hunger bars show their values (hunger as a percentage) when you hover them.
- A Cape and a Wizard Hat you can wear, which show on your character, on the paper-doll, and on the action-bar portrait.
- Health, Mana, and Stamina now regenerate on their own over time - the regen quickens and grows with the pool's main stat (Vitality for Health, Magic for Mana, Spirit for Stamina), Spirit also speeds Health and Mana regen, and Stamina only refills while you are not running.

**Changed**
- When your character is slain the death animation plays out fully and the body stays where it fell instead of instantly respawning; a movable "You have died" window appears with a Revive button.
- Reviving returns you to your home town's spawn point (for a Traveler, the starting town's initial spawn); while dead you cannot move, attack, pick up, drop, use, or rearrange items until you revive, and the death window itself cannot be closed or scrolled.
- Monsters now ignore a fallen player: they never target a corpse and give up the chase the moment their target dies, and a fallen body no longer blocks the tile (players and monsters walk over it).
- Other players see your fallen body as a corpse, even if they arrive after the killing blow.
- The Settings window's System tab gained Switch Character and Logout buttons in a new bottom bar.
- Logging out, switching character, or disconnecting while dead simply revives you at your home town the next time you log in - a death is never saved.
- Characters now have seven primary stats - Strength, Vitality, Dexterity, Intelligence, Magic, Spirit, and Agility - replacing the old lineup (Charisma is gone).
- Character creation starts every stat at its base with ten points to place by hand; optional archetype buttons (Warrior, Mage, Archer, Support, Battlemage) fill a suggested spread you can still fine-tune, and the presets are authored on the server so they can be re-tuned without a game update.
- Each level-up now grants stat points; a new Level Up button on the Character window opens a window where you raise stats and apply them together, and the Character sheet lists all seven attributes and your unspent points.
- Raising a stat updates your Health, Mana, and Stamina automatically, and the level cap is now 160.
- Existing characters keep their stats and are granted the level-up points they had already earned, with the old Charisma refunded into the pool.
- Items now show their proper name, a written description, and their effect spelled out in the tooltip - a health potion reads "Small Health Potion" with "On use: Heals the user for 5-35 health." and a short flavour line, instead of an internal code.
- Places show their proper names too: the on-screen location, the Character sheet, and the big map now read names like "Traveler Zone" or "Aresden Farm" instead of an internal code, and many monsters show their real names.
- The character-creation archetype buttons (Warrior, Mage, Archer, Support, Battlemage) now show their proper names as well.
- These names are delivered from the server and kept on your machine, refreshed automatically only when they actually change - so item, place, and monster names (and future translations) can be updated without a game patch, and they even update live while you play.
- Weapons now deal their own damage: a wielded weapon swings for its own range instead of a bare fist (the Dagger hits for 3-6, a step up from unarmed 1-5), and a weapon's tooltip shows its "Damage: min-max" line.
- Strength now scales melee damage: the same weapon hits progressively harder as your Strength climbs, up to double damage at maximum Strength.
- Defense now blocks a percentage of each hit instead of a flat amount, with a cap so no one is ever fully immune - heavily-armoured targets take softer hits rather than shrugging every blow down to a single point.
- Armour and clothing can carry a Defense value that lessens the hits you take (the Wooden Shield gives 5); defense only counts on armour or clothing and is ignored on anything else.
- The Character window's stats gained a Combat view showing your potential Damage range (your weapon or fists scaled by Strength) and your total Defense from worn gear.
- A first set of clothing you can wear arrives - shoes, longboots, a shirt, trousers, knee trousers, and a skirt - each shown on your character out in the world and on the paper-doll, and each adding a little Defense.
- Some garments are restricted by sex: the skirt is worn only by women, and trying to wear a garment meant for the other sex is refused with an on-screen notice.
- Item tooltips now name an item's category and material (for example "Clothing - Feet" and "Leather") and flag a "Female only" garment.
- The first stackable resource items appear - Slime Jelly and Mushrooms - as the groundwork for monster and forage drops in a later loot system.
- While you hold the mouse button, your action follows the cursor - sweep onto an enemy to attack, onto yourself to pick up, onto open ground to walk.
- In the Level Up window you can hold the middle mouse button to add points steadily, and Shift / Ctrl / Ctrl+Shift add 10 / 5 / all points per click.
- The action-bar portrait now reflects the gear you have equipped - your helm, cape, and chest/shirt show on it and update as you equip and unequip.
- The map name and coordinates moved from the top of the screen into the action bar's middle band; the old "Helbreath" title and "Esc to leave the world" hint are gone.
- Your Health, Mana, and Stamina pools are now built from a weighted mix of stats plus a per-level bonus, so how you build your character shapes each pool.

Summary: Death becomes something you recover from on your own terms - your character stays fallen until you press Revive, monsters leave the body alone, and Switch Character / Logout now live in the Settings System tab (dying then leaving auto-revives you at home on next login, with no death state ever saved). Characters are also built from seven primary stats chosen at creation via archetype presets and grown afterwards: every level-up grants points you spend from a new Level Up window, your vitals update as you raise stats, and existing characters keep what they had and receive any points they had already earned. Items, places, monsters, and the creation archetypes now show their proper written names instead of internal codes, delivered from the server and cached on your machine so they can change without a game update. Combat gains real teeth: weapons swing for their own damage scaled by Strength, armour reduces hits by a percentage (Defense you can see on the Character window's new Combat view), and armour and clothing carry their own Defense. A first wardrobe of clothing (shoes, boots, shirt, trousers, skirt) now shows on your character and adds Defense, some garments are sex-restricted, and the first stackable resource drops (Slime Jelly, Mushrooms) lay the groundwork for a loot system. Finally, a wave of interface fixes (hover, tooltips, Character-window layering + memory, Level-Up focus) lands next to new gold (with comma-grouped amounts), edible food, and living stamina + hunger: running now spends stamina which slowly drains hunger, healing floats a green number, and the level-up window gains modifier-key and middle-mouse shortcuts. Health, Mana, and Stamina also regenerate on their own now (scaled by your build), the pools themselves are stat-weighted, a Cape and Wizard Hat join the wardrobe and show on the action-bar portrait, and the on-screen location moved into the action bar. (2026-07-03)
