-- release: 0.4.5-alpha
-- phase: after_columns
-- HB-0840 (user, 2026-11-03: option A plus R50): item_effects gains proc_chance DECIMAL(5,4) NOT NULL DEFAULT 1.0000 and two
-- CHECKs naming it, (proc_chance BETWEEN 0 AND 1) and ck_item_effects_proc_chance_on_attack (proc_chance = 1 OR
-- trigger_type = 5). Schemata cannot put a CHECK to the rows at a DECIMAL default (differ.cpp arriving_value reads only
-- integer and boolean literals), so on a table with rows it refuses both as destructive; MySQL itself accepts them and every
-- row keeps them (measured 2026-11-03: schemata_reports/2026-11-03-decimal-default-arriving-check.md). This file is the
-- shipped staged add, SCH-0044: while an after_columns migration is pending, migrate_and_ensure holds the two CHECKs back,
-- adds the column, runs this pass, then adds them under its normal row probe. Every existing row already takes the
-- column's default, so the pass is guarded on a state that cannot exist under NOT NULL DEFAULT 1.0000 (as 0119 guards on
-- a pre-migration state): it never matches, and never rewrites an authored chance such as 0190's Poisonous 0.1300, in
-- whatever order 0190 and this file land. Requirement R50 asks Schemata to read a DECIMAL literal default, after which
-- no such file is needed.

UPDATE `item_effects` SET `proc_chance` = 1.0000
WHERE `proc_chance` IS NULL;
