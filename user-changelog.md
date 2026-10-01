## Database tooling branch opened, the game databases rebuilt on stricter rules, and the project reorganized under new coding standards

**Fixed**
- Deleting a character no longer leaves its shop buy-back list behind for a character made afterwards.
- Logging in and reaching the character list are no longer held up while someone else deletes a character, or while the game world is unreachable.
- The character list no longer stays empty when the game's content is set up from scratch.
- The game no longer stutters every 30 seconds, or every 4 minutes when the world saves, because saving now happens in the background.
- The server is ready for players almost immediately after it starts, instead of pausing several seconds to set up the world's monsters.
- The same character can no longer be logged in twice at once, which could duplicate its items.
- Entering the world is a little faster, because your character is fully loaded before you arrive.
- If the server crashes, at most a few hundredths of a second of your latest actions can be lost; items and gold are never duplicated.
- A shop purchase, sale, buy-back, repair or spell purchase now always takes the gold and gives the item together, never just one of the two.
- Switching character or logging out no longer flashes a "connection lost" message.
- Losing the connection now dims the game behind a centred "Connection Lost" message with an OK button, instead of a gray screen with the message in the corner.
- Entering the world is much faster: the map, its minimap and your character's interface are prepared in the background while you log in, and revisiting a map is almost instant.
- Long music and ambient sounds no longer freeze the game for a moment when they first play.
- While talking to a shopkeeper, "(back)" now takes you all the way back to Talk, Shop and Leave, so you no longer have to walk away and click them again to reach the shop.
- Logging in to the world no longer waits on the login server's internal clock, shaving a noticeable pause off every entry.
- A few map exits and one arrival point that led to a blocked or out-of-map spot now put you on open ground.

**Changed**
- A character can no longer be deleted while it is still in the game world, or while the game world cannot be reached.
- The game now keeps its data on a MySQL database server instead of files next to the server.
- While the database server is unreachable, new logins are turned away but players already in the game keep playing.
- The ping shown in Settings is now your real connection latency instead of never reading below about 16 ms, and your actions are sent the moment you make them.
- Updates to game text and item data on the server reach players within about a minute, without the server pausing to check for them.
- All accounts, characters and items were reset by the database rebuild, reset again when the game's maps and spells were renumbered, and once more by the move to the new database server; the game world itself carried over unchanged.
- The red that marks something you cannot use or afford is now the same shade in item tooltips, the spell book and the shop.
- The world server starts up faster and saves the world's creatures several times faster, so saves interrupt the game less.

Summary: The game's databases were rebuilt on stricter rules, which resets every account and makes character deletion safer. (2026-09-16)
