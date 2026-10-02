# server_config.ps1 - reads a server json (worldserver.json / loginserver.json) the way the servers do.
# DOT-SOURCE it:
#
#   . "$PSScriptRoot\server_config.ps1"
#   $config = Get-HbServerConfig -Path bin\server\worldserver.json   # $null when the file is missing
#   $config.database.host
#
# or run it to prove itself:
#
#   powershell -File src\tools\scripts\server_config.ps1 -SelfTest
#
# WHY IT EXISTS (HB-0262). The server json files carry // and /* */ comments, which the servers accept and
# PowerShell 5.1's ConvertFrom-Json refuses ("Invalid object passed in"). And the effective config is two
# files: <name>.json, then the untracked <name>.local.json laid over it key by key. Every script that reads
# a server json goes through Get-HbServerConfig so both hold everywhere.
#
# It only READS. A script must never rewrite a server json through ConvertTo-Json: that drops the comments.
# PowerShell 5.1: no && / ||, no ternary. No param() block (dot-sourced; the switch is read from $args).

function Remove-HbJsonComments {
	<# The text with // and /* */ comments removed. A comment marker inside a "string" is left alone. #>
	param([Parameter(Mandatory)][AllowEmptyString()][string]$Text)
	$out = New-Object System.Text.StringBuilder
	$length = $Text.Length
	$inString = $false
	$i = 0
	while ($i -lt $length) {
		$char = $Text[$i]
		$next = [char]0
		if ($i + 1 -lt $length) { $next = $Text[$i + 1] }
		if ($inString) {
			[void]$out.Append($char)
			if ($char -eq '\' -and $i + 1 -lt $length) {
				# an escaped character, a quote included, stays part of the string
				[void]$out.Append($next)
				$i += 2
				continue
			}
			if ($char -eq '"') { $inString = $false }
			$i++
			continue
		}
		if ($char -eq '"') {
			$inString = $true
			[void]$out.Append($char)
			$i++
			continue
		}
		if ($char -eq '/' -and $next -eq '/') {
			while ($i -lt $length -and $Text[$i] -ne "`n") { $i++ }
			continue
		}
		if ($char -eq '/' -and $next -eq '*') {
			$i += 2
			while ($i + 1 -lt $length -and -not ($Text[$i] -eq '*' -and $Text[$i + 1] -eq '/')) { $i++ }
			$i += 2
			continue
		}
		[void]$out.Append($char)
		$i++
	}
	return $out.ToString()
}

function Read-HbJsonc {
	<# One json file that may carry comments (and a BOM), parsed. Throws on a syntax error, naming the file. #>
	param([Parameter(Mandatory)][string]$Path)
	$text = Get-Content -LiteralPath $Path -Raw -Encoding UTF8
	if ($null -eq $text) { $text = '' }
	try {
		return (Remove-HbJsonComments -Text $text) | ConvertFrom-Json
	}
	catch {
		throw "cannot parse ${Path}: $($_.Exception.Message)"
	}
}

function Merge-HbJson {
	<# Lays $Patch over $Base in place: objects merge key by key, anything else replaces. #>
	param([Parameter(Mandatory)]$Base, [Parameter(Mandatory)]$Patch)
	foreach ($property in $Patch.PSObject.Properties) {
		$name = $property.Name
		$current = $Base.PSObject.Properties[$name]
		$bothObjects = $null -ne $current -and $current.Value -is [System.Management.Automation.PSCustomObject] -and
			$property.Value -is [System.Management.Automation.PSCustomObject]
		if ($bothObjects) {
			Merge-HbJson -Base $current.Value -Patch $property.Value
		}
		elseif ($null -ne $current) {
			$current.Value = $property.Value
		}
		else {
			$Base | Add-Member -NotePropertyName $name -NotePropertyValue $property.Value
		}
	}
}

function Get-HbLocalOverridePath {
	<# worldserver.json -> worldserver.local.json, beside it. #>
	param([Parameter(Mandatory)][string]$Path)
	$directory = [System.IO.Path]::GetDirectoryName($Path)
	$stem = [System.IO.Path]::GetFileNameWithoutExtension($Path)
	$extension = [System.IO.Path]::GetExtension($Path)
	return [System.IO.Path]::Combine($directory, ('{0}.local{1}' -f $stem, $extension))
}

function Get-HbServerConfig {
	<# The server json at -Path with its .local.json override laid over it; $null when -Path is missing. #>
	param([Parameter(Mandatory)][string]$Path)
	if (-not (Test-Path -LiteralPath $Path)) {
		return $null
	}
	$config = Read-HbJsonc -Path $Path
	$local = Get-HbLocalOverridePath -Path $Path
	if (Test-Path -LiteralPath $local) {
		$override = Read-HbJsonc -Path $local
		if ($null -ne $override) {
			Merge-HbJson -Base $config -Patch $override
		}
	}
	return $config
}

function Invoke-HbServerConfigSelfTest {
	function Check([bool]$condition, [string]$what) {
		if ($condition) {
			Write-Output "ok: $what"
		}
		else {
			Write-Output "FAIL: $what"
			$script:hb_config_failures++
		}
	}
	$script:hb_config_failures = 0
	$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
	$scratch = Join-Path $repoRoot 'build\server_config_selftest'
	New-Item -ItemType Directory -Force $scratch | Out-Null
	$base = Join-Path $scratch 'probe.json'
	$local = Get-HbLocalOverridePath -Path $base
	$utf8 = New-Object System.Text.UTF8Encoding $false
	try {
		$baseText = @'
// a header comment
{
  // the database
  "database": { "host": "127.0.0.1", /* inline */ "port": 3306, "user": "root", "password": "p//w/*x*/" },
  "note": "a \"quoted\" // not a comment",
  "port": 12201
}
'@
		[System.IO.File]::WriteAllText($base, $baseText, $utf8)
		if (Test-Path -LiteralPath $local) { Remove-Item -LiteralPath $local -Force }
		$alone = Get-HbServerConfig -Path $base
		Check ($alone.database.port -eq 3306 -and $alone.port -eq 12201) 'comments are read past'
		Check ($alone.database.password -eq 'p//w/*x*/' -and $alone.note -eq 'a "quoted" // not a comment') 'a comment marker inside a string is kept'
		[System.IO.File]::WriteAllText($local, "{ // mine`n  `"database`": { `"port`": 3307 }, `"extra`": true }", $utf8)
		$layered = Get-HbServerConfig -Path $base
		Check ($layered.database.port -eq 3307 -and $layered.database.host -eq '127.0.0.1' -and $layered.extra -eq $true -and $layered.port -eq 12201) 'the local override lies over the base, key by key'
		Check ($null -eq (Get-HbServerConfig -Path (Join-Path $scratch 'absent.json'))) 'a missing file is $null'
		[System.IO.File]::WriteAllText($local, '{ "database": { ', $utf8)
		$refused = $false
		try { $null = Get-HbServerConfig -Path $base } catch { $refused = $_.Exception.Message -like '*probe.local.json*' }
		Check $refused 'a syntax error throws and names the file'
	}
	finally {
		Remove-Item -LiteralPath $scratch -Recurse -Force -ErrorAction SilentlyContinue
	}
	if ($script:hb_config_failures -gt 0) {
		Write-Output "FAIL: server_config.ps1 self-test, $($script:hb_config_failures) failure(s)"
		exit 1
	}
	Write-Output 'PASS: server_config.ps1 self-test'
}

# Run directly (not dot-sourced) with -SelfTest.
if ($MyInvocation.InvocationName -ne '.' -and $args -contains '-SelfTest') {
	Invoke-HbServerConfigSelfTest
}
