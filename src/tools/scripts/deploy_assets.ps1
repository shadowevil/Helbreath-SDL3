# deploy_assets.ps1 - idempotent per-side asset deploy into a run / staging directory.
#
# Client and server are 100% separate: each run dir receives ONLY its own side's assets plus
# its OWN copy of the shared maps (the .map tile files). Server-owned data (db migrations) and
# pipeline/analysis data (the *.mapobj.json/*.maptele.json sidecars and the registries, which
# live under working/reference/analysis/map_data and are NOT under stage/) never reach a deploy, and the
# client never receives the server's db. This is the single source of truth for "what a run
# folder contains", used by the MSBuild deploy targets and by the test/verify scripts.
#
#   deploy_assets.ps1 -Side client -Dest <dir>   # fonts, sprites, music, sounds, data/
#                                                 #   + a maps/ copy (.map only)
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
$stage = Join-Path $repoRoot 'stage'
$sharedMaps = Join-Path $stage 'shared\maps'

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
	# Regenerate the end-user licence notices from the vendored licences BEFORE copying, so a changed
	# or removed dependency reaches the run folder in the same deploy. The generator writes only when
	# the composed document actually differs, so an unchanged file keeps its timestamp and the robocopy
	# below skips it. A failure here is NOT fatal to the deploy - the existing notices stay in place and
	# the warning is surfaced - because a broken licence generator should not block running the game.
	$notices = Join-Path $repoRoot 'src\tools\scripts\gen_third_party_notices.py'
	if (Test-Path $notices)
	{
		& python $notices
		if ($LASTEXITCODE -ne 0)
		{
			Write-Warning "third-party notices generation failed ($LASTEXITCODE); deploying the existing file"
		}
		$global:LASTEXITCODE = 0
	}

	# Client-private assets: the .hba archive set (data/*.hba) plus the licences the notices generator
	# just produced - the client reads everything else from the archives, so this is the hba-only tree.
	Robo (Join-Path $stage 'client') $destFull @('/E')
	# Self-heal: purge anything a pre-.hba deploy left behind. The loose sprite/font/sound/music
	# trees and the loose data/*.json all live inside the archives now; the client reads maps from
	# data/maps (below), not the old top-level maps/; and a leaked server db/ never belongs here.
	foreach ($stale in @('sprites', 'fonts', 'sounds', 'music', 'maps', 'db'))
	{
		$path = Join-Path $destFull $stale
		if (Test-Path $path) { Remove-Item $path -Recurse -Force }
	}
	Get-ChildItem (Join-Path $destFull 'data') -File -Filter '*.json' -ErrorAction SilentlyContinue |
		Remove-Item -Force -ErrorAction SilentlyContinue
}
else
{
	# Server-owned db migrations (player/world/...). Mirrored so dropped migrations are purged.
	Robo (Join-Path $stage 'server\db') (Join-Path $destFull 'db') @('/MIR')
}

# Both sides get their OWN copy of the shared maps - .map ONLY. Two guarantees:
#  - the *.map filter means the deploy can NEVER carry a sidecar/registry/any non-.map file out of
#    the shared source, even if pipeline data ever pollutes it;
#  - because a filtered /MIR only purges EXTRAS that match the filter (stale .map), it cannot remove
#    a non-.map file that previously leaked into <dest>/maps, so an explicit sweep does that. Together
#    the run's maps dir ends up holding exactly the source .map set and nothing else.
# The client reads maps from data/maps (alongside its data/*.hba); the server reads them from
# maps/ at its assets_dir root.
$destMaps = if ($Side -eq 'client') { Join-Path $destFull 'data\maps' } else { Join-Path $destFull 'maps' }
Robo $sharedMaps $destMaps @('*.map', '/MIR')
Get-ChildItem $destMaps -File -Recurse -ErrorAction SilentlyContinue |
	Where-Object { $_.Extension -ne '.map' } | Remove-Item -Force -ErrorAction SilentlyContinue

Write-Output "deployed $Side assets -> $destFull"
