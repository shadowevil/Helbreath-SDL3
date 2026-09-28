# gen_build_id.ps1 - derives the Build ID for this build and writes it into a generated header.
#
# Implements .claude/docs/versioning/build_id.md. The Build ID identifies the SOURCE STATE a
# build was produced from; it is never a hand-incremented counter and is never written into
# tracked source. This script runs as a pre-compile step of shared.vcxproj and emits
# build/generated/build_id_generated.h, which build/ already keeps out of Git.
#
#   gen_build_id.ps1 -Environment DEV  -Configuration Debug   -Output <path>
#   gen_build_id.ps1 -Environment TEST -Configuration Release -Output <path> -FreshSource
#
# Derivation:
#   clean source state -> first 8 hex characters of HEAD, read as a uint32, split High/Low
#   dirty DEV tree     -> SHA-256 over HEAD plus every relevant modified/untracked file's
#                         content hash, first 8 hex characters, split the same way
#
# "Relevant" is deliberately narrower than "the whole working tree": only the trees that
# actually produce the binaries and the assets they ship count toward the source state, so
# editing a design doc or leaving scratch files under working/ does not churn the Build ID.
# The TEST/PROD clean-tree requirement is separate and covers the WHOLE tree, as the standard
# demands.
#
# Environment rules (they must never leak into one another):
#   DEV  - may build from a dirty working tree; any configuration.
#   TEST - whole tree must be clean; release configuration; source freshly obtained from Git.
#   PROD - same as TEST, and the exact approved release commit must be checked out.
# TEST and PROD are defined but not stood up in this repo yet - see
# .claude/docs/versioning/implementation.md.

param(
	[ValidateSet('DEV', 'TEST', 'PROD')][string]$Environment = 'DEV',
	[string]$Configuration = 'Debug',
	[Parameter(Mandatory)][string]$Output,
	# TEST/PROD cannot be built from a developer working directory. Nothing on disk proves a
	# checkout is fresh, so the build command has to assert it; without this the build stops.
	[switch]$FreshSource
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path

# Trees whose state can change the produced binaries or the assets shipped beside them.
$relevantPrefixes = @('src/', 'stage/', 'external/')
$relevantFiles = @('helbreath.slnx')

function Get-HeadSha
{
	$sha = & git -C $repoRoot rev-parse HEAD
	if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($sha))
	{
		throw 'git rev-parse HEAD failed - a Build ID cannot be derived without a commit.'
	}
	return $sha.Trim().ToLowerInvariant()
}

# Parses `git status --porcelain=v1 -z`. NUL separation is used precisely because it leaves
# paths unquoted and unescaped, so a path with a space or a non-ASCII byte still round-trips.
function Get-WorkingTreeEntries
{
	$raw = & git -C $repoRoot -c core.quotepath=false status --porcelain=v1 -z --untracked-files=all
	if ($LASTEXITCODE -ne 0)
	{
		throw 'git status failed - the working state could not be read.'
	}

	$fields = @(($raw -join '') -split "`0" | Where-Object { $_.Length -gt 3 })
	$entries = @()
	for ($i = 0; $i -lt $fields.Count; $i++)
	{
		$status = $fields[$i].Substring(0, 2)
		$path = $fields[$i].Substring(3)
		$origin = ''
		# a rename or copy carries its source path in the following field; both halves are part
		# of the state, so both are fingerprinted
		if ($status[0] -eq 'R' -or $status[0] -eq 'C')
		{
			$i++
			if ($i -lt $fields.Count) { $origin = $fields[$i] }
		}
		$entries += [pscustomobject]@{ status = $status; path = $path; origin = $origin }
	}
	return $entries
}

function Test-Relevant
{
	param([string]$Path)
	foreach ($prefix in $relevantPrefixes)
	{
		if ($Path.StartsWith($prefix, [System.StringComparison]::Ordinal)) { return $true }
	}
	return $relevantFiles -contains $Path
}

