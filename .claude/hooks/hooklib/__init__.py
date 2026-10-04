"""Shared library for the project hooks (std_guard.py, shell_guard.py, agent_guard.py). Stdlib only,
split by concern:

    output.py       the hit log (build/hooks/hits.jsonl) and the PreToolUse deny JSON
    policy.py       ENFORCE - which rule ids deny
    paths.py        the project root, the allow-list, and where a Windows path really lands
    shell.py        command segmentation and tokenizing, and every delete's raw targets
    cpp_source.py   the C++ lexer, Source, the rule registry and evaluate()
    py_source.py    the Python lexer-light helpers: masking, call arguments (rule A1)
    runner.py       the one PreToolUse flow every entry point shares
    fixtures.py     self-test fixtures shared by several rule modules
    selftest.py     the `--self-test` collector

Nothing here holds a rule; rules live in rules/<action>/."""
