# db_nudge_reset.ps1 - re-arm the re-runnable anchor-move migration (world.db 0054).
#
# 0054 is the ONE deliberate exception to the append-only migration rule: it holds a block of
# absolute target tiles that is edited in place while building anchors are moved onto their front
# edges for depth sorting, and it is re-applied by winding the database back one version. See its
# header for the full rationale, and 0053 for how such a file ends - replaced by an ordinary
# append-only migration holding the settled positions.
#
# Two statements are needed, and doing only the first is the trap this script exists to remove:
#   PRAGMA user_version = 53;                          -- makes 0054 pending again
#   DELETE FROM schema_migrations WHERE version = 54;  -- version is a PRIMARY KEY, and the history
#                                                      -- insert runs INSIDE the migration's
#                                                      -- transaction, so without this the re-run
#                                                      -- fails on a duplicate key and rolls back,
#                                                      -- reading as "migration 54 failed" rather
#                                                      -- than "you forgot a step".
#
# THE PIVOT IS THE OTHER HALF. An anchor move is only half the change: the matching frame pivotY in
# stage/client/data/tiles.hba must move 32 px per tile in the same direction, or the building shifts
# on screen instead of only changing its sort key. This script does not touch the archive - it only
# re-arms the database side.
#
# Usage:
#   db_nudge_reset.ps1              # re-arm, then restart the servers yourself
#   db_nudge_reset.ps1 -WhatIf      # report what it would do, change nothing
#
# The world server MUST be stopped: it holds world.db open, and rewriting user_version underneath a
# live server is how you get a half-applied world.

param(
	[switch]$WhatIf
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$db = Join-Path $repoRoot 'bin\server\data\world.db'
$nudgeVersion = 54
$resetTo = 53

# Refuse while a server is up - the whole point of the guard.
$running = @(Get-Process -Name worldserver, loginserver -ErrorAction Ignore)
if ($running.Count -gt 0) {
	$names = ($running | ForEach-Object { "$($_.ProcessName) ($($_.Id))" }) -join ', '
	throw "refusing: $names still running. Stop the dev servers first - rewriting user_version under a live server leaves a half-applied world."
}

if (-not (Test-Path $db)) { throw "world.db not found at $db" }

# The work is done through python's sqlite3 - it ships with the interpreter this project already
# requires, and avoids taking a dependency on a sqlite3.exe being on PATH.
$py = @"
import sqlite3, sys
db = r'$db'
c = sqlite3.connect(db)
before = c.execute('pragma user_version').fetchone()[0]
rows = c.execute('select count(*) from schema_migrations where version = $nudgeVersion').fetchone()[0]
print('world.db: user_version %d, history rows for $nudgeVersion : %d' % (before, rows))
if '$WhatIf' == 'True':
    print('WhatIf: would set user_version = $resetTo and delete the $nudgeVersion history row')
    sys.exit(0)
c.execute('pragma user_version = $resetTo')
c.execute('delete from schema_migrations where version = $nudgeVersion')
c.commit()
after = c.execute('pragma user_version').fetchone()[0]
left = c.execute('select count(*) from schema_migrations where version = $nudgeVersion').fetchone()[0]
c.close()
if after != $resetTo or left != 0:
    print('FAILED: user_version %d, history rows %d' % (after, left)); sys.exit(1)
print('re-armed: user_version %d -> %d, history row for $nudgeVersion cleared' % (before, after))
print('now start the dev servers; 0054 re-applies with whatever targets it currently holds.')
"@

$py | & python -
if ($LASTEXITCODE -ne 0) { throw "reset failed (exit $LASTEXITCODE)" }
