# gen_map_teleports_seed.ps1 - generate the world.db map_teleports seed migration
# (stage/server/db/world/0007_seed_map_teleports.sql) from the ORIGINAL per-map server config.
#
# The teleport LINKS live in working/reference/original/Files/MAPDATA/<map>.txt as lines:
#   teleport-loc = <sx> <sy> <DestMapName> <dx> <dy> <dir>
# i.e. a source tile (sx,sy) on this map -> a destination map at (dx,dy). dx/dy of -1 means "use the
# destination map's initial spawn point" (stored verbatim as -1; the server resolves it at warp time,
# the same sentinel spawns use). The .maptele.json sidecars only hold the source tile locations (no
# destinations), so the seed is generated from these .txt lines - the same files gen_map_seed.ps1
# parses for initial-point. The facing (dir) is dropped (the table has no direction column; the warp
# uses the entity default facing, like spawns).
#
#   gen_map_teleports_seed.ps1
#
# Re-run whenever the converted map set changes, then commit the regenerated .sql.

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$mapsDir  = Join-Path $repoRoot 'stage\shared\maps'
$cfgDir   = Join-Path $repoRoot 'original\Files\MAPDATA'
$outFile  = Join-Path $repoRoot 'stage\server\db\world\0007_seed_map_teleports.sql'

# Maps we actually have (a teleport whose dest map was not converted would warp nowhere).
$haveMap = @{}
Get-ChildItem $mapsDir -Filter *.map | ForEach-Object { $haveMap[$_.BaseName.ToLowerInvariant()] = $true }
$names = $haveMap.Keys | Sort-Object

# Index the original config files by lower-cased stem (their extensions/casing vary: .txt / .TXT).
$cfg = @{}
foreach ($f in Get-ChildItem $cfgDir -File) {
	if ($f.Extension -ieq '.txt') {
		$stem = $f.BaseName.ToLowerInvariant()
		if (-not $cfg.ContainsKey($stem)) { $cfg[$stem] = $f.FullName }
	}
}

function Sql-Escape([string]$s) { return $s.Replace("'", "''") }

$sb = [System.Text.StringBuilder]::new()
[void]$sb.AppendLine('-- world.db schema v7: seed map_teleports from the original per-map server config')
[void]$sb.AppendLine('-- (working/reference/original/Files/MAPDATA/<map>.txt "teleport-loc = sx sy DestMap dx dy dir"). dx/dy = -1')
[void]$sb.AppendLine('-- means "use the destination map''s initial spawn point" (resolved at warp time). Generated')
[void]$sb.AppendLine('-- by src/tools/scripts/gen_map_teleports_seed.ps1 - do not hand-edit.')
[void]$sb.AppendLine('')

$total = 0
$mapsWith = 0
$unknownDest = @{}
foreach ($name in $names) {
	if (-not $cfg.ContainsKey($name)) { continue }
	$links = @()
	foreach ($line in (Get-Content $cfg[$name])) {
		if ($line -match '(?i)^\s*teleport-loc\s*=\s*(\d+)\s+(\d+)\s+(\S+)\s+(-?\d+)\s+(-?\d+)') {
			$dest = $Matches[3].ToLowerInvariant()
			if (-not $haveMap.ContainsKey($dest)) { $unknownDest[$dest] = $true; continue }
			$links += [pscustomobject]@{
				sx = [int]$Matches[1]; sy = [int]$Matches[2]; dest = $dest
				dx = [int]$Matches[4]; dy = [int]$Matches[5]
			}
		}
	}
	if ($links.Count -eq 0) { continue }
	$mapsWith++
	[void]$sb.AppendLine("-- $name ($($links.Count) teleport(s))")
	$src = Sql-Escape $name
	foreach ($l in $links) {
		[void]$sb.AppendLine(("INSERT INTO map_teleports (source_map, source_x, source_y, dest_map, dest_x, dest_y) VALUES ('{0}', {1}, {2}, '{3}', {4}, {5});" -f $src, $l.sx, $l.sy, (Sql-Escape $l.dest), $l.dx, $l.dy))
		$total++
	}
	[void]$sb.AppendLine('')
}

[System.IO.File]::WriteAllText($outFile, $sb.ToString(), (New-Object System.Text.UTF8Encoding $false))

Write-Output ("maps with teleports: {0} / {1}" -f $mapsWith, $names.Count)
Write-Output ("teleport links emitted: {0}" -f $total)
if ($unknownDest.Count -gt 0) {
	Write-Output ("SKIPPED links to non-converted dest maps: {0}" -f (($unknownDest.Keys | Sort-Object) -join ', '))
}
Write-Output ("wrote {0}" -f $outFile)
