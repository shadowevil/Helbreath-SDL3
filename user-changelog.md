## Database tooling branch opened, the game databases rebuilt on stricter rules, and the project reorganized under new coding standards

**Fixed**
- Deleting a character no longer leaves its shop buy-back list behind for a character made afterwards.
- Logging in and reaching the character list are no longer held up while someone else deletes a character, or while the game world is unreachable.
- The character list no longer stays empty when the game's content is set up from scratch.

**Changed**
- A character can no longer be deleted while it is still in the game world, or while the game world cannot be reached.
- All accounts, characters and items were reset by the database rebuild, and reset again when the game's maps and spells were renumbered for the move to a new database server.
- The red that marks something you cannot use or afford is now the same shade in item tooltips, the spell book and the shop.

Summary: The game's databases were rebuilt on stricter rules, which resets every account and makes character deletion safer. (2026-09-16)