function Get-ContentHash
{
	param([string]$Path)
	$full = Join-Path $repoRoot $Path
	# a deletion has no content to hash; the status letter already distinguishes it
	if (-not (Test-Path -LiteralPath $full -PathType Leaf)) { return 'absent' }
	return (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Get-Sha256Hex
{
	param([string]$Text)
	$sha = [System.Security.Cryptography.SHA256]::Create()
	try
	{
		$digest = $sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($Text))
	}
	finally
	{
		$sha.Dispose()
	}
	return (($digest | ForEach-Object { $_.ToString('x2') }) -join '')
}

# 8 hex characters -> uint32 -> two 16-bit halves, each 0-65535. Reversible for a clean build:
# (High * 65536) + Low back to hex is the commit prefix `git show` accepts.
function Split-BuildId
{
	param([string]$HexPrefix)
	$value = [uint32]::Parse($HexPrefix, [System.Globalization.NumberStyles]::HexNumber)
	return [pscustomobject]@{
		high = [uint32][math]::Floor($value / 65536)
		low  = [uint32]($value % 65536)
	}
}

$headSha = Get-HeadSha
$entries = Get-WorkingTreeEntries
$relevant = @($entries | Where-Object { (Test-Relevant $_.path) -or ($_.origin -and (Test-Relevant $_.origin)) })

# --- environment gates -----------------------------------------------------------------------

if ($Environment -ne 'DEV')
{
	if (-not $FreshSource)
	{
		throw "$Environment builds must come from source freshly obtained from Git, never from a developer working directory. Re-run with -FreshSource once that is true (.claude/docs/versioning/environment_$($Environment.ToLower()).md)."
	}
	if ($entries.Count -ne 0)
	{
		throw "$Environment builds require a clean working tree; $($entries.Count) change(s) present. Build stopped."
	}
	if ($Configuration -ne 'Release')
	{
		throw "$Environment builds must use the release/publish build configuration, not '$Configuration'. Build stopped."
	}
}

# --- build id --------------------------------------------------------------------------------

$clean = ($relevant.Count -eq 0)
if ($clean)
{
	$prefix = $headSha.Substring(0, 8)
}
else
{
	# Deterministic fingerprint of HEAD plus the working state: the same state always produces
	# the same lines in the same order, so reverting a change restores the previous Build ID.
	$lines = @("head $headSha")
	foreach ($entry in ($relevant | Sort-Object -Property path -CaseSensitive))
	{
		$lines += "$($entry.status) $($entry.path) $($entry.origin) $(Get-ContentHash $entry.path)"
	}
	$prefix = (Get-Sha256Hex ($lines -join "`n")).Substring(0, 8)
}

$id = Split-BuildId $prefix
$channelId = switch ($Environment) { 'TEST' { 1 } 'PROD' { 2 } default { 0 } }

# --- generated header ------------------------------------------------------------------------

$header = @"
// GENERATED FILE - do not edit and do not commit.
//
// Written by src/tools/scripts/gen_build_id.ps1 before every compile and consumed only by
// shared/util/version.cpp. It lives under build/, which is gitignored and fully regenerable,
// because .claude/docs/versioning/build_id.md forbids writing a generated Build ID into tracked
// source.

#pragma once

namespace hb::shared::generated
{

// 0 = DEV, 1 = TEST, 2 = PROD.
inline constexpr int channel_id = $channelId;
inline constexpr char channel_label[] = "$Environment";

// Build ID halves, each 0-65535.
inline constexpr unsigned int build_id_high = $($id.high);
inline constexpr unsigned int build_id_low = $($id.low);

// True when the id was derived from HEAD alone, false when it fingerprints a dirty DEV tree.
inline constexpr bool source_clean = $(if ($clean) { 'true' } else { 'false' });

// The commit the build started from - authoritative, unlike the 8-hex Build ID prefix.
inline constexpr char commit_sha[] = "$headSha";

} // namespace hb::shared::generated
"@

$outputDir = Split-Path -Parent $Output
if ($outputDir -and -not (Test-Path -LiteralPath $outputDir)) { New-Item -ItemType Directory -Force $outputDir | Out-Null }

# Rewrite only on a real change: an unchanged source state must not force a recompile and relink.
$existing = ''
if (Test-Path -LiteralPath $Output -PathType Leaf) { $existing = [System.IO.File]::ReadAllText($Output) }
if ($existing -ne $header)
{
	[System.IO.File]::WriteAllText($Output, $header, (New-Object System.Text.UTF8Encoding($false)))
}

$state = if ($clean) { 'clean' } else { 'dirty' }
Write-Host "build id: $Environment.$($id.high)+$($id.low) ($state source state, head $($headSha.Substring(0, 8)))"
