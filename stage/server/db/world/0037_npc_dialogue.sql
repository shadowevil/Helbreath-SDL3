-- release: 0.0.1-alpha
-- world.db schema v37: NPC dialogue (interactable NPCs, their offerings, rollable greetings, talk tree).
-- Structure only, locale-free. NO raw display text here: greeting/node bodies + choice labels are
-- authored as `localization` rows and delivered through the content cache, like item/creature names.

ALTER TABLE creatures ADD COLUMN interactable INTEGER NOT NULL DEFAULT 0;  -- 1 = clickable NPC

-- the NPC's top-level buttons (tall: one row per capability; new kinds = new rows, no schema change)
CREATE TABLE npc_offerings (
	id          INTEGER PRIMARY KEY,
	creature_id INTEGER NOT NULL REFERENCES creatures(id) ON DELETE CASCADE,
	kind        INTEGER NOT NULL,             -- offering_kind: 1 talk, 2 shop, 3 quest, 4 repair
	ref_id      INTEGER,                      -- id into that kind's data (talk -> npc_talk_nodes.id); NULL if none
	sort_order  INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_npc_offerings_creature ON npc_offerings(creature_id);

-- rollable openers (tall: 3+ per NPC; the server picks one on open)
CREATE TABLE npc_greetings (
	id            INTEGER PRIMARY KEY,
	creature_id   INTEGER NOT NULL REFERENCES creatures(id) ON DELETE CASCADE,
	internal_name TEXT NOT NULL UNIQUE        -- localization 'dialogue.<internal_name>.body'
);
CREATE INDEX idx_npc_greetings_creature ON npc_greetings(creature_id);

-- conversation nodes (free-floating graph; an offering's ref_id names the entry node)
CREATE TABLE npc_talk_nodes (
	id            INTEGER PRIMARY KEY,
	internal_name TEXT NOT NULL UNIQUE        -- localization 'dialogue.<internal_name>.body'
);

-- buttons inside a node; chain to the next node
CREATE TABLE npc_talk_choices (
	id            INTEGER PRIMARY KEY,
	node_id       INTEGER NOT NULL REFERENCES npc_talk_nodes(id) ON DELETE CASCADE,
	internal_name TEXT NOT NULL UNIQUE,       -- localization 'dialogue.<internal_name>.label'
	action        INTEGER NOT NULL DEFAULT 0, -- talk_action: 0 branch, 1 close
	next_node_id  INTEGER REFERENCES npc_talk_nodes(id) ON DELETE SET NULL,  -- action=branch target
	sort_order    INTEGER NOT NULL DEFAULT 0
);
CREATE INDEX idx_npc_talk_choices_node ON npc_talk_choices(node_id);
CREATE INDEX idx_npc_talk_choices_next ON npc_talk_choices(next_node_id);  -- reverse lookup (authoring/validation)
