"""Rules judging HOW a delete's target is written (a literal, fully-qualified path, not a variable,
substitution, home-dir reference or an unsafe wildcard). WHERE a delete may land is a write question,
judged by rules/write (a delete is a write to the filesystem too)."""
