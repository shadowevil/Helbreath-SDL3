-- release: 0.4.0-alpha
-- content sha256: 1e5986dd5c85384e34e8c668e7b8cad3327c275bab4f7ed2044113c486f03d4d
-- content sha256 (name form): 8cf6e83df93b7b9c308a7ada517f8c712002bd65dd946e4ebe76ef30caf26a32
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0732: states the content hash 0137 could not. 0137 changed the data; this file changes none: the one statement
-- restates the /setlevel command's role level at the value 0137 already gave it (50), so a run changes nothing and a
-- second one changes nothing.
UPDATE `chat_commands` SET `role_level` = 50 WHERE `id` = 12 AND `invoker` = 'setlevel';
