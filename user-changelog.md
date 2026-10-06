## Glowing teleports, centred popups and a bug-fix sweep: shop refusals explained, live object reloads, and a round of interface fixes

**Fixed**
- Selling an item a shop won't take now tells you why instead of silently doing nothing.
- Logging in a character that is already in the world now says so, instead of a generic error.
- Dungeon spawners fill completely when the server starts, even in tight walled areas.
- Other players' attacks now play at the world's attack speed, not a fixed default.
- Start and Delete Character are greyed out when the selected slot is empty.
- Stack counts in the bag always show on top, never hidden under another item.
- After switching character, the character select card shows where you actually are.
- The resolution list names 16:10 and ultrawide screens correctly.
- Reverting a display change no longer leaves the refresh rate showing the old value.
- The big map's close button works on a normal click even if the mouse moves slightly.
- Dropdown lists are solid, so the settings underneath no longer show through.
- Values on the Settings System page are no longer clipped at small interface scales.
- A large action bar no longer runs off the edges of a small window.
- Every popup and alert, including login messages, now sits in the exact centre of the window.
- The ping shown in Settings no longer carries over a stale value after logging out or switching character.
- The version text in the corner is smaller, lighter, crisp, not bold, and in the same spot on every screen.
- Standing just in front of a building's doorway (like the Elvine Blacksmith) no longer hides you behind the building, and the teleport glow there shows in front of it.
- Clicking the ground with the big map open no longer leaves your character walking toward the mouse on its own.
- Holding Alt now shows the critical-strike highlight on the stance button in peace stance as well as combat.
- Spells no longer randomly fail to cast for characters with low Intelligence.
- Damage numbers read "-12 pts" instead of "-12pts".
- Getting hit while walking now pauses you briefly and then carries on to where you clicked, instead of stopping the walk.

**Added**
- Teleport spots now shimmer with a soft, drifting glow and firefly lights that bloom on the ground and float away, visible by day and night.
- Clicking to walk somewhere no longer sends you through a teleport on the way; you only teleport when you click one.
- Critical strikes (Alt) now crackle with a quick burst of static sparks that rush from you into your target.
- The new-account screen tells you the password limit of 10 characters.

**Changed**
- The level-too-low message no longer talks about casting when you try to use an object.
- Sharper level badge, minimap player marker and info panel trim.
- Critical strikes (Alt) reach 3 tiles instead of 2.
- Clicking to move during a swing, a spell cast or a hit reaction is ignored, and after a swing or cast there is a short pause before you can move; hold the mouse button and you set off on your own once it passes.

Summary: A sweep through the bug list plus new teleport visuals: teleport spots glow with drifting firefly lights and click-to-move steers around them, every popup sits dead centre, sharper HUD art and version text, clearer shop and login messages, steadier movement around swings, casts and hits, fuller dungeons, and a round of character select, settings, bag and map fixes. (2026-10-05)
