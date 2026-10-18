"""PreToolUse Write|Edit|MultiEdit|NotebookEdit. Every one of these tools is a write, so the call runs
the rules in rules/write/: the C++ coding standards (rules/write/cpp/, C1-C21, C++ under src/ only,
Write/Edit/MultiEdit), W3 (every write stays inside the project root; all four tools, any path) and
S1q/S1n (the database layer builds no SQL text and calls no native client: lean on Schemata) and
A1c/A1b/A1d (art scaling is nearest neighbour or a sharp resample: client linear sampling, Python resizes) and
P1d/P1k (every popup has a button: a src/client popup with no kit-button call, a keystroke-prompt lang key) and
P2h/P2m/P2p/P2o (every popup sits dead centre of the window: a view-height placement, hand-rolled centring math, a
normal-tier popup with no is_popup() override, an is_popup() opt-out) and
F1f/F1p/F1s/F1r/F1u/F1e/F1d (the Visual Studio filter layout of a .vcxproj.filters: sub-families in sub-filters, entry points at the root) and
WK1e/WK1l/WK1c (every database magic value goes to the wiki: a shared game enumerator with an explicit value, a migration code legend, a coded-name integer column) and
PT1 (player-seen text describes the feature as implemented: a localization literal that says a feature is missing) and
LK1c/LK1k (no raw keys: a src/client lang id that is not in lang.json).

Hits go to build/hooks/hits.jsonl. Only an id in hooklib/policy.py ENFORCE ({"W2", "W3"}) denies, by
printing one PreToolUse decision merging every rule's reason; any error allows the call.

    python -I -S .claude/hooks/std_guard.py --self-test     (runs every rule module's self-test)
"""
import os
import sys

# python -I leaves the script's own directory off sys.path; hooklib/ and rules/ import from it
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

ACTIONS_FOR_TOOL = {"Write": ("write",), "Edit": ("write",), "MultiEdit": ("write",), "NotebookEdit": ("write",)}


def main():
    try:
        from hooklib import runner
        from rules.write import cpp
        from rules.write import a1_sharp_scaling
        from rules.write import f1_vs_filters
        from rules.write import lk1_lang_keys
        from rules.write import pt1_player_text
        from rules.write import wk1_database_values
        from rules.write import p1_popup_buttons
        from rules.write import p2_popup_centre
        from rules.write import s1_schemata_gap
        from rules.write import w3_outside_root
        runner.main(ACTIONS_FOR_TOOL, {"write": (cpp, w3_outside_root, s1_schemata_gap, a1_sharp_scaling,
                                      p1_popup_buttons, p2_popup_centre, f1_vs_filters,
                                      wk1_database_values, pt1_player_text, lk1_lang_keys)})
    except SystemExit:
        raise
    except BaseException:
        pass  # a broken rule library must never block, print or fail a tool call
    sys.exit(0)


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        from hooklib import selftest
        sys.exit(selftest.main())
    main()
