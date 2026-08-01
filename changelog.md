## The original game's sounds are back, and the two Settings menus finally agree

**Added**
- Every sound and music track from the 1999 game now ships with the game, filed by what each one is: creature, character, spell, interface, ambient or music.
- Creatures make noise again: 72 of them move, attack, take a hit and die with their own voices, and you hear them from where they are.
- Weapons sound: a swing when you strike, matched to the kind of weapon you are holding, and a separate impact on whoever it lands on.
- Characters cry out when hurt, when killed and on a critical blow, and footsteps land as you walk or run.
- Picking up, dropping and using an item all sound now, as does levelling up and equipping your own gear.
- Each map plays its own music again, and dawn and nightfall announce themselves.
- Resting the mouse on any setting's name now explains what it changes, marked by a small info icon.
- A Refresh rate setting controlling how often the game redraws: Unlimited, then the common rates up to 360, plus whatever your monitor natively runs at. It replaces the old FPS cap, which was the same thing under another name; an existing cap carries over.
- The settings pages are now grouped under headings - Display, Interface, Quality, Numeric, Confirmations - instead of one long list.
- The game now ships its own fonts, an icon set and a colour emoji set, with every licence it uses collected in one readable file beside the game.
- Colour emoji can now be drawn in the interface, rendered from a Noto Color Emoji font shipped with the game.

**Fixed**
- Text in the in-game windows was blurry and sat unevenly, some letters a pixel higher than their neighbours. The text was being drawn at three quarters of the size it was prepared at, so nothing landed cleanly on a pixel. The same fault is fixed in the action bar, the settings size preview, and the world-map header.
- Five more places drew text at a size it had not been prepared at, so it read soft: the numbers on the action bar, the name that floats over whatever the mouse is pointing at, the count on a stack of items, the "Sell Item" prompt over a shop, and a window title too long to fit its banner. Nothing moved or changed size - only sharpness.
- Interface icons went blurry after changing resolution, and stayed that way until the game was restarted.
- Leaving a letterboxed fullscreen for windowed kept the black bars, even though a window is already exactly the size you picked.
- Playing in a window permanently erased your fullscreen letterbox/widescreen choice. A window still fills its own size, but the choice is now remembered for the next time you go fullscreen.
- The prompt asking whether to keep a new display setting offered a close button that did nothing when clicked. Keep and Revert are now the only ways out of it.
- The sound tick boxes were backwards - a ticked box meant silenced. Ticked now means the sound plays, as it does everywhere else.
- Footsteps were almost entirely silent: they only played when the character happened to be facing north.
- The loading screen read "loading.step_effects" instead of "effects" while it loaded them, because that piece of text was never written.
- The Settings menu on the title screen was missing eleven settings the in-game one had, and named several of the shared ones differently.
- Long settings pages ran past the bottom of their panel and over the buttons beneath; they now scroll inside it.
- On the action bar, the hunger gauge sat a pixel outside its groove and the experience bar's green fill stopped two pixels short of the end when full.
- Tooltips - the note explaining a setting, and the panel describing an item - were a quarter larger than the window they belonged to and ignored the interface size setting entirely. They now match their window at every size, their text is drawn sharp instead of resized, and one near the edge of the screen sits against it rather than stopping short.

**Changed**
- Text can now be prepared at whatever size a part of the game asks for, instead of only the handful of sizes built when the game starts. Nothing looks different today - every screen still uses the sizes it always did - but the blurry-text fault that has been fixed one screen at a time can now be fixed everywhere at once.
- The game's text is now set in Open Sans. Tahoma, which shipped before, is Microsoft's and was never ours to distribute; its licence forbids bundling it in a game. Bold, italic, semi-bold and light weights now ship too.
- Resolutions on offer are now the standard 4:3, 16:9 and ultrawide sizes up to your monitor's own, instead of every odd size the display reported.
- Display mode is now a straight three-way choice - Window, Fullscreen Borderless Window, Fullscreen Exclusive - with the aspect ratio split out as its own setting rather than being folded into it. Only Fullscreen Exclusive takes the monitor over; the other two leave it to Windows.
- Both Settings menus are now built from one shared list, so they can no longer drift apart in what they offer or what they call it.
- Settings labels are left-aligned with every control - tick boxes included - lined up down the right edge, and each group's heading now stands apart from the settings under it.
- Settings are ordered System, Graphics, Game, Sound, and Debug for developers.
- Blades and arrows now sound different from fists when they land. The original game could only ever play the bare-fist thud, because the information needed to pick the right one never reached it.
- How far you can hear now follows how far you can see, instead of a fixed distance that was set for the much smaller 1999 window and cut off creatures in plain view.
- Sound now falls away far more steeply with distance, so something across the screen is genuinely faint rather than merely quieter.
- The button click is now the original game's click, replacing the placeholder.
- One sound was filed under the wrong name: it was recorded for an ice storm, and the only place the original still played it was a leftover joke screen.

**Docs**
- The developer notes on running the game for testing no longer suggest running it with no window on screen: the new graphics backend needs a real window, and going without one quietly swaps in a lesser renderer while still looking like it worked.

Summary: The original game's sound set now ships with the game and plays in the world - creatures, weapons, footsteps, items, music and time of day - and how far sound carries now follows the view. The two Settings menus are now generated from one shared list, so they offer the same settings under the same names, grouped under headings, with an explanation on every row. Spell sounds are deliberately left unbound; they are being matched to spells one at a time by ear. (2026-07-31)
