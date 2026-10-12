## Script hooks, Item Forge content, chat commands and rich text

**Fixed**
- Dark Knights armour now looks properly dark, and tinted armour shows its colour on your character in the world, not only in your bag.
- Item pictures in your bag are no longer cut off at the edge, and items always stay inside the bag.
- Shirts and hauberks sit under chest armour, and putting on a robe takes off your pants.
- Bows no longer vanish behind your character when facing west.
- Creatures now go after your summons as readily as after you.
- In safe mode, holding Ctrl lets you attack neutral creatures but never friendly ones.
- The Berserk glow stays on the creature instead of spilling above it.
- The server windows show only what matters; the detail goes to the log files.
- Spells can no longer be aimed before the cast is ready (hold the button to aim the moment it is), and casting while walking now waits until you stop on a tile.
- Clicking a spot you cannot reach no longer freezes the game; you walk as close as you can get instead.
- Summoned creatures appear the moment they are conjured instead of a few seconds later.
- Creatures that attack the moment they finish a step now show their full swing, and guards make a weapon sound when they strike.
- Travelers can no longer be branded criminals.
- Damage numbers on a player who has just arrived on a map now show the damage actually taken.
- Celebrating Light's fireworks light up the ground beneath them again.
- Holding the button after aiming a spell no longer tries to walk you onto the target, which caused a brief freeze.
- A critical strike lights the ground along its whole length as it travels, in every direction and at every distance.
- Hovering any spell in the shop or your spell book shows that spell's details, not always the first one's.
- Chat bubbles glide smoothly with whoever is speaking instead of jittering as they walk.

**Added**
- A rebuilt item list, with faction-only gear, bows that take only their own kind of ammo, and armour sets.
- Full armour sets give a damage bonus (warrior and archer sets +10% physical, mage sets +10% magic, Dark Knights +5% physical), and the set tooltip lists each piece, greyed out until you wear it.
- A full Dark Knights set leaves a soft smoky silhouette trail behind you as you move.
- New Knights Chestplate; Knights armour wears a silvery bronze tint and Dark Knights armour a charcoal one.
- Status updates (pickups, level ups, hunger, warnings, cooldowns) now appear at the top centre of the screen, drifting upward and fading, and a red alert warns you when your health drops below 20%.
- The experience bar now fills smoothly, like your health and mana.
- Chat supports **bold**, *italic*, __underline__ and ~~strikethrough~~ as you type, in any combination, and NPC dialogue, tooltips and messages can show formatted text.
- Typing / in chat shows a list of the commands you can use, with descriptions.
- Game Masters can turn GM mode on and off with /gm; a GM tag shows over them and on their chat, and their world chat reaches everyone.
- Summoned creatures carry their summoner's name ("ShadowEvil's Orc") and a gold "Summoned Creature" label, and the summoner sees how long each one has left.
- Summoned creatures give no experience when killed.
- New Small Mana and Small Stamina Potions, and Big Health, Mana and Stamina Potions that restore half again as much.
- The Small Health Potion has new art, tinted red to match the other potions.
- Every underwear colour is now available to every character.
- Critical strikes are now limited: you hold one per 10 levels, regain one each minute, and the count shows on the combat mode button.
- A sound setting lets you turn off the guardian angel's arrival and departure sounds.
- Six angel pendants, each in five tiers, worn on the neck: the Pendant of Geburiel, Phylactery of Agiliel, Kamea of Raziel, Icon of Jophiel, Talisman of Raphael and Amulet of Ruhiel.
- Wearing an angel pendant brings out its guardian angel, who floats beside you for everyone to see; higher tiers wear one or two golden rings and shed faint sparks, and the angel arrives in a flash of light that brightens the night; an invisible owner's angel turns invisible with them, and its owner hears it arrive and depart.
- Monsters fight with their own styles: many strike critical blows from a few tiles away, and casters mix spells into their attacks about half the time - Orc Mages hurl Fire Balls, Frosts and Nizies cast Ice Strike, Liches Lightning Bolt, Dragons and Master Mage-Orcs Mass Fire Strike, Giant Lizards Paralyze and Energy Strike, the Demon lands Bloody Shock Wave behind its target and the Wyvern drops Blizzard and Mass Chill Wind; Cyclopes, Hellhounds and the town guards strike critically up close and cast Lightning about half the time.
- Bosses (Liche, Demon, Hellclaw, Tiger Worm, Wyvern and Fire Wyvern) stay alert once roused, and Hellclaw, Tiger Worm and the Wyverns hit extra hard with their critical blows.
- Unicorns leave everyone alone until attacked, then fight back.
- Once a monster has spotted you it keeps after you and attacks from its full reach, even beyond the distance it first noticed you at.
- Summoned creatures last 10 minutes, and fall dead when their time is up, when you wander far from them or when you log out.
- New spell, Teleport (circle 3, 100 Int, 100 mana, 5 second cooldown, sold at the Wizard Tower): once it is readied, a soft mist follows your cursor tile to tile, turning red where you cannot land, and a click carries you to that tile - walls in between do not stop it - and the view glides after you.
- A spell on cooldown has its name shaded in your spell book, the shade sweeping off it from right to left until it is ready again.
- Poisonous monsters leave a trail of green puffs that drift where they walked and slowly fade.
- Your health bar turns green and reads "Poisoned" while you are poisoned, or orange and reads "Burning" while you burn.
- Monsters can spawn Berserk, Warded, Armored, Poisonous, Venomous or Explosive - about half of them carry one, named under their name: Berserk glows like the Berserk spell and hits twice as hard, Warded and Armored shrug off part of magic or physical damage, striking a Poisonous monster poisons you, a Venomous one poisons whoever it strikes, and an Explosive one bursts into Fire Strike where it dies. Townsfolk, guards, cats and rabbits never do.
- Creatures now regain mana over time, each at its own pace.
- Town guards strike every blow as a critical within 4 tiles and call down Lightning on anyone 5 or 6 tiles away; they hunt the town's enemies, players and monsters alike, leave their own town's players alone unless attacked, and the Guard in the starting zone hunts only monsters and cannot be harmed by players.
- Glowing spells in the air - bolts, ice shards, meteors - cast a soft light on the ground below that grows with their height.
- Arrows in flight cast a shadow on the ground that follows them and leans away from the sun, moon or a nearby lamp.
- Clicking the ground to walk shows a soft white ring that spreads out and fades where you clicked, by day or night; it can be turned off in Graphics settings.

