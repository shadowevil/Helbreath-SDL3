# package.ps1 - assembles the shippable offline demo in demo\published (HB-0568).
#
#   powershell -NoProfile -File demo\tools\package.ps1                      (Release: what ships)
#   powershell -NoProfile -File demo\tools\package.ps1 -Configuration Debug -AllowDebug   (a bridge test only)
#
# Every archive and content.hba is sealed with the demo's one key (demo\vault\demo.key), checked
# against the stamp beside that configuration's demo.exe, and that demo.exe is the one copied: exe and archives always
# match. A Debug package needs -AllowDebug, so one cannot land in published by accident.
#
# Needs: a built demo.exe and trim_archive.exe (demo\demo.slnx), a current snapshot (bake_snapshot.ps1), the dev
# client's archive set in bin\client\data and the dev world's config, maps and script settings in bin\server (all read
# only; bin\server\worldserver.local.json is the developer's and is never shipped). Writes under demo\published and its
# own stage (demo\build\vault_stage). Overwrites in place; the only deletes are the stage's previous files, each by its
# full literal path, so a file an earlier run staged never ships. Reports the package size.
# PowerShell 5.1: no && / ||, no ternary.

param(
	[ValidateSet('Release', 'Debug')][string]$Configuration = 'Release',
	[switch]$AllowDebug
)

$ErrorActionPreference = 'Stop'
if ($Configuration -eq 'Debug' -and -not $AllowDebug) {
	throw 'a Debug package is for bridge tests only: pass -AllowDebug, and repackage Release before shipping'
}
$demo_root = Split-Path -Parent $PSScriptRoot
$repo_root = Split-Path -Parent $demo_root
$build_dir = Join-Path $demo_root ("build\bin\x64\" + $Configuration.ToLower())
$out = Join-Path $demo_root 'published'
$client_data = Join-Path $repo_root 'bin\client\data'
$server_bin = Join-Path $repo_root 'bin\server'
$content = Join-Path $demo_root 'content'

# the demo's one map (HB-0568: the beginner map only); its minimap is the only one kept
$map_name = 'default'

foreach ($dir in @($out, (Join-Path $out 'data'))) {
	New-Item -ItemType Directory -Force -Path $dir | Out-Null
}

# the program
foreach ($file in @('demo.exe', 'SDL3.dll')) {
	$source = Join-Path $build_dir $file
	if (-not (Test-Path -LiteralPath $source)) {
		throw "missing $source - build demo\demo.slnx ($Configuration) first"
	}
	Copy-Item -LiteralPath $source -Destination $out -Force
}

# the archive set, trimmed to what the one map references (reference walk, HB-0568). A rule keeps the entries under its
# prefix; a "-" rule drops them. Sheet groups are read gap-preserving, so a dropped sheet never moves another's index.
$trims = [ordered]@{
	# map default's tile ids use tile sheets 0-2 only, its placed objects object sheets 0, 1, 2 and 4; the holiday
	# overlays stay, since default uses tiles 406-421 and the server picks the holiday by date
	'tiles.hba' = @('-sprites/tiles1/03', '-sprites/tiles1/04', '-sprites/tiles1/05', '-sprites/tiles1/06',
		'-sprites/tiles1/07', '-sprites/tiles1/08', '-sprites/tiles1/09', '-sprites/tiles1/1', '-sprites/tiles1/2',
		'-sprites/tiles2/', '-sprites/objects/03')
	# default plays the fallback main theme (and the christmas carol by season); no main menu, so no menu bed
	'sounds.hba' = @('-music/abaddon', '-music/druncncity', '-music/dungeon', '-music/middleland', '-music/town_',
		'-sounds/ambient/main_menu_ambiance')
	# the demo shows the gate backdrop (loading), the splash and the quit page only: no login, account, character
	# select or create, and the unwired settings backdrop
	'general.hba' = @('-sprites/ui_screens/01', '-sprites/ui_screens/03', '-sprites/ui_screens/04',
		'-sprites/ui_screens/06', '-sprites/ui_screens/07')
	'minimaps.hba' = @("sprites/minimaps/$map_name/")
}
$trim = Join-Path $build_dir 'trim_archive.exe'
# entities.hba: the art of the creatures the trimmed snapshot keeps (spawned on the map, summoned by a spell), by the
# client's entity registry (display_id -> art folder); every other creature's art would only leak it
$registry_file = Join-Path $demo_root 'build\entity_registry.json'
$registry_found = $false
# trim_archive --extract exits 2 for an archive without the entry (try the next); any other failure stops the package
$extract_no_entry = 2
# -Filter '*.hba' also matches the .hbap span parts (Windows 8.3 matching); only whole archives are read or shipped
foreach ($archive in (Get-ChildItem -LiteralPath $client_data -Filter '*.hba' | Where-Object { $_.Extension -eq '.hba' })) {
	& $trim --extract $archive.FullName 'data/entity_registry.json' $registry_file
	if ($LASTEXITCODE -eq 0) { $registry_found = $true; break }
	if ($LASTEXITCODE -ne $extract_no_entry) { throw "trim_archive --extract failed on $($archive.Name) ($LASTEXITCODE)" }
}
if (-not $registry_found) { throw "no archive in $client_data holds data/entity_registry.json" }
$registry = Get-Content -LiteralPath $registry_file -Raw -Encoding UTF8 | ConvertFrom-Json
$snapshot = Get-Content -LiteralPath (Join-Path $content 'snapshot.json') -Raw -Encoding UTF8 | ConvertFrom-Json
$creature_table = $snapshot.schemas.world.tables | Where-Object { $_.name -eq 'creatures' }
$creature_columns = @($creature_table.columns | ForEach-Object { $_.name })
$display_at = [array]::IndexOf($creature_columns, 'display_id')
$name_at = [array]::IndexOf($creature_columns, 'internal_name')
$entity_rules = @('-sprites/entities/')
foreach ($row in $creature_table.rows) {
	$entry = $registry.entities | Where-Object { $_.display_id -eq $row[$display_at] }
	if ($null -eq $entry) { throw "creature $($row[$name_at]) (display $($row[$display_at])) has no registry entry" }
	$entity_rules += ('sprites/entities/' + $entry.internal_name + '/')
}
$trims['entities.hba'] = $entity_rules

# the client's data files that name maps, creatures and NPCs, pruned to what the demo holds (prune_data.py): each is
# extracted from its archive, pruned, and put back by a "=entry=file" rule; monster-only sound files are dropped
$prune_dir = Join-Path $demo_root 'build\data_prune'
foreach ($dir in @((Join-Path $prune_dir 'in'), (Join-Path $prune_dir 'out'))) {
	if (Test-Path -LiteralPath $dir) {
		Get-ChildItem -LiteralPath $dir -File | ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force }
	}
	New-Item -ItemType Directory -Force -Path $dir | Out-Null
}
$pruned_files = [ordered]@{ 'map_environments.json' = 'tiles.hba'; 'music.json' = 'sounds.hba';
	'entity_registry.json' = 'entities.hba'; 'monster_sounds.json' = 'sounds.hba'; 'npc_portraits.json' = 'general.hba';
	'sounds.json' = 'sounds.hba'; 'spell_sounds.json' = 'sounds.hba'; 'event_sounds.json' = 'sounds.hba';
	'character_sounds.json' = 'sounds.hba'; 'pets_registry.json' = 'entities.hba'; 'items.json' = 'items.hba';
	'effects.json' = 'effects.hba'; 'spells.json' = 'effects.hba'; 'statuses.json' = 'effects.hba';
	'teleport_smoke.json' = 'general.hba'; 'critical_static.json' = 'general.hba'; 'doll_layout.json' = 'items.hba';
	'emoji.json' = 'general.hba'; 'lang.json' = 'general.hba'; 'light_emitters.json' = 'tiles.hba';
	'particle_emitters.json' = 'effects.hba'; 'player_layers.json' = 'entities.hba'; 'text_colors.json' = 'general.hba';
	'ui_frame_sizes.json' = 'general.hba' }
