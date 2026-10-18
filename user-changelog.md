## Adopt Schemata rc.23: one-call startup, bounded chat purge, batched social-list reads

**Fixed**
- Chat messages older than seven days are now cleaned up automatically, a little at a time, so the server never stalls doing it.

**Changed**
- Friend and ignore lists load faster when you enter the world.

Summary: The database library was upgraded, which lets the server clean up old chat and load social lists more efficiently. (2026-10-18)
