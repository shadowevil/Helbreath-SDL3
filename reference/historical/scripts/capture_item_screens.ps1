# Captures client-rendered verification screenshots for item paks, in batches: for
# each item the character test screen equips it on all twelve animated actions, the
# equip overlay lands on the panel doll, and the ground/pack views render beneath -
# one male and one female screenshot per item, under build/screenshots/items/.
#
# Usage:
#   capture_item_screens.ps1                 first batch of 12
#   capture_item_screens.ps1 -Skip 12        next batch
#   capture_item_screens.ps1 -Count 94       everything (slow; ~6s per item)
#   capture_item_screens.ps1 -Items longsword,chainmail
param(
	[int]$Skip = 0,
	[int]$Count = 12,
	[string[]]$Items = @(),
	[switch]$PerFrame,      # capture every animation step (0..7) instead of one live shot
	[switch]$FemaleToo      # also capture the female body (doubles the shot count)
)

$ErrorActionPreference = "Continue" # client warnings on stderr must not abort the batch
$repo = Resolve-Path (Join-Path $PSScriptRoot "..\..\..")
$client = Join-Path $repo "build\bin\x64\debug\client.exe"
$outDir = Join-Path $repo "build\screenshots\items"
New-Item -ItemType Directory -Force $outDir | Out-Null

if ($Items.Count -eq 0) {
	$Items = Get-ChildItem (Join-Path $repo "assets\client\sprites\items") -Filter "*.pak" |
		Sort-Object Name | Select-Object -Skip $Skip -First $Count |
		ForEach-Object { $_.BaseName }
}

Push-Location (Join-Path $repo "run\client")
$done = 0
foreach ($item in $Items) {
	if ($PerFrame) {
		foreach ($step in 0..7) {
			& $client --start-screen "test:w1f$step!$item" --frames 40 --screenshot (Join-Path $outDir ("{0}_male_f{1}.png" -f $item, $step)) | Out-Null
			if ($FemaleToo) {
				& $client --start-screen "test:w1g1f$step!$item" --frames 40 --screenshot (Join-Path $outDir ("{0}_female_f{1}.png" -f $item, $step)) | Out-Null
			}
		}
	}
	else {
		& $client --start-screen "test:w1!$item" --frames 50 --screenshot (Join-Path $outDir "$item`_male.png") | Out-Null
		& $client --start-screen "test:w1g1!$item" --frames 50 --screenshot (Join-Path $outDir "$item`_female.png") | Out-Null
	}
	$done++
	Write-Host ("captured {0}/{1}: {2}" -f $done, $Items.Count, $item)
}
Pop-Location

$size = (Get-ChildItem $outDir -File | Measure-Object Length -Sum).Sum / 1MB
Write-Host ("batch complete: {0} item(s), folder now {1:N1} MB ({2} files)" -f $done, $size, (Get-ChildItem $outDir -File).Count)
if ($size -gt 18) { Write-Host "NOTE: approaching the 20MB screenshot budget - review and clear before the next batch" }