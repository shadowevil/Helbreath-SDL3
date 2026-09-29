"""Which rule ids deny. Every other id is log-only: its hits are recorded in build/hooks/hits.jsonl
and nothing is printed. Enforcing an id is the user's call, made the same way every time
(~/.claude/skills/rule-hook-agent/SKILL.md Step 3); an agent never widens this set."""
MODE = "log-only"

# Rule ids that deny (see decide()). Enforcing is the user's call: W2 and W3 by the user, 2026-09-28.
ENFORCE = frozenset({"W2", "W3"})
