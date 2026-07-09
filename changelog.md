## Under-the-hood code cleanup

**Changed**
- Internal simplification pass across the client and server: removed dead code (unused legacy asset-loading paths left over from the archive migration, and a superseded inventory panel), folded repeated logic into shared helpers, and cached some per-frame work. No gameplay, visuals, sound, or behavior change - the game looks and plays exactly as before.

Summary: A maintenance pass that de-duplicates and tidies the codebase with zero change to how the game looks, sounds, or plays. (2026-07-09)
