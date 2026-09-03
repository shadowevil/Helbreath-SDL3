-- release: 0.0.1-alpha
-- world.db schema v30: seed the map display names into the unified localization table (key
-- 'map.<internal_name>.name'). Map display names are SERVER-authored content (the map registry lives in
-- world.db), so they belong here, not in the client's lang.json - the wire already carries the raw internal
-- map name (world_enter_response.map_name / world_warp.map_name) and the client shows it raw until the cache
-- delivers these. Names follow the Helbreath wiki (helbreath.net/wiki/Maps, whose map images are keyed by the
-- internal name) for the adventure maps, and standard descriptive names for the town buildings/zones the wiki
-- does not list. 'default' (the factionless-Traveler starting map) is named "Traveler Zone".
--
-- A handful marked UNCERTAIN are best-guesses (the wiki lists a display name but the internal-name link is
-- ambiguous, or the map is not on the wiki); these are trivial to re-tune here since they are just strings.
INSERT INTO localization (key, locale, text, date_updated) VALUES
	-- the starting / fallback map (where a factionless Traveler begins)
	('map.default.name',    'enUS', 'Traveler Zone',     strftime('%s', 'now') * 1000),
	-- Aresden town + surrounds
	('map.aresden.name',    'enUS', 'Aresden',            strftime('%s', 'now') * 1000),
	('map.arefarm.name',    'enUS', 'Aresden Farm',       strftime('%s', 'now') * 1000),
	('map.aresdend1.name',  'enUS', 'Aresden Dungeon',    strftime('%s', 'now') * 1000),
	('map.areuni.name',     'enUS', 'Aresden University', strftime('%s', 'now') * 1000),
	('map.arejail.name',    'enUS', 'Aresden Jail',       strftime('%s', 'now') * 1000),
	('map.arewrhus.name',   'enUS', 'Aresden Warehouse',  strftime('%s', 'now') * 1000),
	('map.arebrk11.name',   'enUS', 'Aresden Barracks',   strftime('%s', 'now') * 1000),
	('map.arebrk12.name',   'enUS', 'Aresden Barracks',   strftime('%s', 'now') * 1000),
	('map.arebrk21.name',   'enUS', 'Aresden Barracks',   strftime('%s', 'now') * 1000),
	('map.arebrk22.name',   'enUS', 'Aresden Barracks',   strftime('%s', 'now') * 1000),
	-- Elvine town + surrounds
	('map.elvine.name',     'enUS', 'Elvine',             strftime('%s', 'now') * 1000),
	('map.elvfarm.name',    'enUS', 'Elvine Farm',        strftime('%s', 'now') * 1000),
	('map.elvined1.name',   'enUS', 'Elvine Dungeon',     strftime('%s', 'now') * 1000),
	('map.elvuni.name',     'enUS', 'Elvine University',  strftime('%s', 'now') * 1000),
	('map.elvjail.name',    'enUS', 'Elvine Jail',        strftime('%s', 'now') * 1000),
	('map.elvwrhus.name',   'enUS', 'Elvine Warehouse',   strftime('%s', 'now') * 1000),
	('map.elvbrk11.name',   'enUS', 'Elvine Barracks',    strftime('%s', 'now') * 1000),
	('map.elvbrk12.name',   'enUS', 'Elvine Barracks',    strftime('%s', 'now') * 1000),
	('map.elvbrk21.name',   'enUS', 'Elvine Barracks',    strftime('%s', 'now') * 1000),
	('map.elvbrk22.name',   'enUS', 'Elvine Barracks',    strftime('%s', 'now') * 1000),
	-- World / adventure maps (wiki names)
	('map.2ndmiddle.name',  'enUS', 'Promise Land',       strftime('%s', 'now') * 1000),
	('map.middleland.name', 'enUS', 'Middleland',         strftime('%s', 'now') * 1000),
	('map.middled1n.name',  'enUS', 'Middleland Dungeon', strftime('%s', 'now') * 1000), -- UNCERTAIN
	('map.middled1x.name',  'enUS', 'Middleland Mine',    strftime('%s', 'now') * 1000), -- UNCERTAIN (wiki MLM)
	('map.dglv2.name',      'enUS', 'Dungeon L2',         strftime('%s', 'now') * 1000),
	('map.dglv3.name',      'enUS', 'Dungeon L3',         strftime('%s', 'now') * 1000),
	('map.dglv4.name',      'enUS', 'Dungeon L4',         strftime('%s', 'now') * 1000),
	('map.toh1.name',       'enUS', 'Tower of Hell L1',   strftime('%s', 'now') * 1000),
	('map.toh2.name',       'enUS', 'Tower of Hell L2',   strftime('%s', 'now') * 1000),
	('map.toh3.name',       'enUS', 'Tower of Hell L3',   strftime('%s', 'now') * 1000),
	('map.icebound.name',   'enUS', 'Icebound',           strftime('%s', 'now') * 1000),
	('map.druncncity.name', 'enUS', 'Drucnian City',      strftime('%s', 'now') * 1000),
	('map.inferniaa.name',  'enUS', 'Infernia A',         strftime('%s', 'now') * 1000),
	('map.inferniab.name',  'enUS', 'Infernia B',         strftime('%s', 'now') * 1000),
	('map.maze.name',       'enUS', 'Maze',               strftime('%s', 'now') * 1000),
	('map.procella.name',   'enUS', 'Procella',           strftime('%s', 'now') * 1000),
	('map.abaddon.name',    'enUS', 'Abaddon',            strftime('%s', 'now') * 1000),
	('map.bisle.name',      'enUS', 'Bloody Ice',         strftime('%s', 'now') * 1000), -- UNCERTAIN
	('map.btfield.name',    'enUS', 'Battlefield',        strftime('%s', 'now') * 1000), -- UNCERTAIN
	('map.godh.name',       'enUS', 'Gates of Hell',      strftime('%s', 'now') * 1000), -- UNCERTAIN
	('map.hrampart.name',   'enUS', 'Rampart',            strftime('%s', 'now') * 1000), -- UNCERTAIN
	('map.resurr1.name',    'enUS', 'Resurrection 1',     strftime('%s', 'now') * 1000), -- UNCERTAIN
	('map.resurr2.name',    'enUS', 'Resurrection 2',     strftime('%s', 'now') * 1000), -- UNCERTAIN
	-- Hunting zones + PvP arenas
	('map.huntzone1.name',  'enUS', 'Hunting Zone 1',     strftime('%s', 'now') * 1000),
	('map.huntzone2.name',  'enUS', 'Hunting Zone 2',     strftime('%s', 'now') * 1000),
	('map.huntzone3.name',  'enUS', 'Hunting Zone 3',     strftime('%s', 'now') * 1000),
	('map.huntzone4.name',  'enUS', 'Hunting Zone 4',     strftime('%s', 'now') * 1000),
	('map.fightzone1.name', 'enUS', 'Arena 1',            strftime('%s', 'now') * 1000), -- UNCERTAIN (Arena vs Fight Zone)
	('map.fightzone2.name', 'enUS', 'Arena 2',            strftime('%s', 'now') * 1000),
	('map.fightzone3.name', 'enUS', 'Arena 3',            strftime('%s', 'now') * 1000),
	('map.fightzone4.name', 'enUS', 'Arena 4',            strftime('%s', 'now') * 1000),
	('map.fightzone5.name', 'enUS', 'Arena 5',            strftime('%s', 'now') * 1000),
	('map.fightzone6.name', 'enUS', 'Arena 6',            strftime('%s', 'now') * 1000),
	('map.fightzone7.name', 'enUS', 'Arena 7',            strftime('%s', 'now') * 1000),
	('map.fightzone8.name', 'enUS', 'Arena 8',            strftime('%s', 'now') * 1000),
	('map.fightzone9.name', 'enUS', 'Arena 9',            strftime('%s', 'now') * 1000),
	-- shared town buildings (Aresden + Elvine each have a copy; _1/_2 + floor variants share a name)
	('map.bsmith_1.name',   'enUS', 'Blacksmith',         strftime('%s', 'now') * 1000),
	('map.bsmith_1f.name',  'enUS', 'Blacksmith',         strftime('%s', 'now') * 1000),
	('map.bsmith_2.name',   'enUS', 'Blacksmith',         strftime('%s', 'now') * 1000),
	('map.bsmith_2f.name',  'enUS', 'Blacksmith',         strftime('%s', 'now') * 1000),
	('map.cath_1.name',     'enUS', 'Cathedral',          strftime('%s', 'now') * 1000),
	('map.cath_2.name',     'enUS', 'Cathedral',          strftime('%s', 'now') * 1000),
	('map.cityhall_1.name', 'enUS', 'City Hall',          strftime('%s', 'now') * 1000),
	('map.cityhall_2.name', 'enUS', 'City Hall',          strftime('%s', 'now') * 1000),
	('map.cmdhall_1.name',  'enUS', 'Command Hall',       strftime('%s', 'now') * 1000),
	('map.cmdhall_2.name',  'enUS', 'Command Hall',       strftime('%s', 'now') * 1000),
	('map.gldhall_1.name',  'enUS', 'Guild Hall',         strftime('%s', 'now') * 1000),
	('map.gldhall_2.name',  'enUS', 'Guild Hall',         strftime('%s', 'now') * 1000),
	('map.gshop_1.name',    'enUS', 'General Shop',       strftime('%s', 'now') * 1000),
	('map.gshop_1f.name',   'enUS', 'General Shop',       strftime('%s', 'now') * 1000),
	('map.gshop_2.name',    'enUS', 'General Shop',       strftime('%s', 'now') * 1000),
	('map.gshop_2f.name',   'enUS', 'General Shop',       strftime('%s', 'now') * 1000),
	('map.wrhus_1.name',    'enUS', 'Warehouse',          strftime('%s', 'now') * 1000),
	('map.wrhus_1f.name',   'enUS', 'Warehouse',          strftime('%s', 'now') * 1000),
	('map.wrhus_2.name',    'enUS', 'Warehouse',          strftime('%s', 'now') * 1000),
	('map.wrhus_2f.name',   'enUS', 'Warehouse',          strftime('%s', 'now') * 1000),
	('map.wzdtwr_1.name',   'enUS', 'Wizard Tower',       strftime('%s', 'now') * 1000),
	('map.wzdtwr_2.name',   'enUS', 'Wizard Tower',       strftime('%s', 'now') * 1000);
