## Magic arrives - sixty-four spells in five elements, fields that burn whoever stands in them, and magic you can see on a body

**Fixed**
- **A spell arrives when it looks like it should.** A bolt used to sit invisible for up to a second and only then set off, so distance was paid twice and the damage landed before the projectile did. It now leaves on your click, crosses the ground at the speed it was drawn for, and strikes exactly when it arrives.
- An incantation lasts until you cast it or stop it, instead of expiring on a hidden timer.
- You can walk away from a spell you have started. Moving cancels it, rather than refusing to let you move at all.
- Taking a hit interrupts a spell you are casting, as does dying or being teleported away.
- Right-clicking to abandon a spell now actually stops it. Previously the incantation ended on your screen but not in the world, which could leave your character unable to move, attack or cast anything until you logged out.
- Blizzard's ice reaches as far as you are allowed to aim it, and its storm no longer plays faster than the damage it is doing.
- **A spell's burst now covers the ground it actually harms.** Ice Strike dropped twenty-one shards into a patch a third the size of the area it damaged; the shards now fall across the whole of it. The same was true of Mass Ice Strike, Energy Strike, Lightning Strike and Mass Magic Volley.
- Meteor Strike is a single impact with a splash around it, rather than one meteor that flattened a whole square of ground you never saw it touch.
- **Spells aimed at a person now hit that person.** Clicking someone's body used to aim at the ground a tile or two behind them, so a shield cast on a friend simply missed. Every spell now lands on the tile of whoever you clicked, and still lands if they take a step while it is in the air.
- **Spells that throw many projectiles now land many hits.** An ice storm dropped thirty shards and dealt damage once; each shard is now its own strike, staggered, with its own splash.
- A spell with nothing to throw no longer waits for a projectile that does not exist - a heal on someone across the room lands the moment you cast it, instead of a third of a second later.
- Magic Protection was protecting against nothing at all. It now turns aside half of what hostile magic would do.
- Cancellation works on yourself and your allies, not only on enemies - and it strips wards and holds while leaving poison and chill to run their course.
- Blizzard's storm now harms the ground beside its path as well as the path itself.
- The storm damages whoever is standing in each patch of ground as the ice reaches it - so walking into a blizzard hurts, walking out of one saves you, and someone caught mid-step takes a share rather than all or nothing.
- Energy Bolt is one bolt again. Its splash still catches everything around the target, but you no longer see nine projectiles for a single cast.
- Healing at full health does nothing at all - no number, no flinch - and a heal no longer makes its target stagger as though it had been struck, nor reads out as damage.
- Clicking an enemy standing on top of you attacks it, instead of trying to pick something up off the floor.
- The buttons along the bottom of the screen no longer stop working when a window is dragged underneath them, and a window can no longer be parked where its title bar is unreachable.
- Damage numbers arriving at the same instant stack upward instead of piling into an unreadable smear, and no longer creep up the screen under sustained attack.
- Practice dummies no longer drop gold, and a creature set to award no experience now awards none.
- **Poison damage after you leave the cloud was invisible.** It was always happening - it simply never drew a number, because no lingering effect in the game ever had. Poison, burn and anything else that harms you over time now show what they are doing.
- A field laid on water no longer sits where nothing can stand.
- Dying in your own spell can no longer mark you as a murderer.
- **Earth Shock Wave is a wave again.** It was drawing its whole corridor once for every step it took, two hundred sprites deep, which fused into a solid smear of light. Mass Fire Strike had the same fault and nobody had noticed.
- **Lightning no longer keeps striking your own tile.** During a storm it was picking whatever was nearest the middle of your view - which is you - so the same spot was hit again and again. Strikes are now spread across the sky and cannot land twice in the same place.
- The rune circle under a caster sits at their feet rather than a tile behind them.
- **Running no longer snaps you backwards.** Roughly one step in thirty was refused as "too fast" and rubber-banded you to the tile behind - not because you were moving too fast, but because the server stalled for a fifth of a second every five seconds and then judged every step that had piled up behind the stall as though it had arrived at once. The stall is gone and the speed limit now forgives a short burst without raising the speed you can actually sustain.
- A refused step no longer manufactures a second one: being snapped back used to put you somewhere the next step disagreed with, so one rejection became two.
- **Absolute Magic Protection is absolute.** A spell's status can no longer land on you through it, and poison already in you stops hurting the moment you raise it.
- Standing in a hazard while immune no longer flashes "Immune" over your head twice a second.
- **A resurrected player is really back.** Their own screen no longer keeps the "You Have Died" window up, other players no longer see them walking while they run, and monsters and spells no longer find them harder to hit until they relog.
- A spell you cannot cast names the requirement you are actually missing - intelligence, level or Spirit - instead of always blaming intelligence.
- Five spells whose tooltips showed no numbers - the heals, restores and drains - now show them, and the field spells say how long they last and what they do each second.
- **Berserk shows at night.** Its orange glow is brighter and warmer, and a berserker now gives off a faint warm light of their own, so the fury reads in the dark as well as by day.
- **Electrocuted crackles with real lightning.** Small branching yellow sparks dance off the body, by day and by night, instead of a ring at the feet.
- A player killed by someone else's burn now counts as killed by whoever set them alight, so the murder rules apply exactly as they would to the spell itself.
- A glow, a light or an aura no longer lingers on a body after death; it goes the moment the body falls.

