-- release: 0.3.0-alpha
-- phase: before_schema
-- HB-0538 (user ruling): buy-back is per shop. The schema pass adds buyback_history.shop_id NOT NULL with no default
-- (X15 -> world shops), which no existing row can satisfy, so the existing buy-backs are dropped first. A fresh schema
-- has no table yet and records this without running it.
DELETE FROM `buyback_history`;
