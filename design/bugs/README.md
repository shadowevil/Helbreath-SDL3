# bugs

Known defects that are not being fixed right now. One file per bug, `NNNN-short-slug.md`, numbered
in the order they were logged so a reference like "bug 0001" is stable.

This is not a tracker with states and owners - chat is still the only channel (`CLAUDE.md`,
"findings"). It is the place a finding goes when it is real, reproducible and worth fixing, but the
current work is something else. The alternative is a report in chat that scrolls away.

**Log a bug here when** it is confirmed (not suspected), it is not being fixed in the current change
set, and someone would want to find it later. A defect being fixed immediately does not need a file -
it needs a fix and a changelog line.

**Each file carries**, at minimum:

- what happens, and what should happen instead;
- how to reproduce it, concretely enough that someone can follow it;
- where it lives - file and line, or the subsystem, if that is known;
- what is NOT known, stated as unknown rather than guessed.

Delete the file when the bug is fixed; the changelog and `git log` carry the record from then on.
A file that stays after the fix is worse than no file, because the next reader believes it.
