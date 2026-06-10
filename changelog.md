## Safety systems: pre-change file backups, restricted git access, and this changelog

- Added a safety backup system: every file is now backed up before being changed and
  kept until the change is verified working, with one-command restore if something
  goes wrong.
- Git is now writer-protected: the assistant can only read project history; all
  commits and pushes are made by the developer.
- Created this changelog: plain-language notes of every change, appended while work
  is uncommitted and started fresh after each commit.

Summary: guard rails for day-to-day development - backups, restricted git access, and
a running plain-language record of all pending changes. (2026-06-10)

---
