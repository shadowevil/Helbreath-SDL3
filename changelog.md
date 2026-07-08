## A new archive format and workbench for packing the game's assets

**Added**
- A new asset archive format that bundles the game's art, data, sound, and fonts into a handful of compressed files that update quickly and load fast.
- A visual workbench tool to manage those archives: browse the contents, view and adjust sprite frames, read and edit data files, preview fonts, play back sound with play/pause/stop and a seek bar, and extract images to PNG or WebP.
- A one-step converter that packs the whole client asset set into the new format.
- A combined Visual Studio solution that opens the archive format's C++ and C# projects together in one place.
- Oversized archives now split into part files so no single file passes a size cap (99 MB by default); every part is required to open the set, and a missing or damaged part is reported instead of loading bad data.

**Changed**
- The game client now loads all of its art, text, and data from the new archive set instead of the old loose files: character sprites, monsters, tiles, maps' minimaps, item icons, town-keeper portraits, the paper-doll, the calligraphic title font, the on-screen text fonts, the creature name table, seasonal ground re-skins, all sound effects and music, and every data file (language, items, lighting, map settings). Every shipped asset now comes from the archives. The screens look pixel-identical to before and audio plays the same.
- Housekeeping only, no gameplay change: retired the old asset-baking tools now that the archive format is in use, moved the archive format and its workbench out into their own standalone projects, and reorganized the top-level folders (source, staged assets, runtime, docs) into a cleaner layout. The game builds, looks, and plays exactly the same.

**Docs**
- Added design, format, conversion, and client-migration notes covering the new archive format and the plan to load it in the game.
- Added a browsable HTML spec sheet for the archive format, with an annotated byte-layout map and a file-structure diagram.

Summary: Groundwork for a modern asset pipeline - a new compressed archive format, a visual workbench to manage it, and a one-step converter for the game's assets, plus the written plan for loading them in the client. The client now reads its art and data straight from the new archives. (2026-07-08)
