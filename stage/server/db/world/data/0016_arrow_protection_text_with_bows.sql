-- release: 0.1.2-alpha
-- content sha256: 3ca449e585f10e2148196c40abc7633bf7d774f2c3fc7a40e08cb592f752a04c
-- content sha256 (name form): f933724a7317e03dbf1166bffac88955343002285df5663f915d31a704bdcdd7
-- (the world content after this file runs: extract_world_seed.py --hash / --hash-names of a fresh
-- baseline + every file up to this one)
-- HB-0375: bows now exist, so the two Arrow Protection descriptions stop saying they do not (they read "No bow
-- exists in this world yet, so it turns nothing aside"). Only the enUS text of the two keys changes; no row is
-- added or removed. The protection value is data (status_effect_damage_modifiers), so the text carries the
-- {arrow_protection_pct} token instead of a number. The client does not bind it yet (src/client/status_icon_bar.cpp:323),
-- so it shows raw until it does.
UPDATE `localization` SET `text` = 'A ward against loosed arrows, turning aside {arrow_protection_pct}% of what each one would do. It was never any answer to magic. Only one such ward holds at a time, and the one already worn wins.' WHERE `key` = 'spell.arrow_protection.description' AND `locale` = 'enUS';
UPDATE `localization` SET `text` = 'A ward against loosed arrows, turning aside {arrow_protection_pct}% of what each one would do. No other ward may be worn while it holds.' WHERE `key` = 'status_effect.arrow_protection.description' AND `locale` = 'enUS';
