# bugs

Known defects that are not being fixed right now. One file per bug, `NNNN-short-slug.md`, numbered
in the order they were logged so a reference like "bug 0001" is stable.

**Superseded by tickets (2026-09-29).** Findings are filed as tickets (`CLAUDE.md`, "findings";
`.claude/docs/tickets.md`); this folder is the 2026-09 log from before the ticket system and takes no new
files. Each file below carries a one-line status at the top (2026-10-29, HB-0773): fixed, open or unknown.
An open or unknown one is worth a ticket when someone next touches that area.

Originally: the place a finding went when it was real, reproducible and worth fixing, but the current
work was something else (log it when confirmed, not suspected, not being fixed in the current change set).

**Each file carries**, at minimum:

- what happens, and what should happen instead;
- how to reproduce it, concretely enough that someone can follow it;
- where it lives - file and line, or the subsystem, if that is known;
- what is NOT known, stated as unknown rather than guessed.

A fixed bug keeps its file only as history, marked FIXED at the top with its evidence; the status line is what a
reader trusts, because a file that stays after the fix would otherwise be believed.
