# Grant a spell to a dev character, and raise the stats needed to actually cast it.
#
# Why this is a script and not a migration seed (the SQL agent's reasoning, worth keeping):
# a migration applies ONCE, so an INSERT ... WHERE name = 'Botfighter' matches nothing on a fresh
# player.db and silently grants nothing; hardcoding a character id is worse, because the FK then
# fails on a fresh db and the SERVER REFUSES TO BOOT. player.db has also never carried seed data in
# twelve migrations - it is what players own, not content.
#
# Granting the row alone is NOT enough. Castability is DERIVED (spells.md 4.17):
#     castable = learned AND character.int >= spell.required_int
# so a character with INT 10 and a 195-INT spell is refused at cast gate 4 no matter what is in
# their book. This script therefore does both, and says so.
#
# Run it against the live player.db with the servers STOPPED - they hold it open, and a live
# session rewrites cur_mp/cur_hp from its own memory at every world save, silently undoing a write.

# The default is the kitted test character; re-running player_test_kit_fixture.sql resets its spells.
param(
	[string]$Character = 'Wave2Test',
	[string]$Account   = 'wave2test',
	[string]$Spell     = 'blizzard',
	[switch]$RaiseInt,             # also raise INT to the spell's requirement
	[switch]$FillMana,             # also top cur_mp up so the mana gate does not block a test
	[string]$PlayerDb  = 'bin/server/data/player.db',
	[string]$WorldDb   = 'bin/server/data/world.db'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $PSScriptRoot))
Push-Location $repo
try {
	foreach ($db in @($PlayerDb, $WorldDb)) {
		if (-not (Test-Path $db)) { throw "database not found: $db (run the servers once so migrations apply)" }
	}

	$py = @"
import sqlite3, sys
player, world, character, account, spell, raise_int, fill_mana = sys.argv[1:8]
raise_int = raise_int == 'True'
fill_mana = fill_mana == 'True'

w = sqlite3.connect(world)
row = w.execute('SELECT id, required_int, mana_cost FROM spells WHERE spell_name = ?', (spell,)).fetchone()
if row is None:
    sys.exit("no such spell in world.db: '%s' (has migration 0055 applied?)" % spell)
spell_id, required_int, mana = row

p = sqlite3.connect(player)
who = p.execute(
    'SELECT c.id, c.account_id, c.intelligence, c.magic, c.cur_mp FROM characters c '
    'JOIN accounts a ON a.id = c.account_id WHERE c.name = ? AND a.name = ?',
    (character, account)).fetchone()
if who is None:
    sys.exit("no such character: %s on account %s" % (character, account))
cid, aid, intel, mag, mp = who

p.execute('INSERT OR IGNORE INTO character_spells (account_id, character_id, internal_spell_name) '
          'VALUES (?, ?, ?)', (aid, cid, spell))
granted = p.total_changes > 0

note = ''
if raise_int and intel < required_int:
    p.execute('UPDATE characters SET intelligence = ? WHERE id = ?', (required_int, cid))
    note = ' INT %d -> %d.' % (intel, required_int)
    intel = required_int
if fill_mana and mp < mana:
    # cur_mp regenerates at 1-3 MP per 15-25s with MAG/SPI at the base floor - about 19 minutes to
    # reach Blizzard's 170. That is a test waiting on a clock, not a test of anything.
    p.execute('UPDATE characters SET cur_mp = ? WHERE id = ?', (mana * 2, cid))
    note += ' mana %d -> %d.' % (mp, mana * 2)
    mp = mana * 2
p.commit()

castable = intel >= required_int
print('%s (character %d, account %d): %s %s.%s' % (
    character, cid, aid, spell, 'granted' if granted else 'already known', note))
print('  spell %d needs INT %d, mana %d; character has INT %d, MAG %d, mp %s' % (
    spell_id, required_int, mana, intel, mag, mp))
print('  castable: %s%s' % (castable, '' if castable else '  <-- gate 4 will refuse (int_too_low)'))
if mp < mana:
    print('  NOTE mana %s < cost %d - gate 5 will refuse (not_enough_mana). Re-run with -FillMana.' % (mp, mana))
"@

	$temp = Join-Path $env:TEMP ("dev_grant_spell_{0}.py" -f [guid]::NewGuid().ToString('N'))
	Set-Content -LiteralPath $temp -Value $py -Encoding utf8
	try {
		python $temp $PlayerDb $WorldDb $Character $Account $Spell $RaiseInt.IsPresent $FillMana.IsPresent
		if ($LASTEXITCODE -ne 0) { throw "grant failed (exit $LASTEXITCODE)" }
	}
	finally { Remove-Item -LiteralPath $temp -Force -ErrorAction SilentlyContinue }
}
finally { Pop-Location }
