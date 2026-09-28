# db_nudge_reset.ps1 - RETIRED. Refuses to run; kept for the rationale below.
#
# This script re-armed the re-runnable anchor-move migration (world.db 0054) by winding the
# database back one version. It no longer works, and running its old body would now do REAL
# DAMAGE rather than nothing - see "Why it refuses" below.
#
# ---------------------------------------------------------------------------------------------
# WHY 0054 EXISTED (the reason this file is kept rather than deleted)
#
# 0054 was the ONE deliberate exception to the append-only migration rule: it held a block of
# absolute target tiles that was edited in place while building anchors were moved onto their
# front edges for depth sorting, and it was re-applied by winding the database back one version.
# See its header for the full rationale, and 0053 for how such a file ends - replaced by an
# ordinary append-only migration holding the settled positions.
#
# Two statements were needed, and doing only the first was the trap this script existed to remove:
#   PRAGMA user_version = 53;                          -- makes 0054 pending again
#   DELETE FROM schema_migrations WHERE version = 54;  -- version is a PRIMARY KEY, and the history
#                                                      -- insert ran INSIDE the migration's
#                                                      -- transaction, so without this the re-run
#                                                      -- failed on a duplicate key and rolled back,
#                                                      -- reading as "migration 54 failed" rather
#                                                      -- than "you forgot a step".
#
# THE PIVOT WAS THE OTHER HALF. An anchor move is only half the change: the matching frame pivotY
# in stage/client/data/tiles.hba must move 32 px per tile in the same direction, or the building
# shifts on screen instead of only changing its sort key. That half is unchanged and still applies
# to however an anchor move is authored today.
#
# ---------------------------------------------------------------------------------------------
# WHY IT REFUSES
#
# Schema is code-first now: it is built and morphed by ensure_schema() from the C++ models, and
# the 139 legacy .sql migrations are frozen history that is never replayed. So:
#
#   1. Winding user_version back re-arms NOTHING. No runner reads it looking for pending .sql
#      migrations any more, so the old body's happy path was a false pass - it would report
#      "re-armed" and have changed nothing that any code reads.
#   2. Worse, it would CORRUPT preserved state. schema_migrations is now a historical record plus
#      a frozen baseline row, deliberately kept intact; deleting the version 54 row edits that
#      history, and on a database built by the code-first path, rewriting user_version overwrites
#      the baseline stamp.
#
# HOW TO MOVE A BUILDING ANCHOR NOW: author a NEW data migration under the data-migrations
# directory holding the settled positions, exactly like any other content change. There is no
# re-runnable migration and no version to wind back - which is also why the two-statement trap
# above cannot happen any more.

param(
	[switch]$WhatIf
)

Write-Output "db_nudge_reset.ps1 is RETIRED and has changed nothing."
Write-Output ""
Write-Output "It re-armed world.db migration 0054 by winding user_version back. Schema is code-first"
Write-Output "now (ensure_schema builds it from the C++ models) and the legacy .sql files are frozen"
Write-Output "history that never replays, so:"
Write-Output "  - winding user_version back re-arms nothing; the old success message was a false pass"
Write-Output "  - deleting the version 54 row would edit preserved history, and rewriting user_version"
Write-Output "    would overwrite the code-first baseline stamp"
Write-Output ""
Write-Output "To move a building anchor: author a NEW data migration with the settled positions, and"
Write-Output "move the matching frame pivotY in stage/client/data/tiles.hba by 32 px per tile."
Write-Output ""
Write-Output "Read the header of this file for the full rationale."

if ($WhatIf) {
	Write-Output "(-WhatIf changes nothing either way; this script no longer writes to any database.)"
}

exit 1
