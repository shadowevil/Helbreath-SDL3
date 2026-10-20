# build_status.ps1 - is a build running? One line of JSON, always exit 0 (user brief 2026-10-20).
# Replaces ad-hoc "Get-Process MSBuild,cl -ErrorAction SilentlyContinue" checks, which exit 1 when nothing
# matches and make the whole command look failed.
#
#   powershell -ExecutionPolicy Bypass -File src/tools/scripts/build_status.ps1
#
# Output: {"building":bool,"processes":[{"name","pid","cpu_s","build_dir"}]}
# build_dir is the "...\build\..." folder named on the process command line, when it names one.

$build_tools = @('MSBuild.exe', 'cl.exe', 'link.exe', 'lib.exe')
$build_dir_pattern = '([A-Za-z]:\\[^"\s]*?\\build\\[^"\s\\]+\\[^"\s\\]+\\[^"\s\\]+)'

$found = @()
try
{
	$processes = Get-CimInstance Win32_Process -ErrorAction Stop |
		Where-Object { $build_tools -contains $_.Name }
	foreach ($process in $processes)
	{
		$cpu_seconds = 0
		try
		{
			$cpu_seconds = [math]::Round((Get-Process -Id $process.ProcessId -ErrorAction Stop).CPU, 1)
		}
		catch
		{
			$cpu_seconds = 0
		}
		$build_dir = $null
		if ($process.CommandLine -and ($process.CommandLine -match $build_dir_pattern))
		{
			$build_dir = $Matches[1]
		}
		$found += [ordered]@{
			name = $process.Name
			pid = $process.ProcessId
			cpu_s = $cpu_seconds
			build_dir = $build_dir
		}
	}
}
catch
{
	$found = @()
}

$result = [ordered]@{
	building = ($found.Count -gt 0)
	processes = @($found)
}
Write-Output (ConvertTo-Json -InputObject $result -Compress -Depth 4)
exit 0
