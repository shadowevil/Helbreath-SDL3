-- release: 0.2.0-alpha
-- content sha256: e3c37e0dffe7f7fb2ebff55d11f59cec26b53755b8db96db1f6c7efff1bfcc5f
-- content sha256 (name form): db12328a266104058bf84cca0119efadd4f7f4bf24fa795e0eadb0f81b25cd27
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0450: the Small Health Potion (item 3) moves from its own art (display_id 33) to the masked small potion art the
-- Small Mana and Stamina Potions use (371, 0037), tinted potion red (appearance_colors usage 6 id 3, as the Big Health
-- Potion) - user, 2026-10-11, once the tint was tested.
UPDATE `items` SET `display_id` = 371, `color_id` = 3 WHERE `id` = 3;