**Added**
- Spells are real - the fire, lightning and ice families, the healing and stamina spells, Create Food, Poison and Cure, Tremor, Cancellation, and four protections.
- **Spells that throw several strikes at once.** Energy Strike lands five, Lightning Strike six, Mass Fire Strike three across a wide field, and Triple Energy Bolt three - each strike scattered at random and splashing on its own, so no two casts look the same and the field of fire is genuinely uneven. The further a strike lands, the later it arrives, so a volley staggers itself.
- Casting is two steps - pick the spell to begin the incantation, then click where it should land. The aim can be given while you are still chanting.
- Everyone nearby sees a caster wind up. The rune circle at a spellcaster's feet was only ever visible to the person casting it; it is now drawn for every player who can see them, along with the incantation.
- **Protective wards you can see.** Defense Shield, Greater Defense Shield, Magic Protection and Arrow Protection lay a ward on a tile, and whoever is standing there carries a glowing aura at their feet for the whole minute it lasts - visible to every player nearby, not just to you. The two shields are the same ward in two strengths, told apart by colour.
- Defence and magic protection actually change what a blow does to you, and the character sheet shows the buff in its total rather than quietly under-reporting.
- A rebuilt spell book. Spells are organised into circles you page through with the mouse wheel, each showing its element in that element's colour and what it costs to cast.
- Hovering a spell for a moment explains it - what it costs, what element it is, what intelligence it needs, and what it does, with its real numbers written into the description.
- A spell you cannot cast yet still appears in the book, greyed, and tells you why. Losing the intelligence for a spell no longer takes it away from you; it simply waits until you meet the requirement again.
- Create Food makes a meal on the ground - meat or bread, an even chance of either.
- A training dummy that cannot be killed, so you can practise on something that stays put.
- Speech appears in a proper bubble now - a panel with a tail pointing at whoever spoke.
- The ornate damage-number lettering is a Graphics setting you can turn on and off, instead of an undocumented key that changed it by accident.
- **Six lingering field spells.** Fire Wall, Fire Field, Poison Cloud, Spike Field, Ice Storm and Cloud Kill leave a hazard on the ground that burns for thirty seconds and harms whoever is standing in it, tile by tile, once a second. Walk in and it hurts you; walk out and it stops. They stack by kind, so a fire field laid over a poison cloud leaves both ticking, while a second fire replaces the first.
- A field placed out of sight keeps burning while you are away, and joins its animation mid-flame when you come back into view rather than restarting from the ignition.
- A field outlives its caster. Lay one down, walk off, and it keeps burning without you.
- **Your own fields burn you.** A fire or a poison cloud you laid down harms you exactly as it harms anyone else, and safe attack mode will not let you place one at all - once a field is on the ground it is a thing on the map, not something you are still doing.
- **Fourteen more spells.** Earth Shock Wave, Earthworm Strike, Absolute Magic Protection and Celebrating Light; Hold Person, Paralyze, Berserk and Inhibition Casting; and the resolvers behind Stamina Drain, Recall, Summon Creature, Resurrection and Scan.
- **Hold Person and Paralyze are a deliberate pair** - the first lasts twice as long but breaks the moment you are hit, the second is half the length and nothing but time or Cancellation will end it.
- **Resurrection asks.** A dead player is offered a revival and can decline it; they come back where they fell, not at their recall point.
- **Scan** tells you a target's health and mana, and only you - nobody else on screen learns it.
- **Berserk doubles your physical damage** for a minute and shows it: your body and armour take an orange glow.
- **All sixty-four spells are in.** The last of them: Confusion and Mass Confusion lie to a victim about who is friendly, Confuse Language scrambles what you read and write, Invisibility hides you from enemies while your footsteps still give you away, Detect Invisibility reveals them, Possession steals an item off the ground from across the room, Armor Break strips durability off what your target is wearing, Summon Creature calls something to fight for you, Illusion and Mass Illusion make everyone a victim sees wear the victim's own face, and Illusion Movement and Mass Illusion Movement lie about which way their feet are taking them.
- **Broken equipment comes off, and stops helping you before it does.** A worn item at zero durability no longer quietly gives its defence or its damage.
- **A summoned creature is yours.** It follows you two tiles behind, attacks what you attack, defends you when something attacks you, and steps aside instead of trapping you in a doorway. Lose it by logging out and it goes feral rather than hostile - and it remembers you if you come back before it fades.
- **A resisted spell says so.** Scan, healing, dispels, drains and teleports all used to fail in total silence, which was indistinguishable from a broken spell.
- **Inhibition Casting has a symbol of its own.** It was the one status in the row that drew an empty plate.
- **You can see what is wrong with someone.** Electrocuted, burning, confused and babbling characters now look it to everyone around them.