**Changed**
- Your left hand's item slot now comes before your right, and ring slots just say "Ring".
- All game text now uses one font, Tahoma, for chat, tooltips, names, bubbles, the shop and the HUD numbers.
- A long chat message can hold formatting without it counting against the length limit.
- A critical strike with a bow uses the critical instead of an arrow, so it fires even with an empty quiver.
- Bows have their own equipment slot; equipping one takes off your shield and weapon, and the reverse.
- Summoned creatures fight like their wild kin, with the same attacks and spells.
- The poison clouds around poisonous creatures now glow over the creature instead of hiding behind it.
- Every map is filled to between half and three quarters of its creature limit, which grows with the map's open ground: quiet maps such as the towns, farms, Tower of Hell and Middleland gain wandering monsters, Middleland adds Orc Mages and more of its rarer monsters, the Druncn City gets its roaming monsters back, and the most crowded maps (the Inferno levels, Procella, the battlefield and some dungeons and hunting zones) thin out.
- Every map has a creature limit; once it is full no monster spawns there and summoning fails until room frees up.
- After a server start, every map keeps filling with monsters for 3 minutes, so the world is populated before you arrive.
- The Barlog is now called the Dragon.
- Anti-aliasing is now two strength settings, World and UI, from 0% to 100%: the UI setting smooths the stepped outlines of items, panels and buttons while leaving the art inside untouched.
- Item pictures in the inventory, shops and character sheet are crisper at large screen sizes, keeping hard edges without a blurry interior.
- A spell's mana cost is set when you ready it, so taking off a mana-saving item mid-cast no longer changes what you pay.
- Creature movement is sent in far fewer, larger updates, easing the load in crowded areas, while other players' movement still arrives instantly.
- Damage numbers and miss words appear only for fights you or your summons are part of, so other people's battles no longer clutter the screen.

Summary: Groundwork for scripted creatures and world events, a rebuilt item list with armour sets, GM commands, a new status feed and formatted text in chat. (2026-10-12)
