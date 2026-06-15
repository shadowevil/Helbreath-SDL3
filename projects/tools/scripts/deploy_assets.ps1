# deploy_assets.ps1 - idempotent per-side asset deploy into a run / staging directory.
#
# Client and server are 100% separate: each run dir receives ONLY its own side's assets plus
# its OWN copy of the shared maps (the .map tile files). Server-owned data (db migrations) and
# pipeline/analysis data (the *.mapobj.json/*.maptele.json sidecars and the registries, which
# live under docs/analysis/map_data and are NOT under assets/) never reach a deploy, and the
# client never receives the server's db. This is the single source of truth for "what a run
# folder contains", used by the MSBuild deploy targets and by the test/verify scripts.
#
#   deploy_assets.ps1 -Side client -Dest <dir>   # fonts, sprites, music, sounds, items.json,
#                                                 #   lang.json + a maps/ copy (.map only)
#   deploy_assets.ps1 -Side server -Dest <dir>   # db/ migrations + a maps/ copy (.map only)
#
# Incremental (robocopy skips unchanged) and self-healing: the maps copy is mirrored, so any
# stale sidecar that previously leaked into <dest>/maps is purged, and a client deploy removes
# a leaked db/ folder. Re-run any time; only differences are touched.

param(
	[Parameter(Mandatory)][ValidateSet('client', 'server')][string]$Side,
	[Parameter(Mandatory)][string]$Dest
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$assets = Join-Path $repoRoot 'assets'
$sharedMaps = Join-Path $assets 'shared\maps'

New-Item -ItemType Directory -Force $Dest | Out-Null
$destFull = (Resolve-Path $Dest).Path

# robocopy returns 0-7 on success (8+ = failure); reset $LASTEXITCODE so the caller's $? stays true.
function Robo([string]$src, [string]$dst, [string[]]$opts) {
	$quiet = @('/NFL', '/NDL', '/NJH', '/NJS', '/NP', '/R:1', '/W:1')
	& robocopy $src $dst @opts @quiet | Out-Null
	if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE): $src -> $dst" }
	$global:LASTEXITCODE = 0
}

if ($Side -eq 'client')
{
	# Client-private assets (incremental copy of the whole client tree).
	Robo (Join-Path $assets 'client') $destFull @('/E')
	# Purge any server db migrations that an older full-tree copy leaked into the client run.
	$leakedDb = Join-Path $destFull 'db'
	if (Test-Path $leakedDb) { Remove-Item $leakedDb -Recurse -Force }
}
else
{
	# Server-owned db migrations (player/world/...). Mirrored so dropped migrations are purged.
	Robo (Join-Path $assets 'server\db') (Join-Path $destFull 'db') @('/MIR')
}

# Both sides get their OWN copy of the shared maps - .map ONLY. Two guarantees:
#  - the *.map filter means the deploy can NEVER carry a sidecar/registry/any non-.map file out of
#    the shared source, even if pipeline data ever pollutes it;
#  - because a filtered /MIR only purges EXTRAS that match the filter (stale .map), it cannot remove
#    a non-.map file that previously leaked into <dest>/maps, so an explicit sweep does that. Together
#    the run's maps dir ends up holding exactly the source .map set and nothing else.
$destMaps = Join-Path $destFull 'maps'
Robo $sharedMaps $destMaps @('*.map', '/MIR')
Get-ChildItem $destMaps -File -Recurse -ErrorAction SilentlyContinue |
	Where-Object { $_.Extension -ne '.map' } | Remove-Item -Force -ErrorAction SilentlyContinue

Write-Output "deployed $Side assets -> $destFull"
