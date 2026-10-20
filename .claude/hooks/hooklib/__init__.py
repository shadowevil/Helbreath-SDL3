"""Shared library for the project hook (std_guard.py). Stdlib only, split by concern:

    output.py       the hit log (build/hooks/hits.jsonl) and the PreToolUse deny JSON
    policy.py       ENFORCE - which rule ids deny (none)
    cpp_source.py   the C++ lexer and Source (LK1 reads changed lines through it)
    py_source.py    the Python lexer-light helpers the waiver parser uses
    lang_keys.py    lang.json ids read from general.hba through hbacli, cached (LK1)
    waiver.py       the waiver parser (`lang-ok`)
    runner.py       the one PreToolUse flow the entry point uses
    selftest.py     the `--self-test` collector

Nothing here holds a rule; the rule lives in rules/write/."""
