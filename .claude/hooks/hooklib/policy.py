"""Which rule ids deny. Every id is log-only: its hits are recorded in build/hooks/hits.jsonl and nothing is
printed. Enforcing an id is the user's call; an agent never widens this set."""
MODE = "log-only"

# Empty since HB-0703 (2026-10-20): the global guards in ~/.claude/hooks enforce (write_guard.py: writes outside the
# project, deletes); the project's only rule, LK1, is log-only.
ENFORCE = frozenset()
