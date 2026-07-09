## Instant intro + a real loading screen, and UI buttons now click

**Added**
- UI buttons now play the original game's button-press click sound. It is wired across the menus, dialogs (and their close buttons), and the in-game action-bar and stance buttons. The sound is the 1999 client's own button click, converted to the game's audio format and added to the sound set.
- The world now has living ambiance: a nature sound bed follows the in-game time of day, with separate dawn, daytime, and night beds that crossfade smoothly as the hours pass. Daytime and night each rotate between two variations so the loop never feels repetitive, and the short dawn track plays once at first light.
- Weather is now audible: rain starts almost inaudible at the first few sprinkles and swells gradually into a full downpour as the rain turns heavy, a low storm rumble rolls in during thunderstorms (distant as a storm builds, loud when it is overhead), and each lightning flash is answered by a thunderclap that comes from the direction of the strike after a realistic delay - near bolts crack almost at once, far ones rumble late and faint. The time-of-day nature bed ducks quietly under the weather and returns when the skies clear.

**Changed**
- Almost all of the startup asset loading moved onto the loading screen (behind the progress bar). Before, the heavy loading ran on a blank window before the intro logo even appeared, holding it back; now only the few things the intro and loading screens actually need load first, so the intro appears right away.
- The loading bar advances through clear, labelled stages as it works - "game data", "world maps", "sprites", and a final "almost ready" check - with the current category shown above the bar, instead of the bar filling on a fixed timer.
- The main-menu ambiance now plays continuously across the front-end (main menu -> login -> character select) instead of cutting out between screens, and ends when you enter the world. It now loops with a crossfade, so the track never clicks at its loop seam.
- Step inside a town building and you now hear the town's weather through the walls - if it is raining outside, you hear the rain indoors. Buildings used to brew their own separate, nonsensical weather; each indoor building now takes its weather from the outdoor town it opens onto. (No rain shows indoors - only the sound carries in.)

**Fixed**
- The Tunic clothing item shows its on-character art again (its art was referenced with the wrong capitalization and no longer matched the artwork file).
- Falling rain now layers correctly with the world: each raindrop is sorted by the tile it lands on, so a drop falling in front of a tree or building draws over it and one falling behind is hidden, instead of all the rain painting flatly under everything. Ground splashes still sit on the bare ground under the world.
- The health, mana, stamina, and hunger bars now seat squarely in their slots on the action bar at any action-bar scale; when the bar was scaled down they used to drift off their grooves (a full bar leaving bare slot showing) from rounding. The whole HUD now scales as one piece so the fills track the background art.

Summary: The intro logo now shows immediately and the real loading happens on the loading screen, where the bar steps through labelled categories. UI buttons across the menus, dialogs, and the in-game action bar now play the classic button-click sound, and the world gains a time-of-day nature ambiance bed that crossfades through dawn, day, and night plus rain, storm rumble, and directional, delayed thunderclaps that track the weather - and indoor buildings now hear their town's weather through the walls. The Tunic clothing shows its model again. No other gameplay changes. (2026-07-08)
