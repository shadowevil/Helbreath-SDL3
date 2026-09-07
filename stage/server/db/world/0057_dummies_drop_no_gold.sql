-- release: 0.1.0-alpha
-- world.db schema v57: no dummy drops gold. Sets gold_min = gold_max = 0 on all three practice targets -
-- the passive Dummy (id 7), the Attack-Dummy (id 8) and the Training Dummy (id 101).
--
-- WHY. User decision, 2026-09-06: "all dummies should never give gold." The dummies are a practice ladder,
-- not an economy: they exist so a player can learn to swing and so a spell can be measured against something
-- that stands still. Anything that pays currency for hitting it is a farm, and the cheapest, safest, most
-- repeatable target in the world is exactly the one that must never be the best way to earn.
--
-- WHAT WAS THERE. Ids 7 and 8 both carried gold 1-1, which is the 1999 import's placeholder rather than an
-- authored reward - the same 1-1 the shop and quest keepers still carry (crops, mcgaffin, the guards). Id
-- 101 was authored at 0-0 by 0056 and is already correct; it is restated here anyway so this file asserts
-- the rule for ALL THREE dummies. A reader should not have to go and check whether the training dummy was
-- considered - the answer is in the statement.
--
-- THIS CHANGES NO LIVE BEHAVIOUR TODAY, and that is expected. Gold is authored on creatures but never
-- granted: there is no inventory or currency system yet, so a kill pays experience only
-- (world_runtime.cpp:3274-3276 says so in as many words, and gold_max is read into the template and never
-- read again). This migration fixes the DATA so the rule is already true on the day gold granting arrives,
-- rather than being remembered then.
--
-- EXPERIENCE IS DELIBERATELY UNTOUCHED. The same decision covers experience - Dummy less, Attack-Dummy a bit
-- more, Training Dummy nothing - and the current rows already satisfy the ordering on average (id 7 is
-- 8-22, id 8 is 15-22, both over hp 20-90 / defense 5-5, so both bands are entered uniformly: mean 15 vs
-- 18.5). What they do NOT satisfy is the top of the band, where the two meet at 22. That is a design choice
-- with a number in it, so it went to the user rather than being picked here; if it changes it changes in its
-- own migration. Nothing in this file touches experience_min or experience_max.
--
-- RE-RUNNABLE, deliberately and by construction. This is a plain UPDATE to a literal constant, so it is
-- idempotent: the second run writes the same zeros the first run did and the third run changes nothing at
-- all. It converges rather than merely tolerating a re-run - the same property 0056's upsert was written for
-- and for the same reason, since the live dev world.db is hand-tuned and must end up agreeing with a fresh
-- one. It also does not care whether 0056 has been applied yet: matching id 101 against an absent row is a
-- no-op, and 0056 seeds it at 0-0 regardless.
--
-- Matched on internal_name rather than id so the statement says what it means without a lookup, and so a
-- database whose ids drifted still gets the rule.

UPDATE creatures
SET gold_min = 0,
    gold_max = 0
WHERE internal_name IN ('dummy', 'attack_dummy', 'training_dummy');