# (the files past npc_portraits are read only: a sound id any of them names is not monster-only, so it stays)
foreach ($name in $pruned_files.Keys) {
	& $trim --extract (Join-Path $client_data $pruned_files[$name]) ('data/' + $name) (Join-Path $prune_dir ('in\' + $name))
	if ($LASTEXITCODE -ne 0) { throw "trim_archive --extract data/$name from $($pruned_files[$name]) failed ($LASTEXITCODE)" }
}
$prune_rules_file = Join-Path $prune_dir 'rules.json'
python (Join-Path $PSScriptRoot 'prune_data.py') (Join-Path $content 'snapshot.json') (Join-Path $content 'demo_config.json') (Join-Path $prune_dir 'in') (Join-Path $prune_dir 'out') $prune_rules_file
if ($LASTEXITCODE -ne 0) { throw "prune_data.py failed ($LASTEXITCODE)" }
$prune_rules = Get-Content -LiteralPath $prune_rules_file -Raw -Encoding UTF8 | ConvertFrom-Json
foreach ($archive in $prune_rules.PSObject.Properties) {
	$existing = @()
	if ($trims.Contains($archive.Name)) { $existing = @($trims[$archive.Name]) }
	$trims[$archive.Name] = $existing + @($archive.Value)
}
# the vault key of the build being shipped (demo/vault/gen_key.ps1); read by trim_archive, never copied out
$key_file = Join-Path $demo_root 'vault\demo.key'
$key_stamp = Join-Path $build_dir 'vault.key.sha256'
if (-not (Test-Path -LiteralPath $key_file) -or -not (Test-Path -LiteralPath $key_stamp)) {
	throw "missing $key_file or $key_stamp - build demo\demo.slnx ($Configuration) first"
}
# the key must be the one demo.exe linked with: a build that made a key and then failed leaves the old stamp
if ((Get-FileHash -LiteralPath $key_file -Algorithm SHA256).Hash -ne (Get-Content -LiteralPath $key_stamp -Raw).Trim()) {
	throw "$key_file is not the key demo.exe was built with - rebuild demo\demo.slnx ($Configuration)"
}
# every archive is sealed with the build's key; the client mounts them with it (asset_archives::set_mount_key)
$archive_key = @('--key', $key_file)
$size_report = @()
# whole archives only: the filter also matches the .hbap span parts, which the trimmed archive replaces
Get-ChildItem -LiteralPath $client_data -Filter '*.hba' | Where-Object { $_.Extension -eq '.hba' } | ForEach-Object {
	$target = Join-Path $out ('data\' + $_.Name)
	$rules = @()
	if ($trims.Contains($_.Name)) {
		$rules = @($trims[$_.Name])
	}
	& $trim @archive_key $_.FullName $target @rules
	if ($LASTEXITCODE -ne 0) { throw "trim_archive failed on $($_.Name) ($LASTEXITCODE)" }
	$size_report += ("  {0,-14} {1,8:N1} MB -> {2,8:N1} MB" -f $_.Name, ($_.Length / 1MB), ((Get-Item -LiteralPath $target).Length / 1MB))
}
Write-Output 'archives (before -> after):'
$size_report | ForEach-Object { Write-Output $_ }

# every loose data file, sealed into content.hba at its path beside the exe (demo/vault): the demo's own under
# content/, the client's map, and the world's config, map and script settings. Staged in demo\build, never shipped.
$stage = Join-Path $demo_root 'build\vault_stage'
# the previous run's stage, file by file (its full path, never a wildcard)
if (Test-Path -LiteralPath $stage) {
	Get-ChildItem -LiteralPath $stage -Recurse -File | ForEach-Object { Remove-Item -LiteralPath $_.FullName -Force }
}
foreach ($dir in @('content', 'data\maps', 'server\maps', 'server\scripts')) {
	New-Item -ItemType Directory -Force -Path (Join-Path $stage $dir) | Out-Null
}
foreach ($file in @('snapshot.json', 'demo_config.json', 'demo_lang.json', 'demo_commands.json')) {
	Copy-Item -LiteralPath (Join-Path $content $file) -Destination (Join-Path $stage 'content') -Force
}
Copy-Item -LiteralPath (Join-Path $client_data ("maps\" + $map_name + ".map")) -Destination (Join-Path $stage 'data\maps') -Force
# the world config without its database block: the demo's database is the snapshot, and dev credentials never ship
python (Join-Path $PSScriptRoot 'ship_config.py') (Join-Path $server_bin 'worldserver.json') (Join-Path $stage 'server\worldserver.json')
if ($LASTEXITCODE -ne 0) { throw "ship_config.py failed ($LASTEXITCODE)" }
Copy-Item -LiteralPath (Join-Path $content 'worldserver.local.json') -Destination (Join-Path $stage 'server') -Force
Copy-Item -LiteralPath (Join-Path $server_bin ("maps\" + $map_name + ".map")) -Destination (Join-Path $stage 'server\maps') -Force
# script settings: the generic ones (behavior_*, entity_modifier_*) and the entity scripts of the creatures the trimmed
# snapshot keeps; another creature's settings would only leak it. Needs the world's memory_only mode to skip an entity
# script whose creature is absent without writing its defaults (HB-0568 seam (a)).
$kept_scripts = @($creature_table.rows | ForEach-Object { 'entity_' + $_[$name_at] + '.json' })
Get-ChildItem -LiteralPath (Join-Path $server_bin 'scripts') -Filter '*.json' | Where-Object {
	$_.Name -like 'behavior_*' -or $_.Name -like 'entity_modifier_*' -or $kept_scripts -contains $_.Name
} | ForEach-Object {
	Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $stage 'server\scripts') -Force
}
& $trim --key $key_file --pack (Join-Path $out 'content.hba') $stage
if ($LASTEXITCODE -ne 0) { throw "trim_archive failed packing content.hba ($LASTEXITCODE)" }

# the size report
$files = Get-ChildItem -LiteralPath $out -Recurse -File
$total = ($files | Measure-Object -Property Length -Sum).Sum
Write-Output ("published {0}: {1} files, {2:N1} MB" -f $out, $files.Count, ($total / 1MB))
$files | Sort-Object Length -Descending | Select-Object -First 12 | ForEach-Object {
	Write-Output ("  {0,10:N1} MB  {1}" -f ($_.Length / 1MB), $_.FullName.Substring($out.Length + 1))
}
