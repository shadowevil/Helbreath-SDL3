"""build_status.py - is a build running? One line of JSON, always exit 0 (user brief 2026-10-20).

Replaces ad-hoc "Get-Process MSBuild,cl" checks, which exit 1 when nothing matches and make the whole
command look failed.

    python src/tools/scripts/build_status.py

Output: {"building":bool,"processes":[{"name","pid","cpu_s","build_dir"}]}
build_dir is the "...\\build\\..." folder named on the process command line, when it names one.
Stdlib only (ctypes: Toolhelp snapshot, GetProcessTimes, NtQueryInformationProcess).
"""

import argparse
import ctypes
import json
import re
import sys
from ctypes import wintypes

BUILD_TOOLS = ("msbuild.exe", "cl.exe", "link.exe", "lib.exe")
BUILD_DIR_PATTERN = re.compile(r'([A-Za-z]:\\[^"\s]*?\\build\\[^"\s\\]+\\[^"\s\\]+\\[^"\s\\]+)', re.IGNORECASE)

TH32CS_SNAPPROCESS = 0x00000002
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_COMMAND_LINE_INFORMATION = 60  # NtQueryInformationProcess class: UNICODE_STRING command line
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
FILETIME_TICKS_PER_SECOND = 10_000_000
CPU_DECIMALS = 1
STATUS_BUFFER_TOO_SMALL = (0xC0000023, 0xC0000004, 0x80000005)


class PROCESSENTRY32W(ctypes.Structure):
	_fields_ = [
		("dwSize", wintypes.DWORD),
		("cntUsage", wintypes.DWORD),
		("th32ProcessID", wintypes.DWORD),
		("th32DefaultHeapID", ctypes.c_void_p),
		("th32ModuleID", wintypes.DWORD),
		("cntThreads", wintypes.DWORD),
		("th32ParentProcessID", wintypes.DWORD),
		("pcPriClassBase", wintypes.LONG),
		("dwFlags", wintypes.DWORD),
		("szExeFile", wintypes.WCHAR * 260),
	]


def _filetime_seconds(ft: wintypes.FILETIME) -> float:
	return ((ft.dwHighDateTime << 32) | ft.dwLowDateTime) / FILETIME_TICKS_PER_SECOND


def _list_build_processes(kernel32):
	snapshot = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
	if snapshot in (None, INVALID_HANDLE_VALUE):
		return []
	found = []
	try:
		entry = PROCESSENTRY32W()
		entry.dwSize = ctypes.sizeof(PROCESSENTRY32W)
		more = kernel32.Process32FirstW(snapshot, ctypes.byref(entry))
		while more:
			if entry.szExeFile.lower() in BUILD_TOOLS:
				found.append((entry.szExeFile, int(entry.th32ProcessID)))
			more = kernel32.Process32NextW(snapshot, ctypes.byref(entry))
	finally:
		kernel32.CloseHandle(snapshot)
	return found


def _cpu_seconds(kernel32, handle) -> float:
	created, exited, kernel, user = (wintypes.FILETIME() for _ in range(4))
	ok = kernel32.GetProcessTimes(handle, ctypes.byref(created), ctypes.byref(exited), ctypes.byref(kernel), ctypes.byref(user))
	if not ok:
		return 0
	return round(_filetime_seconds(kernel) + _filetime_seconds(user), CPU_DECIMALS)


def _command_line(ntdll, handle):
	size = wintypes.ULONG(0)
	status = ntdll.NtQueryInformationProcess(handle, PROCESS_COMMAND_LINE_INFORMATION, None, 0, ctypes.byref(size))
	if (status & 0xFFFFFFFF) not in STATUS_BUFFER_TOO_SMALL or size.value == 0:
		return None
	buffer = ctypes.create_string_buffer(size.value)
	status = ntdll.NtQueryInformationProcess(handle, PROCESS_COMMAND_LINE_INFORMATION, buffer, size.value, ctypes.byref(size))
	if status != 0:
		return None
	# UNICODE_STRING { USHORT Length; USHORT MaximumLength; PWSTR Buffer } (Buffer points into our buffer)
	length = int.from_bytes(buffer.raw[0:2], "little")
	pointer_offset = 8  # x64 alignment after the two USHORTs
	pointer = int.from_bytes(buffer.raw[pointer_offset:pointer_offset + 8], "little")
	base = ctypes.addressof(buffer)
	if length == 0 or pointer < base or pointer + length > base + size.value:
		return None
	return ctypes.wstring_at(pointer, length // 2)


def collect():
	kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
	ntdll = ctypes.WinDLL("ntdll")
	kernel32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
	kernel32.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
	kernel32.Process32FirstW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
	kernel32.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
	kernel32.OpenProcess.restype = wintypes.HANDLE
	kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
	kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
	kernel32.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
	ntdll.NtQueryInformationProcess.argtypes = [wintypes.HANDLE, wintypes.ULONG, ctypes.c_void_p, wintypes.ULONG, ctypes.POINTER(wintypes.ULONG)]
	ntdll.NtQueryInformationProcess.restype = ctypes.c_long

	result = []
	for name, pid in _list_build_processes(kernel32):
		cpu = 0
		build_dir = None
		handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
		if handle:
			try:
				cpu = _cpu_seconds(kernel32, handle)
				command_line = _command_line(ntdll, handle)
				if command_line:
					match = BUILD_DIR_PATTERN.search(command_line)
					if match:
						build_dir = match.group(1)
			finally:
				kernel32.CloseHandle(handle)
		result.append({"name": name, "pid": pid, "cpu_s": cpu, "build_dir": build_dir})
	return result


def main() -> int:
	argparse.ArgumentParser(description="Print one line of JSON: is MSBuild / cl / link / lib running? Always exits 0.").parse_args()
	try:
		found = collect()
	except Exception:
		found = []
	print(json.dumps({"building": len(found) > 0, "processes": found}, separators=(",", ":")))
	return 0


if __name__ == "__main__":
	sys.exit(main())
