# backup.ps1 - pre-change backup system for Claude's modifications (.claude/design/decisions.md:
# change sets are the rollback for a change until it builds, the user confirms it works, and it
# is committed).
#
#   backup.ps1 save    -Label <name> -Files <paths...> [-NewFiles <paths...>]
#   backup.ps1 restore -Set <set-name>
#   backup.ps1 list
#   backup.ps1 purge   -Set <set-name | all>
#
# Sets live in <repo>\.claude\.backups\<timestamp>-<label>\ with repo-relative paths preserved
# (moved from <repo>\.backups\ in the 2026-09-28 layout change; gitignored either way).
# manifest.txt lines: "REL|<path>" = pre-change copy saved, "NEW|<path>" = created file
# (restore deletes it).

# Only Action is positional: under `powershell -File`, "-Files a b" used to bind b to the next
# positional parameter (NewFiles), so a restore would have deleted it (HB-0486). Stray paths
# after -Files now land in $ExtraFiles and are backed up too.
[CmdletBinding(PositionalBinding = $false)]
param(
	[Parameter(Mandatory, Position = 0)][ValidateSet('save', 'restore', 'list', 'purge')]
	[string]$Action,
	[string]$Label,
	[string[]]$Files = @(),
	[string[]]$NewFiles = @(),
	[string]$Set,
	[Parameter(ValueFromRemainingArguments)][string[]]$ExtraFiles = @()
)

$ErrorActionPreference = 'Stop'
# "a,b" arrives as one string under -File; split it, and fold in any stray positional paths
$Files = @(($Files + $ExtraFiles) | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$NewFiles = @($NewFiles | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$backupRoot = Join-Path $repoRoot '.claude\.backups'

function Get-RelativePath([string]$path) {
	$full = (Resolve-Path $path).Path
	if (-not $full.StartsWith($repoRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
		throw "outside repo: $path"
	}
	return $full.Substring($repoRoot.Length + 1)
}

switch ($Action) {
	'save' {
		if (-not $Label) { throw 'save requires -Label' }
		if (-not $Files -and -not $NewFiles) { throw 'save requires -Files and/or -NewFiles' }
		$setName = '{0}-{1}' -f (Get-Date -Format 'yyyyMMdd-HHmmss'), $Label
		$setDir = Join-Path $backupRoot $setName
		New-Item -ItemType Directory -Force $setDir | Out-Null
		$manifest = @()
		foreach ($file in $Files) {
			$relative = Get-RelativePath $file
			$target = Join-Path $setDir $relative
			New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
			Copy-Item -LiteralPath (Join-Path $repoRoot $relative) -Destination $target
			$manifest += "REL|$relative"
		}
		foreach ($file in $NewFiles) {
			# may not exist yet - record repo-relative path as given
			$relative = $file -replace [regex]::Escape($repoRoot + '\'), ''
			$manifest += "NEW|$relative"
		}
		$manifest | Out-File (Join-Path $setDir 'manifest.txt') -Encoding utf8
		Write-Output "saved set: $setName ($($Files.Count) backed up, $($NewFiles.Count) new tracked)"
	}
	'restore' {
		if (-not $Set) { throw 'restore requires -Set' }
		$setDir = Join-Path $backupRoot $Set
		if (-not (Test-Path $setDir)) { throw "no such set: $Set" }
		$restored = 0
		$deleted = 0
		foreach ($line in Get-Content (Join-Path $setDir 'manifest.txt')) {
			$kind, $relative = $line -split '\|', 2
			$live = Join-Path $repoRoot $relative
			if ($kind -eq 'REL') {
				New-Item -ItemType Directory -Force (Split-Path $live) | Out-Null
				Copy-Item -LiteralPath (Join-Path $setDir $relative) -Destination $live -Force
				# A restored file keeps its old mtime, so MSBuild would skip recompiling against it (HB-0232).
				(Get-Item -LiteralPath $live).LastWriteTime = Get-Date
				$restored++
			}
			elseif ($kind -eq 'NEW' -and (Test-Path $live)) {
				Remove-Item -LiteralPath $live -Force -Confirm:$false
				$deleted++
			}
		}
		Write-Output "restored set: $Set ($restored files restored, $deleted created files removed)"
	}
	'list' {
		if (-not (Test-Path $backupRoot)) { Write-Output '(no backup sets)'; return }
		foreach ($dir in Get-ChildItem $backupRoot -Directory | Sort-Object Name) {
			$entries = @(Get-Content (Join-Path $dir.FullName 'manifest.txt') -ErrorAction SilentlyContinue)
			Write-Output ('{0}  ({1} entries)' -f $dir.Name, $entries.Count)
		}
	}
	'purge' {
		if (-not $Set) { throw 'purge requires -Set (set name or "all")' }
		if ($Set -eq 'all') {
			if (Test-Path $backupRoot) { Remove-Item $backupRoot -Recurse -Force -Confirm:$false }
			Write-Output 'purged all backup sets'
		}
		else {
			$setDir = Join-Path $backupRoot $Set
			if (-not (Test-Path $setDir)) { throw "no such set: $Set" }
			Remove-Item $setDir -Recurse -Force -Confirm:$false
			Write-Output "purged set: $Set"
		}
	}
}
