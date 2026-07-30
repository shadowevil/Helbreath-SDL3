## A plan for rebuilding the lighting system, its first pieces built, and effect lighting set aside until it is done

**Fixed**
- The developer light read-out reported a time of day frozen at midday; it now shows the hour the scene is actually lit at.
- Lamplight spread as a wide circle instead of the flattened oval that ground seen at an angle should have, so each lamp lit twice the area it was set up for and washed the whole street instead of pooling on it.

**Added**
- A "Blended light" graphics setting chooses how overlapping light will be blended. It has nothing to act on until the new lighting starts putting lights back.
- A developer switch flips the lighting back to the old model on the spot, and the developer light read-out now shows both models at once so the two can be compared without waiting for the same hour to come round again.
- A soft glow now hangs around a lit lamp head, between its white-hot centre and the dark. With the light on the ground below kept low, the flame reads as burning up in the air rather than as a bright dot painted on the artwork.

**Changed**
- Lamp posts and wall torches light the world again, now through the single lighting system rather than each drawing its own glow three separate ways.
- Lamplight now lands in two parts, the way light from a real fitting does: a bright pool with an edge you can see where the beam meets the ground, sitting inside the wider soft glow that spills past it. Before, one single fade tried to be both and read as a flat wash with no pool in it anywhere.
- How defined that edge is follows how brightly the lamp is burning, so a lamp at full strength lays down a clear pool while one guttering or barely lit just fades away from its centre.
- Lamps now switch on at nightfall instead of slowly brightening as the sun goes down, and burn at a steady strength once lit. A lamp is something somebody lights, and having every lamp in town swell in unison over several minutes read as an effect being played rather than as dusk arriving.
- Lamplight is a little less orange and its pools are wider, after two rounds of sizing.
- A shadow no longer falls across the thing casting it. Shadows lie on the ground, so anything standing up out of the ground - a lamp post, a character - is now kept clear of them, instead of wearing its own shadow across itself.
- A lamp's shadow is now blocked out of that lamp's own light, so standing close to a lamp gives you a strong shadow instead of one that faded away the nearer you got.
- Shadows now fall away from whichever light is actually strongest where you are standing. Step into a lamp's pool at night and your shadow swings away from the lamp, stretching long the way a low nearby light casts; walk out of it and the moon takes over again. Both handovers happen while the shadow is faint, so the direction change is not a snap.
- Shadows are now the absence of light rather than dark paint on the ground. A lamp shining across a shadow fills it back in, instead of the shadow staying a dark patch sitting on top of lit ground - and anything standing in a shadow is now shaded by it, where before a character walked through one completely unaffected.
- The game now draws through a newer graphics backend. Nothing should look different, but it made a few things behave differently and those were adjusted: screen fades cover the whole window again, a window returning from fullscreen no longer keeps its black bars, the vsync setting works again along with an uncapped frame rate, and opening a dialog no longer costs a large chunk of the frame rate.
- The scene now starts in darkness and the sun and the moon light it like any other light source, instead of daylight being the absence of any lighting at all. Nothing should look different yet - that is the point - but the sun can now be blocked by something in the way, which it never could before.
- The soft light that marks where your character is standing is now a light of its own instead of a side effect of the night colours, so a later change to the moonlight can no longer quietly dim it or take it away. It looks exactly as it did, and it still never casts a shadow or gets hidden behind a cloud.

- Magic and combat effects light the world again, and they work it out from their own artwork rather than from hand-written settings. Each effect is given one number - how bright a pixel has to be to count as light - and everything else follows from the picture: how bright it burns frame by frame, what colour it throws, how far it reaches, and how high off the ground the source sits. A fireball's light now rises and dies with the fireball.
- The light an effect throws is per-pixel, so a pillar of fire lights along the whole length of the flame instead of dropping a circle at its feet. Effects still pass behind whatever should cover them - cast a spell behind a tree and the tree still hides it - while no longer being dimmed by the very night they are lighting.
- Lightning lights the world again, brightest at the moment it connects and the strike races back up the channel, then dying away. Before this it lit nothing at all.
- The light each effect throws is worked out once while the loading bar runs, so it never stutters the first time a spell is cast.
- A new authoring tool shows every effect side by side, before and after, so how each one lights can be judged by eye and saved out. 115 effects were set up with it.

**Removed**
- Magic and combat effects no longer light the scene at all for now - a fireball, a bolt or a burning ward leaves the ground around it as dark as it found it, and casts no shadows. Effect lighting will be put back once the rest of the lighting rework is finished, so it can be tuned once against the finished system rather than twice.
- Every other light in the world went the same way and for the same reason: lamp posts and wall torches no longer glow or cast light, fireflies no longer give off a glow, and a lightning strike no longer lights the ground. Towns are dark at night for now, lit only by the moon and the soft light around your character.
- The things that made those lights are untouched otherwise - lamp posts still stand there as artwork, fireflies still fly and blink, and a storm still flashes its strikes on schedule with the thunder rolling in after them.
- Leftover developer controls for the time of day, cloud cover and weather that had stopped doing anything when the server took the sky over.

**Docs**
- A new design plan sets out how lighting will be rebuilt: the scene will start in darkness and everything that gives off light will add to it, so the sun, the moon, a lamp post and a spell all become the same kind of thing instead of four separate effects with their own rules.
- Light will eventually reach each object as it is drawn rather than being painted over the finished picture, so something standing behind a wall is no longer lit as though it stood in front of it, and clouds will genuinely block the sun instead of dimming the whole scene.
- The plan records that buildings are currently a mix of tiles and object art, and how the lighting will be built so that it stops depending on which one a given wall happens to be.
- The plan records that custom graphics shaders were considered and set aside for now, along with the specific point at which it would be worth revisiting them.
- The plan and the lighting notes were corrected on how clouds will block the sky: they have to dim the moon as well as the sun, or every night-time cloud shadow would quietly disappear.
- The plan and the lighting notes record the light around your character as done, why it had to stop being worked out from the night colours, and the two rules that keep it from casting a shadow or being blocked by clouds.
- The lighting plan records how a lamp's light is now built from a bright bounded pool inside a wider glow, why its edge is worked out from how brightly it burns, and the three mistakes that took two days to find - so none of them gets rediscovered the hard way.
- The plan also settles how light will finally respect what stands in front of it, and corrects an earlier note that would have sent the work down a much more invasive path for no benefit.
- The effects guide now keeps everything that was learned about lighting an effect from its own artwork - which settings work and which quietly ruin a light, how to tell a light that has slipped off its artwork from one that leaves part of it dark on purpose, and the settings the eleven converted effects had reached - so the work can start from measurements rather than guesswork when it is picked up again.

Summary: A design plan for a full lighting rework was written and its first steps built - the scene now starts dark, with the sun, the moon and the light around your character all lighting it. Every other light in the world was then taken out: effects, lamp posts, torches, fireflies and lightning all stopped lighting the scene, so there is now exactly one lighting system rather than two overlapping ones. They will be put back one at a time as part of the new system, so each only has to be tuned once; everything learned about them was kept in the design notes. (2026-07-28)
