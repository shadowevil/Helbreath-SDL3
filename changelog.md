## A second lighting layer, light that is blocked by what stands in front of it, and a move to Vulkan

**Added**
- A second lighting layer sits over the finished scene. Until now every light was capped at the brightness its surroundings were painted at, so nothing could ever look like it was blazing - a strike could not flash and a burst could not blow out.
- Light is now blocked by whatever stands in front of it. A lamp no longer lights the face of someone standing between it and the camera, worked out from the order the scene is already drawn in rather than from anything newly authored.
- Lightning lights the world along its whole channel, and brightly enough to blow out what it passes. It had been dropping a dim circle at the point it struck and nothing else.
- A lamp or torch can now be told which way it throws its light, how big and what colour the glow around its own flame is, and how it gutters. A flame's light drifts and breathes instead of burning perfectly steady, and each fitting does it on its own rhythm so a row of them never pulses in unison.
- Clouds now block the sky instead of darkening the picture. A cloud passing overhead takes away sunlight and moonlight, while a lamp standing under it burns exactly as brightly as it did - where before an overcast dimmed the lamps along with everything else.
- Sunlight and moonlight now come down in shafts through the breaks in the cloud, leaning with the hour and sweeping across the ground as the cloud drifts over the gap and closes it.
- Storm lightning now comes down as a bolt. A strike draws its own jagged channel from the cloud to the ground, blazing white at its core, and the flash it throws lights the world around it and swings shadows away from where it lands - it had been a white flash with nothing in it.
- Fireflies light what they pass. Each bug glows with its own blink, and its glow slips behind the branches and back out as it circles - the tree hides the light exactly as it already hid the bug.

**Fixed**
- On a machine without Vulkan the night had no lamps, torches or effect light at all, and said nothing about why. The game now recognises a graphics driver that cannot do the new lighting and falls back instead of losing the light.
- Spell and effect light was counted twice, so anything set to burn brighter than full spilled roughly half again as much light as it was meant to. Most of the brighter effects in the game were affected.
- Light from a spell or effect passed straight through walls and trees. Lamps were already blocked by what stood in front of them; the brightest lights in the game were not.
- Sun and moon shafts came down indoors, through the ceiling.
- One street lamp threw no light behind itself. It had been set up to aim its light in a direction, back when only the faint outer glow was aimed and the bright part still went everywhere; now that both are aimed, the setting was wrong for a lamp with a glass globe and has been removed.
- Clouds were being measured as thinner, and a different shape, than they are drawn. Sunlight got through where the sky should have been blocked, and shafts opened over cover while closing over clear sky - leaving almost none at all under a real overcast.
- A lamp set to flicker at full strength switched off entirely at the bottom of each flicker, while still casting shadows from a pool that was not there.
- A spell whose impact had both a beam and a burst set the burst off before its projectile landed.
- A mistyped brightness in the effect or lamp files could bring the game to a crawl. Those values are now bounded, and the game says so in its log when it has to clamp one.
- Clouds stopped being drawn when you walked away from them and reappeared when you came back, which broke the sense that they were simply there.
- Cloud puffs read as flat circles. They now vary in thickness where they overlap instead of showing a hard rim wherever one sticks out of the mass.
- The release build of the game had not compiled since the new lighting landed, and nothing caught it.
- A firefly's glow lagged a fraction behind the firefly itself.
- A one-shot effect held its last frame while its shadow jumped back to the start underneath it.
- Whole rows and columns of cloud were being drawn each frame just off the edge of the view where nobody could see them.
- An effect that gives off light no longer casts a shadow of itself onto the ground it is lighting.
- A bolt's light ran a fraction of a second behind the bolt, so the channel was at its brightest while the strike was already dying away.
- The burst where lightning strikes now goes off when it strikes, instead of during the flicker before it arrives and finishing before the flash.
- How bright a spell says its lightning should burn is read again; the setting had been ignored since the lighting rework began, so every bolt lit the same regardless of what its spell asked for.
- Lamps flicker again. Every lamp in the game carried a flicker setting that had quietly done nothing since the lighting rework began.

**Changed**
- A character's weapon, shield and armour now block light the way the character does. Only the bare body did before, so a lamp lit straight through a raised shield or a drawn sword. Shadows are unchanged - they are still cast by the body alone, as they always have been.
- Sunlight is yellow, and turns orange as the sun drops. Dawn and dusk now change colour as well as brightness instead of being the same white light turned down.
- An overcast no longer darkens the world twice. Clouds were charging the scene once where their shadows fell and again as a flat dimming of the whole sky, left over from when cloud shadows were painted on rather than blocking the light.
- How bright an effect is set to burn now means something past full strength. An effect set brighter than the scene can hold spills the excess into the new layer and over-exposes, where before everything past full was quietly thrown away.
- Lamp flames moved onto that same layer, so there is one way for anything in the world to burn brighter than its surroundings instead of each light bringing its own.
- The game now draws through Vulkan where it is available. The graphics layer we build on cannot run the new lighting on its Windows-only path at all, and does on this one; where Vulkan is missing the game falls back and simply goes without the effect.
- Developer switches were added for the new lighting, and the graphics tools can now be asked to report what the graphics card refuses rather than failing in silence.

Summary: Light can now exceed the brightness of the art it lands on, which is what lets a burst read as blazing rather than merely lit, and it is now blocked by whatever stands in front of it instead of washing over the whole scene. Lightning lights along its channel again. Making it all work needed a move to Vulkan. (2026-07-30)
