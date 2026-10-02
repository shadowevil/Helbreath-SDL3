## Server settings can be changed while the world is running, and wounded creatures heal when left alone

**Fixed**
- A typing mistake in the server settings file no longer makes the world quietly run on default settings; the server now refuses the file and says where the mistake is.

**Added**
- Most server settings can now be changed while the world is running, and take effect a few seconds after the file is saved.
- The settings file now explains every setting beside it, including whether a change applies at once or needs a restart.
- Creature damage, health and respawn speed can each be scaled for the whole world with one number.
- Wounded creatures that are left alone now slowly heal back to full health.
- More of the world's rules can be tuned, such as creature attack pacing, chat limits, equipment wear and how much health a revived character returns with.

**Changed**
- Lowering the stat or level limits below what an existing character already has is refused rather than applied.

Summary: Server settings are now documented, checked and reloadable without a restart, and creatures heal when left alone. (2026-10-01)