**Changed**
- **Safe attack mode returns.** Rather than each spell deciding whether it can hurt a friend, you decide: Ctrl+A protects your allies and yourself, holding Ctrl makes a single action unsafe, and standing in your own blizzard hurts while it is off. It starts off, it shows on the stance button in amber, and it remembers what you set.
- **A row of status icons above the action bar**, with a countdown ring on each and a tooltip naming what it does and how long is left. Yours are on the left if they help you and the right if they harm you; everyone else reads your state from the glow on your body.
- The chill is called Chilled rather than Frozen, because it slows you and never held you still.
- A day and a night are half an hour each.
- Speech is larger, sits higher above the speaker, and text drawn in the world - names, speech, damage - scales with the world as you zoom out, so it belongs to the scene instead of staying one fixed size on top of it.
- The spell name over a caster's head sits clear of their head and the rune circle.
- Small damage numbers are larger and easier to read.
- Spell names come from the server, so they can be translated like every other name in the game.
- **Every spell's damage now comes from one curve.** What a spell hits for is derived from the intelligence it demands and the mana it costs, instead of thirty-four numbers tuned one at a time - so a spell that asks more of you reliably does more, and Blizzard sits at the top of the ladder.
- **Splash damage does half of a direct hit**, and it is drawn as a smaller number beside the main one, so you can tell which part of a strike landed on you and which merely spilled over.
- No spell hits the same target more than three times, however many projectiles it throws. A shower of ice is still a shower, but it can no longer stack into an instant kill.
- **Mana no longer regenerates on Magic alone.** Magic still drives most of how much you recover, but Spirit now decides how often - so a caster who invests in Spirit refills steadily, and one who invests only in Magic refills in bigger, rarer chunks.
- The spell book page holds eight spells instead of seven, and the wheel now scrolls a page that overflows while still changing circle everywhere else.
- **Status effects now look the way the original's did.** Each one is drawn the way 1999 drew it rather than all of them sharing one colour wash - a held body flattens, a frozen one goes cold by having the red drained out of it, and Berserk's glow is the character's own art lit up rather than paint laid over it.
- **Invisibility carries no colour at all**, as in the original - the pale hue is the ground showing through you - and an invisible body casts no shadow.
- Earth Shock Wave travels as a single wave along the ground instead of three lines at once, and moves half again as fast.
- **Invisibility no longer runs out.** It holds until you cast, attack, take damage, are revealed by Detect Invisibility, or are dispelled - and it now actually turns you translucent, with a gentle ripple running through you.
- **The status icons are sharper.** They were stored far larger than they are ever drawn, which sounds safe and is not: the renderer samples only a few pixels of a shrunken image, so most of the detail was thrown away every frame. They are now stored close to the size they appear at.
- The action bar's maximum scale is 150% rather than 200%.
- **Spell and status descriptions are shorter**, and their numbers come from the game itself, so they no longer go stale when a spell is rebalanced.
- **Every spell has an element** - Magic, Fire, Ice, Earth or Lightning - shown in the spell book and its tooltip in that element's colour. Air is now called Lightning and Water is Ice, and thirteen spells that had been filed under the wrong element are Magic.
- A Magic spell's damage is drawn in violet, while "Resisted" and "Immune" keep one neutral colour whatever the spell's element.
- **A poison cloud poisons; it no longer strikes.** Poison Cloud and Cloud Kill only poison whoever stands in them, and poison never finishes anyone off, so a cloud wears its victims down to their last breath but never kills.
- **Fire fields set you alight.** Fire Wall and Fire Field still burn whoever stands in them, and now set them burning as well, which keeps hurting after they step out.
- **Spirit makes a healer.** Great Heal restores about 200 at 200 Spirit, instead of barely more than its base.
- **Tooltips show your own numbers.** A spell's damage, its healing and how hard its poison or burn bites are worked out from your own stats, so Great Heal at 200 Spirit reads 109 to 291 rather than its base 12 to 32 - and spending a point changes the next look.
- Poison, the poison clouds, and the fire spells and fields now say in their descriptions how hard they hit each second and for how long.
- **Invisible allies still show what is on them.** A friend who is invisible and berserk, chilled or electrocuted still shows it to you and your side. Enemies still see nothing at all.
- **Poisoning, paralyzing or confusing a player is an attack.** It lets them fight back against you without being branded, exactly as striking them would.
- **Poison and Burn say how hard they bite.** Hover the icon and it states the damage each second, worked out from whoever cast it.
- **Invisibility is a steady fade with a ripple through it**, rather than pulsing in and out. A new "Invisibility ripple" setting beside Tree sway turns the ripple off.
- On an invisible ally, status rings and sparks fade with the body.

**Removed**
- The "Blended light" Graphics setting, which did nothing.

Summary: magic is playable end to end - all sixty-four spells cast, cost mana, damage, heal and ward in five elements, and are visible to everyone nearby, with fields that burn whoever stands in them and statuses you can see on a body. Around it: resurrection, pets, tooltips that tell the truth, and a long tail of fixes to casting, movement and readouts. (2026-09-10)
