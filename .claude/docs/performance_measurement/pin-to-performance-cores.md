# performance measurement: pin the run to the performance cores (HB-0166)

*Part of [`../performance_measurement.md`](../performance_measurement.md) (the index). Read before any timing run, A/B comparison or load ladder on this hybrid-core machine, and before reusing a CPU affinity mask.*


This machine's CPU is hybrid (12th-gen Intel i7-12700H: 6 performance cores with two threads each, 8 efficiency
cores, 20 logical processors). Unpinned, the scheduler can move a long run onto an efficiency core partway: a Debug
replica of the map-entry load slowed **1.6x** mid-run that way (client agent, 2026-09-30). So pin every timing run to
the performance cores, and keep the same pin on both arms of an A/B.

- **Which cores are which** (measured 2026-10-06): `GetSystemCpuSetInformation` reports an `EfficiencyClass` per
  logical processor, and the higher class is the performance core. Here logical 0-11 report class 1 (the P-cores, two
  threads each) and 12-19 report class 0 (the E-cores). That makes the mask `0xFFF`; `0x555` is one thread per P-core.
  Another machine, or a BIOS change, can differ, so re-read it before reusing the mask. Save this to
  `.claude/scratch/<role>/<task>/cpusets.ps1` and run it with `powershell -NoProfile -File`:

```powershell
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class HbCpuSets
{
	[DllImport("kernel32.dll")]
	static extern bool GetSystemCpuSetInformation(IntPtr buffer, uint length, out uint returned, IntPtr process, uint flags);

	// one SYSTEM_CPU_SET_INFORMATION per logical processor: Size at +0, LogicalProcessorIndex at +14, EfficiencyClass at +18
	public static void Print()
	{
		uint length;
		GetSystemCpuSetInformation(IntPtr.Zero, 0, out length, IntPtr.Zero, 0);
		IntPtr buffer = Marshal.AllocHGlobal((int)length);
		GetSystemCpuSetInformation(buffer, length, out length, IntPtr.Zero, 0);
		for (int at = 0; at < length; at += Marshal.ReadInt32(buffer, at))
		{
			Console.WriteLine("logical {0} efficiency_class {1}", Marshal.ReadByte(buffer, at + 14), Marshal.ReadByte(buffer, at + 18));
		}
		Marshal.FreeHGlobal(buffer);
	}
}
'@
[HbCpuSets]::Print()
```

- **Launch pinned**: `cmd /c start "" /affinity FFF /wait /b [/d <dir>] <exe> <args>` (the mask is hex; `/wait` blocks
  until the run ends, `/b` keeps the output in this console). The mask is inherited by the child (checked: a child
  `powershell` reported `ProcessorAffinity` 4095). A process already running is pinned with
  `(Get-Process -Id <pid>).ProcessorAffinity = 0xFFF`. The `<exe>` path resolves against the directory the command
  is typed in, not against `/d`.
- `load_measure.ps1` does not pin anything (it only raises the world to High priority). Whether to pin a ladder is
  a per-run choice, not measured: the probe's up-to-eight worker threads would share the same logical processors.

