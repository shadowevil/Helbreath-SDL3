"""Rule modules, grouped by the action a tool call performs:

    write/      where a write lands (W3) and, for C++ under src/, what it says (write/cpp/, C1-C21)
    delete/     how a delete's target is written (W2)
    execute/    what a command runs (W1)
    dispatch/   who may spawn an agent (W5)

An entry point classifies a call into its action(s) and runs those modules. A new rule is a new
module in its action's directory plus one line in the entry point's RULE_MODULES - or, for a C++
rule, one line in write/cpp/__init__.py. Kept import-free: importing one action must not load them all."""
