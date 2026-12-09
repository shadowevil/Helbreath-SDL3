-- release: 0.4.5-alpha
-- content sha256: 56ff15632eb957924c4a953eb772f585c092d2143e89610c2b521e27822f52ad
-- HB-0910: the chat parser accepts --on / --off / --true / --false only for a sole boolean named state or force, so
--   help text that sends a GM to --on for any other command is wrong. Measured 2026-12-08 over every world data
--   migration (newest text per key): only chatcmd.creature_spawn.param.modifiers.desc did; the gm, god and teleport
--   texts belong to a boolean named state and stay. The text now names the command's own flag, --modifiers.
-- Guarded on the old text, so a row someone has since edited is left alone.

UPDATE `localization` SET `text` = '--modifiers lets each roll a modifier; off by default.' WHERE `key` = 'chatcmd.creature_spawn.param.modifiers.desc' AND `locale` = 'enUS' AND `text` = '--modifiers (or --on) lets each roll a modifier; off by default.';
