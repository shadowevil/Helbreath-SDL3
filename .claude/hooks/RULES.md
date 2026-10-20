# hook rules

> **2026-10-20 (HB-0703): the project now runs ONE hook rule, LK1 (LK1c, LK1k: a lang key without a `lang.json`
> entry), log-only.** User: "Remove [local W2], duplicate of global W2 rule", "[W3] Retire now", and "The read only
> hooks that are local we can scrap except for lang key without a lang.json". W2 (deletes) and W3 (writes outside the
> project) are enforced by the global write guard (`~/.claude/hooks/write_guard.py`); W1, W5, G1, D1, every C rule, A1,
> F1, P1, P2, PT1, S1 and WK1 were retired, their modules and the shell and agent entry points deleted. Everything below
> is history; each retired section keeps its heading and number because they are cited elsewhere.

One section per rule the user has stated, whether or not a hook can check it. Each rule's text in its
owning doc points here by id.

## the framework

Hooks are separate files grouped by action (user standard, 2026-09-28): thin entry points, a shared
library by concern, and one module per rule under `rules/<action>/`, each module carrying its own
self-test cases. Split out of the one-file `hb_hooks.py` on 2026-09-29 as a pure move: same logic,
messages, rule ids and `ENFORCE`; replay counts, self-test total and deny output byte-identical.

    .claude/hooks/
      std_guard.py        PreToolUse Write|Edit|MultiEdit|NotebookEdit  -> action write (the only entry point)
      hooklib/            output.py      hit log (build/hooks/hits.jsonl), the deny JSON, excerpt()
                          policy.py      ENFORCE (empty)
                          cpp_source.py  C++ lexer and Source (LK1 reads changed lines through it)
                          py_source.py   Python lexer-light helpers the waiver parser uses
                          lang_keys.py   lang.json ids read from general.hba through hbacli, cached (LK1, sect. 35)
                          waiver.py      the waiver parser: `lang-ok` (sect. 35)
                          runner.py      the PreToolUse flow
                          selftest.py    the `--self-test` collector
      rules/write/        lk1_lang_keys.py (LK1c, LK1k)

Removed by HB-0703 (2026-10-20), kept below as history only: shell_guard.py, agent_guard.py, replay.py,
replay_dump.py, analyze_dump.py, audit_filters.py, hooklib/{shell,nested,paths,fixtures}.py, and every module under
rules/delete, rules/dispatch, rules/execute, rules/read, rules/write/cpp and the other rules/write modules. The
offline tools went because each was built around the retired rules; LK1 is measured by its own self-test and, at build
time, by `src/tools/scripts/check_lang_keys.py`.

| sect. | ids | module |
| --- | --- | --- |
| 1 | C1n, C1d | retired 2026-10-20 (HB-0703) |
| 2 | C2 | retired 2026-10-20 (HB-0703) |
| 3 | C3 | retired 2026-10-20 (HB-0703) |
| 4 | C4 | retired 2026-10-20 (HB-0703) |
| 5 | C5p, C5i | retired 2026-10-20 (HB-0703) |
| 7 | C7h, C7c | retired 2026-10-20 (HB-0703) |
| 8 | C8 | retired 2026-10-20 (HB-0703) |
| 10 | C10r, C10b | retired 2026-10-20 (HB-0703) |
| 11 | C11 | retired 2026-10-20 (HB-0703) |
| 12 | C12 | retired 2026-10-20 (HB-0703) |
| 15 | C15 | retired 2026-10-20 (HB-0703) |
| 16 | C16 | retired 2026-10-20 (HB-0703) |
| 17 | C17 | retired 2026-10-20 (HB-0703) |
| 18 | C18s, C18w | retired 2026-10-20 (HB-0703) |
| 21 | C21 | retired 2026-10-20 (HB-0703) |
| 23 | W1 | retired 2026-10-20 (HB-0703) |
| 24 | W2 | retired 2026-10-20 (HB-0703) |
| 25 | W3, W3-unresolved | retired 2026-10-20 (HB-0703) |
| 26 | W5 | retired 2026-10-20 (HB-0703) |
| 27 | S1q, S1n | retired 2026-10-20 (HB-0703) |
| 28 | A1c, A1b, A1d | retired 2026-10-20 (HB-0703) |
| 29 | P1d, P1k | retired 2026-10-20 (HB-0703) |
| 30 | P2h, P2m, P2p, P2o | retired 2026-10-20 (HB-0703) |
| 31 | G1 | retired 2026-10-20 (HB-0703) |
| 32 | F1f, F1p, F1s, F1r, F1u, F1e, F1d | retired 2026-10-20 (HB-0703) |
| 33 | WK1e, WK1l, WK1c | retired 2026-10-20 (HB-0703) |
| 34 | PT1 | retired 2026-10-20 (HB-0703) |
| 35 | LK1c, LK1k | `rules/write/lk1_lang_keys.py` |

- Entry points: each is wired in `.claude/settings.json` as
  `python -I -S "$CLAUDE_PROJECT_DIR/.claude/hooks/<entry>.py"`, so a git worktree runs its own copy,
  with a 10 s timeout. `-I` leaves the script's own directory off `sys.path`, so each entry puts it
  back before importing `hooklib`/`rules`. An entry classifies the call into its action(s)
  (`ACTIONS_FOR_TOOL`) and names each action's rule modules; `hooklib/runner.py` runs them, logs every
  hit, and prints one deny merging every module's reason (`combine_deny`: a PreToolUse hook returns
  one decision, so two rules denying one call are joined, never one overwriting the other). It
  catches every error itself (an error allows the call) and always exits 0. Each module is isolated
  (`runner.isolated`, `runner.decide_all`, 2026-09-29): one that raises in `evaluate_*` yields no
  findings and one that raises in `decide` or `log_rows` is skipped, so a broken log-only rule can never turn
  another module's enforced deny (W2, W3) into an allow. Each raise leaves one ASCII breadcrumb row in
  `build/hooks/hits.jsonl` (`"rule": "hook-error"`, `"mode": "error"`, sample `<module> <phase> <exception
  type>`, never the message; `output.breadcrumb`, which cannot itself raise), so a broken rule is seen. A C rule
  that raises inside `cpp_source.evaluate` leaves one too (`cpp_source.rule_<id> evaluate <type>`) and the rules
  after it still run. Identical breadcrumbs are capped: a row already `BREADCRUMB_REPEAT_MAX` (5) times in the
  last `BREADCRUMB_TAIL_BYTES` (16 KB) of the log is not written again, so a rule that raises on every call
  cannot flood the log.
- A rule module offers `evaluate_tool(event)` and/or `evaluate_shell(event)` (each returns `[]` for an
  event it does not judge), `log_rows(...)`, `decide(...)` and `run_self_test()`, and each sees only
  its own hits. The C++ rules register with `@rule` in `hooklib/cpp_source.RULES`;
  `rules/write/cpp/__init__.py` imports them in section order (the order hits are logged and a deny
  is worded) and reads, lexes and diffs the file once per call for all of them.
- A new rule is a new module in its action's directory plus one line in its entry point's rule table
  (a C++ rule: one line in `rules/write/cpp/__init__.py`). A new action is a new `rules/` directory
  and a new `ACTIONS_FOR_TOOL` entry.
- The deny path: `ENFORCE` (`hooklib/policy.py`) is EMPTY since 2026-10-20 (HB-0703: W2 and W3 moved to the global write guard; it was `{"W2", "W3"}`), the user's call (2026-09-28). A
  hit whose id is in it makes the module's `decide()` build a PreToolUse `permissionDecision: "deny"`
  as ASCII JSON, naming the rule, its first line (or command excerpt) and the fix. Every other id is
  log-only and prints nothing. The self-test proves an enforced id denies and a log-only id does not,
  for both the C++ path and the shell path.
- `--self-test` on any entry point (`python -I -S .claude/hooks/std_guard.py --self-test`) runs every
  rule module's own cases and checks, then the few that span modules (every message ASCII, `ENFORCE`
  holds only the user's ids, one call's C++ and W2 denies merged). 607 cases, 0 failures (2026-09-29); 789 with
  sect. 28's A1 module (182 cases), 0 failures (2026-10-03); 845 with sect. 29's P1 module (56 cases), 0 failures
  (2026-10-03); 948 with sect. 30's P2 module (103 cases), 0 failures (2026-10-05); 997 with the shared waiver parser's cases (+49: P1 17, A1 23, P2 9),
  0 failures (2026-10-05); 1072 with the review lows (+75: the waiver module's own 43, A1 22, P1 6, P2 4), 0 failures (2026-10-05);
  1251 with HB-0172 and HB-0353 (+179: the excerpt module's 105, W2's single-quote and quote-trust cases 73, A1's many-hits timing 1), 0 failures (2026-10-06; 1220 before the review fixes);
  1365 with sect. 31's G1 module (+114), then 1391 with the round-2 quote fixes (+26: W2's 10 Bash and 4 PowerShell
  cases, 9 `single_quotes_trusted` assertions, 3 timing shapes), 0 failures except HB-0371 (the A1 timing case
  `A1 shell took too long on 20000 unclosed resize calls`, limit 2.0 s, took 1.3-3.0 s and failed intermittently);
  1536 with round 4 (HB-0371, HB-0372, HB-0373 item 1; +145: W2 198 -> 278, G1 114 -> 179), then 1588 with the
  round-4 review fixes (+52: W2 304, G1 205), then 1696 with nested shell code (+108: W2 405, W3 210), 0 failures
  in 10 of 10 full runs each time on a quiet machine (2026-10-06; timing-only misses under load: sect. 24); 2002 with
  round 5 (HB-0373; +306 since 1696, of which +134 this round: W2 405 -> 517, W3 210 -> 232), then 2034 with the round-5 review fixes (W2 538, W3 243), 0 failures (2026-10-14). HB-0371 is fixed by making the check cheaper, not by moving the bound: the time was all in
  `shlex.split`, which builds a word one character at a time (`self.token = self.token + c`, quadratic in the word's
  length), and A1 tokenized the case's one 200 KB word twice. `hooklib.shell.word_spans` reads the same words in one
  linear pass (sect. 24 "round 4"), and the case now takes 0.14-0.20 s (20 runs, median 0.15 s) against the unchanged
  2.0 s bound, where live took 1.42-2.23 s (10 runs, median 1.97 s);
  the rules figure it prints is the C++ ids plus W1 and W2 (plus W3 until HB-0703: 2454 cases / 23 rules before, 2234 / 22 after HB-0703 and HB-0704 with the review fixes, 0 failures; 2026-10-20). Since the LK1-only cut (HB-0703, 2026-10-20) the collector runs LK1, the waiver and the framework checks only: 202 cases / 2 rules, 0 failures. Everything above in this bullet is history. Sect. 33's WK1 module adds 99
  cases and sect. 34's PT1 module 147 (2058 -> 2304 on the round-6 stage, 0 failures; 2026-10-14).
- `replay.py`: runs the same rule modules over past transcripts (`--pre-move` adds the
  `repos4-Helbreath` history; `--show <id> --sample N` prints hits, including `--show W1`,
  `--show W2`, `--show W5`, `--show S1q`, `--show S1n`, `--show A1c`, `--show A1b`, `--show A1d`, `--show P1d`, `--show P1k`, `--show P2h`, `--show P2m`, `--show P2p`, `--show P2o`, `--show WK1e` (also WK1l, WK1c), `--show PT1`, `--show LK1c` / `--show LK1k` (all key uses; `-missing` for those whose id is absent from lang.json today) and `--show G1`; G1 reads paths against the recorded cwd and takes `--project-root`).
- **`output.excerpt(s)`** (HB-0353, 2026-10-06) is the text of every logged sample and every deny's command excerpt:
  the first `EXCERPT_MAX` (160) characters of `s` with each whitespace run collapsed to one space. It used to
  normalise the WHOLE string per hit, so a 200 KB one-line command with thousands of hits (every A1 hit on a line
  of 3,000-4,000 `python -c` scripts) was quadratic: 4,000 hits on a 212 KB line took about 4-5 s, near the
  10 s hook timeout (which fails open). It now normalises only a slice of the first `EXCERPT_MAX *
  EXCERPT_SLICE_FACTOR` (4) raw characters, doubling the slice (up to `EXCERPT_SCAN_MAX`, 64 x `EXCERPT_MAX`) only
  while it holds fewer than `EXCERPT_MAX` normalised characters. The normalised slice is always a prefix of the
  normalised whole, so the text is identical to the old result for every string except one whose first
  `EXCERPT_SCAN_MAX` (10,240) raw characters are almost all whitespace. Self-test (`output.run_self_test`, 105
  cases): 102 strings (empty, blank, runs, the slice edge inside a whitespace run, exactly 160, 640 and 641
  characters, whitespace-heavy up to the scan bound, 60 seeded random) compared with the whole-string result, a
  collapse check, a cap check, and 4,000 excerpts of a 203 KB line inside 0.5 s (the old version: about 3 s);
  `a1_sharp_scaling.run_self_test` adds the same shape end to end, 4,000 A1 hits on a 212 KB line inside 2 s
  (old: about 4-5 s, now about 0.3-0.4 s).
- Hits are appended to `build/hooks/hits.jsonl`, resolved from `hooklib/output.py`'s own location, so a
  copy of the tree elsewhere logs under its own grandparent, never here. The file rotates to `.1` at
  5 MB.
- Scope: C++ (`.h .hpp .hh .inl .cpp .cc .cxx`) under
  `src/{client,server,shared,loginserver,tools,schema}/` (`schema` is the `hb_schema` library, added
  2026-09-29: see sect. 27). Never `external/`, `reference/`, `working/`, `build/` or `.backups/`.
- A rule reports only the lines the write CHANGES: live, the file after the write is diffed against the
  file on disk. An edit is judged on what it adds, never on what the file already held.
  The diff is bounded (`diff_cost`, `DIFF_EXACT_MAX`, `DIFF_SPAN_MAX_LINES` in `hooklib/cpp_source.py`; sect. 27):
  past the bound only the parts that cannot be diffed cheaply count as changed (an over-report, never a miss),
  which keeps every shape tried, the timed self-test shapes and the reviewer's, well under the hook timeout;
  the two diffs of one call (S1 and the C rules) are computed once.
- Offline (replay), an Edit is judged on its `new_string` diffed against its `old_string`. The rules that
  need the whole file (C5p, C18w) then see Writes only, and C7c sees file scope only when the snippet
  shows it.
- Cost: a live Edit on the largest file (`world_runtime.cpp`, 16k lines) took about 120 ms when first measured and
  309 ms with all 20 rules (C21 alone: 17 ms, 2026-09-28), plus interpreter start-up. After the split
  (2026-09-29, `world_runtime.cpp` now 11.5k lines, median of 30 wall-clock runs including start-up): a
  large Edit or Write 203-206 ms, +2 ms over the monolith (loading ~25 small modules instead of one);
  a typical Bash call 78 ms (-3 ms) and an Agent call 45 ms (-34 ms), since those entries no longer
  load the C++ rules.
- Enforcing is the user's call (SKILL.md Step 3). Rules that allow an argued exception (C4, C8, C15, C16)
  need a waiver design before any of them can deny.

Measured 2026-09-28. Replay: 4,994 Write/Edit calls, 3,289 of them on C++ under `src/`, all from the
pre-move history (at the time the new path held no C++ writes; it held 339 by the C21 replay). Census: all 331 current source files, judged
as whole-file Writes. The false-positive (FP) figures are hand judgments of random samples against the
rule's own words.

## 1. indentation means scope - C1n, C1d (class c)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"indent when we first enter the scope"; "Avoid double indenting" (formatting-and-naming.md sect. 2).

- C1n: the first line inside a namespace brace is not indented past the `namespace` line.
  - Replay: 93 calls, 123 lines, 14 of 14 sampled real. Census: 324 of 331 files.
  - The whole codebase still uses the old unindented style, so live, this also fires on edits that
    match the surrounding style. Not enforceable before a re-indent pass.
- C1d: the line after a `{` sits two or more tabs deeper.
  - Replay: 0. Census: 0.
- Only the line after an opening is checked. The full rule needs a formatter:
  `clang-format --dry-run -Werror` with `NamespaceIndentation: All`, `UseTab: Always` and
  `BreakBeforeBraces: Allman`. No `.clang-format` exists yet.

## 2. short comments - C2 (class b)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"Comments need to be short and sweet and concise" (code-structure.md sect. 7).

- Fires on a run of 3 or more comment lines (`//`, or a `/* */` spanning 3+ lines). Section dividers
  (`//====`) are exempt, so the sect. 7 divider block passes.
- Replay: 2,110 calls (64% of all C++ writes), 3,301 runs, 25 of 25 sampled real.
- Census: 276 of 331 files, 4,411 runs.
- Real hits, at very high volume. Enforcing it changes how every agent writes.

## 3. constant placement - C3 (class c)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"scoped to the header file if possible as private const variables" (formatting-and-naming.md sect. 3).

- C3 checks the ".cpp" half: a `constexpr` variable anywhere in a `.cpp`, or a file-scope or
  namespace-scope `const` with an initializer.
- Replay: 176 calls, 696 lines, 14 of 14 sampled real.
- Two questions need usage analysis across the tree (checker): whether a header constant is used by one
  class only (so it should be `private static constexpr`), and whether it sits at the top of its header.

## 4. types and class state in headers - C4 (class c)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"Structs and general class variables need to live in the header file" (code-structure.md sect. 4).

- C4: a `struct`, `class` or `union` defined in a `.cpp`.
- Replay: 20 calls, 52 lines, 14 of 14 sampled real (tool `main.cpp`s included).
- The rule allows "an exception argued at the site", so it needs a waiver before it can deny.
- File-scope mutable state in a `.cpp` is left to the checker.

## 5. pragma first, includes at the top - C5p, C5i (class b)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"All includes should be at the top pragma's come first" (code-structure.md sect. 4).

- C5p: a header Write whose first code line is not `#pragma once`. Leading comments are allowed.
  - Replay: 0. Census: 0.
- C5i: an `#include` below any non-preprocessor code. `#if`/`#ifdef` blocks at the top are fine.
  - Replay: 0. Census: 1 file, 9 lines (`spell_player.cpp`, includes below an anonymous namespace), real.

## 6. aggregate headers (class d)

"create a parent header file which holds all of those potentially used derived class header" (sect. 4).

- Needs the family structure of the tree. Checker: flag a translation unit that includes 3+ headers of
  one family (a shared name prefix or one subdirectory).

## 7. using namespace - C7h, C7c (class b)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"only in CPP files and ideally only inside the function that uses them" (code-structure.md sect. 4).

- C7h: any `using namespace` in a header.
  - Replay: 0. Census: 0.
- C7c: a `using namespace` in a `.cpp` outside a function body.
  - Replay: 4 of 4 real (`load_probe`). Census: 2 of 2 real.
- Using-declarations (`using std::string;`) and aliases are not flagged.

## 8. anonymous namespaces - C8 (class b, advisory)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"This should be used VERY sparingly" (code-structure.md sect. 8).

- Replay: 38 calls, all real anonymous namespaces. Census: 118 files.
- Whether a given one is justified is a judgment call, so this stays log-only: a count to watch, not a
  gate.

## 9. Visual Studio filters (class d; the checkable part is sect. 32)

"The only files that should not be filtered are the entry point file" (project-organization.md sect. 16).

- Nothing in a C++ write shows it. Checker: every `.vcxproj` has a `.vcxproj.filters`, and every
  `ClCompile`/`ClInclude` except `main.cpp` has a `<Filter>` rooted in helbreath, engine, window or
  application.
- Today: every project carries a filters file. The family, sub-filter and entry-point layout is sect. 32 (F1f F1p F1s
  F1r F1u F1e F1d); what stays here as class d is a filter NAME saying what its files do.

## 10. no large switches - C10r, C10b (class c)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"deferring to a properly named function. Enums should be used instead of raw values" (code-structure.md
sect. 9).

- C10r: a numeric `case` label.
  - Replay: 0. Census: 3 of 3 real (`account_create_screen.cpp`).
  - Char labels were dropped: all 14 first-cut hits were text escapers (`case '\n':`), where no enum is
    possible.
  - A switch on an int whose labels are named constants is not visible to a regex.
- C10b: in a switch with 4 or more labels, a case body of more than 2 statements (braces, `break` and
  `[[fallthrough]]` not counted).
  - Replay: 11 calls, 28 cases, 14 of 14 sampled real (for example `database.cpp` `case ...::blob:`).
  - Needs the whole switch in view.

## 11. initialized, no unused - C11 (class c)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"Any variable declared needs to be set to the default or our default value" (formatting-and-naming.md
sect. 3).

- C11: a fundamental, fixed-width, Win32 or pointer declaration, or a `std::array` of those, with no
  initializer. Class types are default-constructed and not flagged.
- Replay: 5 calls, 7 of 7 real.
- "No unused": better as compiler warnings. The build is at `/W4`; make C4189, C4101 and C4100 errors
  in `common.props`.

## 12. no magic numbers or values - C12 (class c, noisy)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"No magic numbers or values" (formatting-and-naming.md sect. 3).

- C12: a numeric literal other than 0, 1, 2 or 0.5. Not flagged: literals in `constexpr` and `const`
  declarations, in named field defaults and default arguments, in enumerators, and in `case` labels.
- Replay: 93 calls, 334 lines. Of 25 sampled, 7 are real production literals and 18 are self-test or
  fixture data (`check(f(40) == 60, ...)`).
- The FP rate depends on a ruling the user has not made: is test data exempt?
- Not recommended for enforcement. Better home: clang-tidy `readability-magic-numbers`.

## 13. one function, not duplicated lambdas (class d)

"we could create a single function to use in both places" (code-structure.md sect. 8).

- Checker: hash normalized lambda bodies of 3+ lines across the tree; report any body that occurs twice.

## 14. no pass-through functions (class d)

"a function that passes another function is frowned upon without clear reason" (code-structure.md sect.
10).

- Checker: a function whose whole body is one `return f(args);` or `f(args);` with args equal to its
  params. `const` member getters are exempt.

## 15. std::string, no C strings - C15 (class b)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"raw char* or char arrays are not desired" (code-structure.md sect. 8).

- C15 flags `char*`/`const char*`, a `char name[N]`, and calls to the C string family (strcpy, strlen,
  sprintf, atoi, strtol and the rest).
- Not flagged: `main`/`WinMain` argv, `what()`, `reinterpret_cast<const char*>` for byte I/O, and
  `unsigned char*`.
- Replay: 55 calls, 123 lines, 16 of 16 sampled real.
- A required C-callback signature is an argued exception and needs a waiver before C15 can deny.

## 16. no anonymous C-style structs - C16 (class b)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"Modern C++ is desired" (code-structure.md sect. 8).

- C16: `typedef struct|union`, or an unnamed `struct {` / `union {`.
- Replay: 0. Census: 1 hit, `stb_config.h` `typedef struct colr_vertex`. That one is kept verbatim for
  stb interop and argued in its comment: an FP on intent.

## 17. no raw arrays - C17 (class b)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"raw `[]` arrays are not" (code-structure.md sect. 8).

- C17: an array declaration or an array parameter. Not flagged: subscripts, `delete[]`, structured
  bindings, lambdas and `main`'s argv.
- Replay: 14 calls, 28 lines, 16 of 16 sampled real.

## 18. fixed-width integers - C18s, C18w (class c)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"no project alias ... DWORD, WORD, BYTE are fine, but only in the scope of the Windows OS"
(code-structure.md sect. 8).

- C18s: `short` or `long`.
  - Replay: 12 calls, 35 lines, 16 of 16 real.
- C18w: DWORD, WORD, BYTE and similar Win32 types in a file that includes no Win32 header. Whole file
  only.
  - Replay: 0. Census: 0.
- "`int` where a size is meant" is a judgment call (class d).

## 19. header layout by use (class d)

"group functions together by uses" (code-structure.md sect. 4).

- A judgment of purpose. No mechanical check.

## 20. strings have one owner (class d)

"If the server must own it, it should be sent via cache. If the client must own it. It should be in a
localization file" (CLAUDE.md, localization).

- Checker, in part: the same string literal of 8+ characters in both `src/client` and `src/server`, and
  client literals that reach text-drawing calls other than through `lang::get`.

## 21. the true path on its own line - C21 (class b)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

"for one-line if statements, the true path should be on it's own line. Makes it easier to put a
breakpoint for only the true path instead of checking it over and over again."
(formatting-and-naming.md sect. 2, lines 70-74; CLAUDE.md "code (binding)", lines 137-139).

- C21: the body of an `if` / `else if` / `else` / `for` / `while` on the line that closes its header.
  The header's parens are matched across lines, so `if (a &&\n\tb) return;` is caught on its last line.
- A braced one-liner `if (x) { y; }` fires. The rule's purpose is a breakpoint on the true path alone,
  and a line breakpoint on that line also covers the condition. The user's words carve out no brace
  exception.
- Not flagged: a body on the next line, braced or not. Also `{` alone (K&R; placement is free, sect. 2)
  and an empty body (`;` or `{}`), which covers a do/while tail `} while (x);` and a spin loop.
  Comments, strings, preprocessor lines and macro continuation lines are skipped. So are lambdas, and a
  lambda inside a condition.
- Not covered: `do body; while (x);` on one line, `case x: return y;`, and a header whose `(` sits on
  the next line. An edit that touches any line of a multi-line header is judged on the whole statement.
- Self-test: 24 cases (11 must-fire, 13 must-not-fire) plus 2 snippet-edit checks. The file passes
  102 of 102.
- Replay: 0 hits on this project's path (488 calls, 339 C++). With `--pre-move`: 5 calls, 22 lines,
  4 files; 22 of 22 real (`if (term == "str") return ...;` chains, `else continue;`).
- Census: 102 lines in 22 of 332 files (client 44, server 21, shared 33, loginserver 0, tools 4).
  All 102 hand-checked real. 9 are braced one-liners. None are loops: 93 `if`, 8 `else if`, 1 `else`.
- Cost: 17 ms on `world_runtime.cpp` (15.8k lines).
- Better home for the tree-wide half: clang-format with `AllowShortIfStatementsOnASingleLine: Never`,
  `AllowShortLoopsOnASingleLine: false` and `AllowShortBlocksOnASingleLine: Never` in a pre-commit or
  build check, once a `.clang-format` exists (sect. 1). The hook covers what Claude writes.
- Enforce candidate: 0 false positives across 124 real lines. A 102-line sweep of the tree comes
  first, so that an edit near an old one-liner is not denied for a line it did not write.

## 22. bulk changes: script first, never skip the checks (class d)

"the agents should be testing if it is possible to save usage by using python scripts to make bulk
changes. But dryruns and reviews and tests are a must." (`team_workflow/3.3-bulk-changes-and-dispatch-discipline.md`).

- Not hookable. A hook sees one tool call at a time. It cannot see whether an agent considered a
  script, or whether it read the dry run. Nor can it tell whether a skipped script was right: the rule
  itself sends an unsafe pattern to hand edits.
- Proxies exist but check intent, not compliance, so none is built:
  - many Edits of one shape across files (a nudge, not a violation);
  - a `working/.claude-working/` script run without an earlier dry-run invocation (no flag convention
    exists to match);
  - no build or self-test after an apply (a Stop-hook transcript scan).
- No git or build check fits either: the commit shows the result, not the process. The check is the
  PM reading the agent's report, which must state whether a script was tried, the site count and what
  the checks showed.

## 23. the dev servers are the PM's - W1 (class b, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-09-28: "As the project manager why are other agents launching servers? They should request
a restart - unless it's because they are in their own worktree to which fair." Recorded in
`team_workflow/2-project-manager.md` ("is the only one who starts, stops or restarts the dev servers") and in each
`.claude/agents/*.md` ("The dev servers are the PM's").

- Hookable, in log-only mode. A PreToolUse hook on `Bash|PowerShell` sees the exact command text
  before it runs, and the two things the rule turns on - "is this a sub-agent" and "is it in its own
  worktree" - are both readable from the same event, no filesystem census needed.
- **Sub-agent detection**: the live PreToolUse hook input carries `agent_id` (and `agent_type`) only
  when the call happens inside a subagent - confirmed against the official hooks doc (`code.claude.com
  /docs/en/hooks`: "Present only when the hook fires inside a subagent call... These fields are absent
  for main session tool calls") and against this project's own transcripts: every subagent's
  Write/Edit hit already logged to `build/hooks/hits.jsonl` carries a non-null `agent` (136 of 136
  sampled), and a subagent's transcript record carries its own `agentId` while the SAME session's
  top-level (main-session) transcript records never have that key at all (checked directly against
  both `.jsonl` files, live). `evaluate_dev_server_event` treats `event.get("agent_id")` as the
  signal: falsy means the PM, who is always allowed.
- **Worktree detection**: `git rev-parse --git-common-dir` (shared; always the main repo's `.git`)
  differs from `--git-dir` (this checkout's own; under `.git/worktrees/<name>` for a linked worktree)
  only inside a linked worktree - standard git behaviour, confirmed in the main checkout here (both
  print `.git`) but not exercised against a live worktree, since creating one would have modified repo
  state outside the scratch copy this rule was staged in. `is_worktree_cwd()` runs both against the
  event's own `cwd` and fails open (assumes "not a worktree", i.e. still subject to the rule) on any
  git error, missing path or timeout.
- Detects: `dev_servers.ps1` actually run (not merely read by `grep`/`cat`/`Select-String`/...),
  `Stop-Process`/`taskkill` naming worldserver or loginserver, and `Start-Process`/a direct invocation
  under `bin/server/` of either `.exe`. Judges the command TEXT only; it never runs anything itself.
- Replay: 1,415 Bash/PowerShell calls, 1 hit - this session's own dry-run of `shell_guard.py`
  (piping a synthetic PreToolUse payload containing the literal text `dev_servers.ps1` into the hook
  to test it), a false positive by construction: the regex correctly saw the substring but the command
  was building test JSON, not invoking the supervisor. No real sub-agent dev-server call exists in the
  recorded history.
- Self-test: 16 cases (5 must-fire, 11 must-not-fire), covering the PM (no `agent_id`), an agent in its
  own worktree, the three `*_verify.ps1` scripts, reading `supervisor.log`/`.pid`, `Get-Process`
  (not `Stop-Process`), a `grep` over the script, a non-shell tool, and an empty command.
- Never in `ENFORCE`: not this hook's call, and the rule already reads as advisory ("request a
  restart") rather than a hard block.

## 24. delete by fully qualified path only - W2 (class b/c, enforced)

**Retired 2026-10-20 (HB-0703).** W2 is enforced by the global write guard (`~/.claude/hooks/write_guard.py`) (user, 2026-10-20: "Remove [local W2], duplicate of global W2 rule"). History below; the rule no longer runs from the project hooks.

User, 2026-09-28: "Can we make sure when we do `rm` commands we do fully qualified paths not
static-unresolvable targets?", refined the same day: "wildcards are allowed, but only for files.
Directories and paths up to the file need to be fully qualified." Recorded in `CLAUDE.md` and
`environment.md` sect. 1.4.

- Hookable. Every target of a typed `rm`/`rmdir`/`del`/`erase`/`rd`/`Remove-Item`(`ri`) is judged
  against the command text alone - no filesystem access needed, so it is fast and side-effect-free
  even though (once enforced) it must run before every delete.
- Applies to the PM and every sub-agent alike, in every worktree - no exemption, unlike W1.
- **Parsing** (`hooklib/shell.py`, shared with W1 and W3): `split_top_level()` splits the command on an unquoted `; && || | &` or a bare newline
  (quote-aware), and swallows a heredoc body (`<<EOF` ... `EOF`) whole, as bash reads it: the body
  starts at the line AFTER the operator (the rest of that line is still commands) and ends at a line
  that is exactly the delimiter (`<<-` strips leading tabs first), so text fed to another program is
  never mistaken for a typed command. `shell_tokens()` drops a leading compound-command keyword
  (`do`/`then`/`else`/`elif`/`if`/`while`/`until`/`time`/`!`/`(`) and env assignments, cuts a trailing comment
  (`strip_comment`, "round 4" below), then tokenizes each segment as `shlex.split(..., posix=False)` does (so a Windows
  `C:\...` path never has its backslashes eaten; since round 4 by `word_spans`, the same words in one linear pass) and
  drops redirections (`2>nul`, `>>out.log`, ...). A segment whose first word is `git` is exempt
  entirely (`git rm` is git's own history, not an arbitrary filesystem delete); one starting with
  `find` is checked separately for `-delete` and `-exec rm`.
- **A target is a violation if it**: is relative (no drive letter, no `\\server\`, no leading `/`);
  contains a `$variable`, `${...}`, `$env:`, `` ` ``, `$(...)`; contains a `%VAR%`; contains `~`; or
  carries a wildcard (`* ? [...]`) outside the final file-name segment, OR any wildcard at all combined
  with a recursive flag (`-r`/`-rf`/`--recursive`/`-Recurse`/`/s`) or on `rmdir`/`rd` (which always
  resolve to directories, so a "file-only" exception makes no sense there). A delete with no explicit
  target at all - `Get-ChildItem ... | Remove-Item`, `find ... -delete`, `find ... -exec rm {} \;` - is
  also a violation. `-Path`/`-LiteralPath`/positional/multiple targets are all checked; PowerShell
  flags that take a non-path value (`-ErrorAction`, `-Filter`, `-Include`, `-Exclude`, ...) are
  recognised so their value is not misread as a target.
- **Single quotes are literal** (HB-0172, 2026-10-06). A target wrapped wholly in single quotes (`'...'`) is
  literal in Bash and in PowerShell alike, so a `$`, `${`, `$(` or backtick inside it is a plain character and
  no longer "a variable or command substitution": `Remove-Item -LiteralPath '...\bin\server\data$d.db'`
  (refused on 2026-09-30, the only way through was a final-segment wildcard) is allowed. Double-quoted and
  unquoted words still expand and still fire. `shell_tokens_q` returns each word as a `Token(text,
  single_quoted)`; `shell_tokens` is the same list as plain strings. Only a word that is wholly `'...'` counts:
  shlex ends a quoted word at its closing quote, so `'a'$b` is two words (`'a'`, `$b`, which fires) and a quote
  glued mid-word (`a'$b'`) is not a single-quoted word (it still fires, the safe direction). Everything else
  still applies to a single-quoted target: it must still be absolute (`'$HOME/x'` is a literal RELATIVE path and
  fires), `~` and `%VAR%` still fire (PowerShell resolves `~` even quoted), and a wildcard is judged as before
  (`-Path` globs whether quoted or not).
- **When a `'...'` word is NOT trusted** (HB-0172 review, 2026-10-06; each is a way shlex and the shell read the
  quotes differently, so the word is judged as if unquoted - the safe direction, it can only fire more).
  `hooklib.shell.is_single_quoted_word` / `single_quotes_trusted`:
  (1) the colon form: `-Path:'C:\a'$d''` is ONE shlex word that starts and ends with a quote, but `$d` sits
  outside them. A colon value counts as single-quoted only when it is one `'...'` string with no inner `'`
  (the same inner-quote test guards every word);
  (2) an escaped double quote: `rm -rf "/c/a\" '/c/$d' /c/b\""` - inside "..." bash treats `\"` as an escape and
  stays in the string (so `$d` expands), while shlex (non-posix) ends the string at it and then reads
  `'/c/$d'` as a single-quoted word. A segment containing `\"` (bash) or a backtick-escaped double quote
  (PowerShell, `` `" ``) trusts no single-quoted word. For PowerShell this is defense in depth: the backtick
  stays in the string's own word and already trips the variable check. The check is per segment, so a `\"` in
  another `;`-separated command changes nothing;
  (3) PowerShell smart quotes: PowerShell ends a `'...'` string at U+2018, U+2019, U+201A and U+201B and reads
  U+201C, U+201D and U+201E as double quotes (a "..." string, where a `'$d'` expands); shlex knows neither. A
  PowerShell segment holding any of the seven trusts no single-quoted word (wider than the token alone: a smart
  double quote elsewhere in the segment can make a `'$d'` word part of an expanding string). Bash has no such
  quotes, so a Bash word is unaffected. The source writes them as `\u` escapes (ASCII only);
  (4) a string opened in the middle of a word, and Bash's ANSI-C and locale strings (review round 2, 2026-10-06).
  shlex opens a quote only at the START of a word; both shells also open one mid-word, and `$'...'` is a quoted
  string shlex does not see begin. In `rm /c/x/$'a\' '/c/x/$d' /z'` a `\'` is an escape inside `$'...'`, so Bash
  reads the `'` after the space as the string's end and `$d` as bare, one word that expands `$d`, while shlex ends
  the string at the `\'` and sees `'/c/x/$d'` as a single-quoted word. The same without any escape: Bash
  `/c/x/"a '/c/x/$d' /z"` and PowerShell `C:\x\"a 'C:\x\$d' C:\z"` are one word each that expands `$d` (checked in
  Git Bash and in PowerShell 5.1). Two checks, both in `single_quotes_trusted`: `BASH_QUOTE_ESCAPE` (a `\"`, `\'`,
  `$'` or `$"` in a Bash segment) and `quotes_in_step`, one pass that reads the segment's quotes as shlex does and
  withdraws the exemption when a quote opens anywhere but at the start of a word (a closing quote ends the word, as
  shlex ends it). PowerShell's `-Flag:'value'`, the one mid-word quote written on purpose, stays in step. The
  explicit `\'`, `$'`, `$"` pattern is redundant with the scan (a `$'` is a mid-word quote); it stays as the literal
  rule and as defense in depth, like the PowerShell backtick check in (2). The scan runs lazily, only for a segment
  that has a single-quoted word, once per segment, so it is linear (+15% on the worst 1 MB shapes, 0.8 s).
  **What stays uncovered, in the safe direction.** The check withdraws the exemption for the whole segment on a
  mid-word quote whose string holds whitespace, `$`, a backtick or (Bash) a backslash, so `--opt="a b"` or `a'$b'`
  beside a single-quoted `$` target makes that target fire (a false positive, never a miss; round 4 lets the plain
  `--opt="x"`, `2>"/dev/null"` and `a'b'` through); a Bash `\"` or `\'` outside any string does the same. The exemption is read from
  the segment text only: a quote produced by a command substitution, `eval`, `bash -c "..."`, a PowerShell
  here-string (`@'...'@`) or `Invoke-Expression` is not seen at this level; the literal code inside `eval`, `bash -c`
  and `Invoke-Expression` is read on its own since round 4 ("round 4, nested shell code" below), with the same
  exemption, and the heredoc-body handling is the one `split_top_level` already has.
- **`-LiteralPath` also never globs** (HB-0172). The single-quoted FIRST value of a PowerShell `-LiteralPath`
  (also an abbreviation from `-Li` up - `is_literal_path_flag` accepts any prefix of `-LiteralPath` of three
  characters or more, which Windows PowerShell 5.1 resolves uniquely on `Remove-Item` - and the alias `-PSPath`;
  `-LP` is accepted too, but it is an alias in PowerShell 7 only and a NamedParameterNotFound error in 5.1, where
  nothing is deleted; space or colon form; `delete_verb_targets_q` -> `DeleteTarget.literal_path`) is exempt from the wildcard rules as well, so
  `Remove-Item -LiteralPath 'C:\...\a[1]' -Recurse` (a folder named `a[1]`) is allowed. Only the first value:
  the rest of a comma array (`'a','b'`) cannot be told from a second positional word (`-Path`, which globs),
  so it is judged as a plain single-quoted word, and a positional word or an explicit `-Path` after it still
  fires on a wildcard. `-LiteralPath` is read only for a PowerShell call (the event's `tool_name`).
  `delete_verb_targets` (W3's view) still returns plain strings, unchanged: W3 reads the same single-quoted
  `$` target as unresolvable (`W3-unresolved`, log-only), as it did before - W3 was not widened.
- Not covered (documented, not attempted): a delete inside `python -c "..."` (`os.remove`,
  `shutil.rmtree`), which is not shell code. (The `rm` inside `bash -c "... ; rm ..."` was listed here until
  round 4, which reads nested shell code: "round 4, nested shell code" below.) cmd.exe-style
  `/flag` disambiguation is approximate: a bare `/x`-shaped token is treated as a flag only for the
  known recursive case (`/s`); other single-letter `/x` tokens for `del`/`erase`/`rd` are recognised
  generically by `CMD_FLAG` so they are not mistaken for a posix path, but are not further classified.
- Replay: 1,443 Bash/PowerShell calls, 33 flagged (54 target hits). All 54 hand-checked: every one is
  a genuine relative path, `~`, `$VAR` or wildcard+recursive target from this project's own actual
  scratch/cleanup commands - 0 false positives in the final measurement. Two false-positive classes
  were found and fixed while building this rule, both from `split_top_level`/`shell_tokens` gaps, not
  from the delete-detection logic itself: (1) a multi-line command (`rm ... \nls ...`) had the second
  line's words swept in as fake extra targets of the first line's `rm`, fixed by splitting on bare
  newlines too; (2) a glued redirection (`2>nul`, `2>/dev/null`) was read as a positional target, fixed
  by dropping any token matching `^\d*(>>?|<)`.
- HB-0172 self-test (2026-10-06): `SINGLE_QUOTE_CASES` (Bash, 31: 12 must-not-fire, 19 must-fire) and
  `PS_SINGLE_QUOTE_CASES` (PowerShell, 42: 13 must-not-fire, 29 must-fire) - the observed refusal, `$`, `${}`,
  `$()` and backtick in single quotes, positional / `-Path` / `-LiteralPath` / colon form / arrays / `-Lit`,
  a `[ ]` literal path with `-Recurse`; and the must-fire sides: double quotes, unquoted, a variable glued
  before or after a quote, a literal relative path, `~`, `%VAR%`, a wildcard under `-Path` or on a second
  positional or array element, and no `-LiteralPath` at all. The review's three repros (2026-10-06) are must-fire
  cases: the colon form `-Path:'..\a'$d''`, `-Recurse:'..'$d''` and `-LiteralPath:'..'$d''`; the escaped double
  quote in Bash and in PowerShell; and each of U+2018, U+2019, U+201A and U+201B (plus a `'..$d'` inside a U+201C
  .. U+201D string, and a smart quote elsewhere withdrawing the `-LiteralPath` wildcard exemption). Their
  must-not-fire controls: a `\"` or a backtick-quote in ANOTHER segment, and a smart quote in Bash. Round 2 adds
  the reviewer's two ANSI-C repros verbatim (`rm /c/x/$'a\' '/c/x/$d' /z'`, `rm -rf /c/x/$'q\' '/c/x/$d' /q'`) and
  the same under the project root, a glued `"` and a glued `$"` in Bash, a glued `"` in PowerShell (also with
  `-LiteralPath`) as must-fire, and as must-not-fire an ordinary single-quoted delete (`rm -f '/c/x/data$d.db'`),
  a word-start `"..."` before a `'...'` in both shells, a `$'` in ANOTHER segment, and the PowerShell colon forms.
  22 direct assertions on `single_quotes_trusted` (6 shell cases, each of the seven smart quotes, then the 9 round-2
  shapes), 3 more parse-timing shapes for the quote scan, plus a check that `delete_verb_targets` still hands W3
  plain strings. Mutation-checked: removing the single-quote exemption
  fails 14 cases, the `-LiteralPath` one 4, marking every word literal 9, dropping the inner-quote test 3,
  dropping the Bash `\"` check 3, the PowerShell backtick-quote check 1 (the direct assertions), the smart-quote
  check 15. Round 2: dropping the Bash escape regex fails 2, dropping the quote scan 5, dropping the PowerShell
  colon-form allowance 5; dropping only the `$'`/`$"` half of the regex fails 0 (the scan covers it).
- Replay, HB-0172 (2026-10-06, re-run after the review fixes: 30,043 Bash/PowerShell calls, `--pre-move` corpus,
  per-call live vs staged): W2 329 calls / 1,101 target hits before, 328 / 1,100 after (delta -1) - the one
  removed hit is the 2026-09-30 command that prompted this change (`-LiteralPath '...\data$d.db'`). 0 hits
  added; W3 (shell, tool and unresolved) and A1 results identical for every call. A random sample of 14 of the
  625 remaining "variable" hits (first run, 29,883 calls), and a scan of all 625 for a target that sat in single
  quotes, found only genuine unquoted or double-quoted `$var` targets (`$t\x`, `$D/x.py`, `$PWD/$S/p.py`, ...).
  Round 2 (2026-10-06, 30,142 calls, per-call, stage against the HB-0172/0353 install in commit 246a72e): W2 328
  calls / 1,100 hits on both sides, delta 0; W3 and A1 identical on every call; G1 0 hits. The quote scan changed no
  recorded W2 verdict, so it neither added a false positive nor removed a hit on the history.
- Self-test: 45 cases (25 must-fire, 20 must-not-fire), including a dedicated newline/redirect/heredoc
  block: `git rm`/`git rm --cached`, `rm`/`rmdir` only inside a quoted string (`echo`, `grep`, `sed`),
  `Remove-ItemProperty`/`Remove-Variable` (different cmdlets), `rmdir` as part of a longer word, a
  fully-qualified posix/Windows/UNC path (including with `-Recurse` but no wildcard), a wildcard
  confined to the final file-name segment (allowed), the same wildcard forced to fire by a recursive
  flag or by being on `rd`, a delete on its own line after another command (not swept together), a
  glued redirection (`2>nul`) not read as a target, and a heredoc body containing the literal text
  `rm -rf /tmp` (not scanned, while a real delete on the line after the heredoc still fires).
- Enforced: the module's `decide(event, [], hits, enforce={"W2"})` builds a correct ASCII PreToolUse
  deny (self-test proves it), and `"W2"` is in the real `ENFORCE` by the user's call since the
  2026-09-28 install (see the end of this file).

### audit, 2026-09-28 (three findings, all fixed; see the pre-split hb_hooks.py history for the exact diffs)

- **W2 false positive**: `bad_delete_target` tested `"~" in path` as a bare substring, so
  `rm -f "/c/Users/SHADOW~1/AppData/Local/Temp/x.txt"` - a literal absolute path where `SHADOW~1` is
  a Windows 8.3 short name, not a home reference - was wrongly flagged. Fixed with `TILDE_HOME`, a
  LEADING-`~`-only match (`~`, `~/...`, `~\...`, `~user`).
- **W2 false negative**: `split_top_level` never split on `{`/`}`, so a delete nested in a
  PowerShell `if (...) { ... }`/`foreach (...) { ... }`/scriptblock, or a bash `{ ...; }` group or
  function body, was invisible (its verb was never the first word of a segment). Fixed by adding
  `{`/`}` to the same boundary-character set as `;`/`&`/`|`/newline - a flat cut, not real brace-depth
  parsing, so it can over-split an unquoted literal `{`/`}` inside an argument, which only ever means
  that argument is checked as its own (harmless) segment. This is the SAME segmentation W3 uses.
- **W1 noise**: `START_EXE` matched any mention of `bin/server/worldserver.exe` in the command text,
  so `Get-Item`, `ls`, `md5sum`, `Get-FileHash`, `cp` and `sed` reading/hashing/copying the path were
  misread as launches. Replaced with `exe_launch()`, which requires an actual invocation - the exe is
  the segment's own command, or `Start-Process`'s target (positional or `-FilePath`) - and does not
  care which directory the exe lives in any more (a side benefit: it now also catches a launch from
  outside `bin/server/`, e.g. a test agent's `./worldserver.exe` in a scratch dir, which the old regex
  missed entirely). `READ_VERB` also gained `sed`/`awk`/`wc`/`Get-FileHash`/`Get-Item`/`md5sum`/`ls`/`dir`.
- **Before/after replay** (corpus grew between the two runs, this session's own continued work; read
  the shape of the change, not the raw counts): W1 was 1 hit/1,415 calls before (the one hit already a
  false positive - the tool's own dry-run text), 7 hits/1,613 calls after - 2 are the same kind of
  self-test false positive, 5 are GENUINE worldserver.exe/loginserver.exe launches from
  `working/.claude-working/server/<scratch>/` and a `build/bin/...` copy that the old `bin/server/`-
  only regex never saw. Whether a scratch-dir launch on a non-dev port is really "the dev servers" is
  outside what command text alone can tell (the port is a runtime fact) - flagged here as a caveat,
  not resolved, since W1 is log-only. W2 was 33 calls/54 hits/1,443 calls before, 39 calls/59
  hits/1,696 calls after; a full hand-check of the current 59 found 0 false positives (the tilde
  false-positive class is gone; no cases hit the fixed brace gap in this project's own history, though
  the self-test proves the fix works).

### hotfix, 2026-09-29 (a live W2 bypass; the same parser gap in W3)

- **Observed**: a test agent's `cd ...; cat > shot.py <<'EOF' ... EOF; python ...; for f in a b c; do
  rm -f /c/.../build/screenshots/$f.png; done` was neither denied nor logged. Reproduced: the heredoc
  was handled; `split_top_level` cut the loop at `;` into `for f in a b c` / ` do rm -f ...$f.png` /
  ` done`, and the middle segment's first word was `do`, not `rm`, so `delete_verb_targets` returned
  None. Every token-head check had the gap: W2's deletes, W3's `cp`/`mv`/`mkdir`/`tee`/cmdlet and
  delete targets (W3's regex redirect check was unaffected), W1's launches. Fixed in `shell_tokens`
  (`strip_command_prefix`, `COMMAND_PREFIX` - one regex pass, `time -p` included).
- **Heredoc gaps found while reproducing, fixed in the same change** (each swallowed every later
  command as a fake body): the rest of the opener's line (`cat <<'EOF' && rm ...`, `cat <<EOF | tee
  C:\x`); a `<<` inside quotes (`grep "<<EOF"`), a `#` comment, a `<<<` here-string or an arithmetic
  `$((1<<3))`; a delimiter with a non-word character (`<<END-X`). Now `heredoc_openers` finds only
  unquoted operators, `heredoc_word` reads the delimiter with bash quote removal, and
  `skip_heredoc_bodies` consumes every queued body (two heredocs on one line included) from the next
  newline, ending on an exact delimiter line. The old `line.strip()` match also ended a `<<EOF` body
  at an indented `  EOF`, which bash does not.
- Not covered, still: a delete behind a wrapper command (`sudo`, `xargs`, `env`, `nohup`, `exec`,
  `command`; read since round 4, "round 4, nested shell code") or in a `case` arm (`a) rm x ;;`); a backslash-escaped quote outside quotes (`don\'t`)
  opens a phantom quote and hides the rest of the command; a quoted piece glued to an unquoted one
  (`"$d"/*.pyc`) tokenizes as two targets (`$d`, `/*.pyc`), which W3 can mis-resolve to `C:\*.pyc`.
- Known gaps from the hotfix review (recorded, not fixed; each behaves the same on the pre-hotfix
  hook): an apostrophe inside a `#` comment opens a phantom quote and hides every later command
  (`echo hi # don't do this` then `rm -rf $X` on the next line); a `;` inside a comment still splits,
  so `ls # x; rm $X` false-denies; a delete inside a command substitution (`x=$(rm y)`, `` x=`rm y` ``)
  is not scanned.
- Parser timing: `mask_arith` pairs `((`/`))` in one forward pass and `COMMAND_PREFIX` strips a
  prefix chain in one regex pass - the first staging took 12.8-19 s on 20k `((` and 1.6 s on a 20k
  `A=1 do` chain; now about 0.17 s and 0.13 s (W2+W3). `PERF_CASES` fails the self-test past 0.5 s.
- Self-test: +29 W2 cases (20 must-fire, 9 must-not-fire), 3 W2 timing cases and +6 W3 shell cases;
  414 -> 452 total.
- Replay (this project's and the pre-move transcripts, 30,171 Bash/PowerShell calls, live vs
  staged per call): additions only - W2 +5 target hits in 5 calls, all genuine loop-body `$var`
  deletes (two of them today's bypass); W3 +1 (the glued-quote artifact above, on a call W2 now
  denies anyway); W3-unresolved +23 (log-only, loop-body `$var` targets); W1 unchanged.

### round 4, 2026-10-06 (HB-0371, HB-0372, HB-0373 item 1; all in `hooklib/shell.py`, shared by every shell rule)

- **A linear tokenizer** (HB-0371). `word_spans(s)` (and `split_words`) returns exactly the words of
  `shlex.split(s, posix=False)`: a word ends only on `SHLEX_WHITESPACE` (space, tab, CR, LF); a quote opens a string only
  at a word's start and the string ends at the same quote, which also ends the word; a quote inside a word is a plain
  character; an unclosed string raises `ValueError`. stdlib shlex builds each word with `self.token = self.token + c`,
  quadratic in the word's length: one 200 KB word took 1.3-3.0 s depending on load, which is what made the A1 timing
  case flaky (and G1's 290 KB word 3.9 s, HB-0372). `import shlex` is gone. Proven equal: 300,000 random strings over
  an alphabet of both quotes, backslash, `#`, `$`, the odd whitespace below, NUL and smart quotes, and all 172,882
  texts of the history (30,324 calls: each whole command and each prepared segment) give the same words or the same
  error, 0 mismatches; the history tokenizes in 2.5 s instead of 17.9 s.
- **shlex's whitespace, not `str.isspace()`** (HB-0372). `quotes_in_step` (now `read_words`) ended a word on any
  `isspace()` character, shlex only on space, tab, CR and LF, so `rm /c/x/a<U+00A0>"b '/c/x/$d' /z"` read the `"` as
  opening at a word start, trusted the `'/c/x/$d'` shlex saw, and allowed a command that expands `$d` (also VT, FF, FS,
  NEL, U+2003, U+2028, U+3000). It uses `SHLEX_WHITESPACE` now.
- **A mid-word string that cannot move the word boundary stays in step** (HB-0372 false positive `2>"/dev/null"`). Both
  shells open a string mid-word, shlex does not; that only parts the two readings when the string holds a word break
  shlex would take (whitespace) or something that moves where the shell's string ends (`$`, a backtick, a Bash
  backslash; `GLUED_UNSAFE`, `GLUED_UNSAFE_PS` without the backslash, which is a plain character in a PowerShell
  path). Any other mid-word string (`2>"/dev/null"`, `--interactive="never"`, PowerShell `2>"C:\x\err.txt"`) keeps
  the segment in step; one that holds any of them withdraws the exemption as before. The `-Flag:` colon test reads at
  most `PS_FLAG_MAX` (64) characters, so a long word of glued strings stays linear.
- **A trailing comment is cut** (HB-0372 false positive `# don't care`; measured: every comment after a delete fired,
  since `#` and each word after it were relative targets, so even `rm -f /c/x/a # note` was denied). `strip_comment`
  removes the comment the shell itself reads, from the `#` to the end of its line (`comment_end`: a LF in Bash, where a
  CR is part of the comment; the first CR or LF in PowerShell, since 5.1 ends a comment at a lone CR and runs the next
  line, but not at U+0085, U+2028 or U+2029 - review N1), before the segment is tokenized and
  before the trust checks. A `#` starts a comment only at a word start after a real blank (`comment_blank_before`: the
  start of the text, or a space or tab that an odd run of Bash backslashes does not escape; never after a CR, a quote
  or inside a word) and only where the quotes before it are in step. Any doubt keeps the segment whole, which reads the
  comment's words as targets as before: a Bash escape or `$'`/`$"` before the `#` (BASH_QUOTE_ESCAPE), a backtick
  before it, an expansion still open at it (`expansions_closed`: every `${`, `$(`, `$[`, `<(`, `>(` before the `#`
  must be closed, nested brackets included, with no quote, backtick or backslash inside one - review N2; the first
  version refused any expansion at all, so `rm -rf /c/x/${D} # 'x` kept its comment, the apostrophe left the segment
  untokenizable and every rule skipped it), a PowerShell smart quote before
  it, or a PowerShell `<#` block comment anywhere in the segment. A later line of the same segment is kept: a phantom
  quote (an apostrophe inside a comment, which `split_top_level` still opens) can glue the next line into the
  segment, and that line is read as before. The cut also closes part of that phantom-quote gap: a comment line
  directly followed by a delete is now read (the replay's one new W2 call below).
- **An empty string glued after a quoted word is dropped** (HB-0372 false positive `'...'""`): Bash reads `'a'""` as
  the one word `a`; PowerShell passes `a` and a second, empty argument (review correction); shlex read the second,
  empty word too, which W2 judged as "an empty target". An empty argument names no path, so dropping it hides no
  target in either shell. Only an empty `""`/`''` that starts exactly where the previous word ended; an empty word of
  its own (`rm -f "" /c/x/a`) still fires.
- **`${` keeps its braces** (HB-0373 item 1, found while testing this round; a live bypass of enforced W2).
  `split_top_level` cuts at every unquoted `{`/`}` (the 2026-09-28 audit fix for PowerShell blocks), so
  `rm -rf /c/x/${D}` became `rm -rf /c/x/$` and `D`: a literal-looking target, allowed. The `{` right after a `$` and
  its matching `}` now stay in the word (`expansion_depth`); every other brace is cut as before. W2 then fires on
  `${`, in-root paths included: `rm -rf <root>/x/${D}` is denied (an earlier hand-off report said the in-root form
  was still allowed; it is not, checked through `shell_guard.py`). W3 sees the same targets whole and logs them `W3-unresolved`, the verdict `/c/x/$D` already had; it used to
  deny the fragment (`/c/outside/$`) by accident.
- **Accepted, still uncovered** (each in the safe direction unless said): a comment the cut refuses (any of the doubts
  above) still makes its words targets; a mid-word string with whitespace, `$`, a backtick or a Bash backslash still
  withdraws the single-quote exemption for the whole segment. (A `;`, `|` or `&` inside a comment no longer splits:
  "round 4, nested shell code" below.) **HB-0373 item 2, partly closed there:** a segment shlex cannot tokenize used
  to be skipped by every token rule, though both shells read some of those as balanced (a mid-word `"` shlex never
  sees open: `rm -rf /c/x/a" "$d` is ONE word to bash that expands `$d`). W2 now gives such a delete segment the
  anywhere test; W1, W3, A1 and G1 still read a `None` as "skip", so `cp <file> /c/outside/a" "b` is still allowed
  by W3 with no log row. Deliberate quoting is needed to hit it.
- **Self-test: W2 198 -> 278 (+80).** `WHITESPACE_CASES` 19 (each of the 8 characters in Bash and in PowerShell, must
  fire; 3 must-not-fire: one inside a single-quoted word, one as its own word), `COMMENT_CASES` 41 (15 must-not-fire:
  the three reported shapes and their PowerShell forms, a tab, an escape inside the comment, an escaped backslash
  then a blank, a plain `"x"` option, a block whose braces are still cut, `${x}` in another segment; 26 must-fire: a
  `\"`, an escaped blank, three backslashes, an ANSI-C string, a `#` glued to a quote, a CR, a `#` inside a mid-word
  string, the kept next line, `${`/backtick/`$(` before the `#`, PowerShell `<#`, a smart quote, a backtick-escaped
  blank, whitespace in a glued string, a word after the glued empty string, an empty word of its own, a non-empty
  glued string, the `-LiteralPath` wildcard inside a glued string, the comment `;` split, and six `${...}` shapes),
  8 direct `quotes_in_step` assertions, 8 `strip_comment` results, and 4 timing shapes (a comment run, 20,000 glued
  strings, one 200 KB word, an escaped-blank run; worst 0.24 s against 0.5 s).
- **Mutation checks** (`working/.claude-working/hooks/r4/mutate_r4.py`, each a copy of the stage with one change):
  shlex back as the tokenizer fails 2-4 by load (all timing: always the 200 KB word, 2.7 s against 0.5 s; with it,
  depending on load, other shapes and A1's case), `isspace()` back 24, no mid-word
  relaxation 3, a mid-word string allowed to hold whitespace 1, PowerShell treating a backslash as unsafe 1, no
  comment cut 13, the cut running to the end of the segment 2, no backslash parity 3, a CR as a blank 1, no
  BASH_QUOTE_ESCAPE before the `#` 1, no `<#` check 2, no smart-quote check before the `#` 1, no glued-empty drop 3,
  dropping every empty word 1, the `${` brace cut back 7. Two pass, both second layers: the `$`/backtick/backslash
  half of `GLUED_UNSAFE` (a desynced `'..$d'` always also trips BASH_QUOTE_ESCAPE or VAR_OR_SUBST, or the segment does
  not tokenize) and the expansion check before a `#` (the expansion's own word fires VAR_OR_SUBST).
- **Replay** (30,192 Bash/PowerShell calls, the `--pre-move` corpus frozen at 2026-10-06T16:25Z, per call, live
  7f5112c vs stage): W2 328 calls / 1,100 hits -> 329 / 1,155, 3 calls changed, none lost a hit: two `${t}` / `${src}`
  loop targets now read whole instead of as a `$D/hb$` fragment (same calls, already denied), and one 2026-09-05
  pre-move cleanup whose `# ... session's ...` comment line had hidden the 53 relative `rm -f bf_*.png` targets on the
  lines after it (genuine relative deletes, now denied). W3 937 / 2,142 -> 944 / 2,162, additions only: 10 calls of
  `W3-unresolved` rows from `${...}` targets read whole, and 1 `W3` row on that same pre-move call (its relative paths
  resolved against the current root, a replay artifact; W2 denies the call anyway). A1, G1 and W1 identical on every
  call. No history command had a reported false-positive shape, so no hit was removed.
- **Round-4 review fixes (PASS WITH NITS, 2026-10-06).** N1 and N2 are in the comment-cut bullet above. N3 is in
  sect. 31 ("round-4 review"). The empty-glued-word wording is corrected. Self-test 1536 -> 1588 (+52): W2 278 -> 304
  (`COMMENT_CASES` +16: N1 7 - a lone CR, CR LF and a `-LiteralPath` line after a CR must fire in PowerShell, U+0085,
  U+2028, U+2029 and a Bash CR must not; N2 9 - `${D}/x # 'x`, `/c/x/${D} # 'x`, `$(pwd)`, a nested `${a:-${b}}` and
  PowerShell `${env:TEMP}` before a comment with an apostrophe must fire, as must an open `${` holding a quote and a
  `$(` holding a backslash; `2>${LOG} # it's` and `<(true) # don't` must not; `strip_comment` +11 results), G1 179 ->
  205. 10 of 10 full runs pass. Mutation-checked, each fails the self-test: PowerShell ending a comment only at a LF 3,
  U+0085/U+2028/U+2029 ending one 4, refusing any expansion before the `#` 7, ignoring one still open 3, no
  quote/backslash check inside one 2, no nested brackets 1. The backtick refusal before a `#` passes its mutant (0), a
  second layer like the two above: a backtick target fires VAR_OR_SUBST by itself. Replay (`replay.py --pre-move
  --project-root`, 30,993 calls, live vs stage): W2 330 calls / 1,112 hits -> 331 / 1,167, W3 shell 206 / 353 -> 207 /
  361 (W3-unresolved 751 -> 757), every other rule line identical; the per-call diff frozen at 16:25Z is the same 3 W2
  and 12 W3 calls as above, so N1-N3 changed no recorded verdict.

### round 4, nested shell code, 2026-10-06 (the user's flag; `hooklib/nested.py`, W2 and W3)

- **The gap** (live and the round-4 stage alike, each replayed through `shell_guard.py` as a PreToolUse event):
  `rm -rf $d` was denied, but `eval 'rm -rf $d'`, `bash -c 'rm -rf $d'`, `printf 'rm -rf $d' | bash` and the
  reviewer's `printf 'echo hi # it'"'"'s\nrm -rf $d\0' | (d=VAL; bash -c '...; while IFS= read -r -d "" c; do
  eval "$c"; done')` were allowed: W2 and W3 read only the first word of each segment, so code handed to another
  shell was one more argument. Real bash ran the `rm` in every one.
- **Literal code is read and judged like a typed command.** `hooklib.nested.scan(cmd, powershell)` returns every
  piece of literal shell code in a command, and W2 (`find_delete_hits`) and W3 (`evaluate_shell`) run their
  ordinary checks on each (`nested.commands`, cached so one hook call scans once). Read: the arguments of `eval`;
  `bash|sh|zsh|dash|ksh|ash|mksh -c CODE`, any option cluster holding `c` (`-lc`, `-ec`, `-o pipefail -c`);
  `pwsh|powershell -Command ...` (any abbreviation from `-com`, `-c`), `-EncodedCommand` / `-enc` / `-e` / `-ec`
  (base64 UTF-16LE, decoded) and powershell.exe's bare positional command; `Invoke-Expression` / `iex`; `cmd /c|/k`;
  the command behind `sudo`, `env`, `command`, `exec`, `nohup`, `nice`, `timeout` (their options and `env`'s
  assignments skipped); `xargs`'s command with its stdin words as `$XARGS_INPUT` (substituted for `-I`'s string,
  appended otherwise); `find -exec|-execdir|-ok ... ;` with `{}` as `$FIND_PATH` (`-exec rm` stays W2's own check).
  A wrapper's or xargs's code stops before the first redirection word, which belongs to the outer command. Leading
  `NAME=value` assignments are skipped to find the command word. Nesting is followed 4 levels deep.
- **Code fed to a shell's stdin.** When a command reads its program from stdin (a shell with no `-c` and no script,
  `-s`, `bash /dev/stdin`, `source /dev/stdin`, `-Command -`, a bare `iex`, or a `read ... eval "$c"` loop whose eval
  is unreadable), every printf / echo / print / Write-Output literal in the command, every `cat` / `tee` heredoc body
  and every `<<<` here-string is read as code too, with printf's `\n`, `\r`, `\t`, `\\` decoded and `\0` (a NUL
  separator for `read -d ""`) as a line break. A heredoc or here-string into a shell that reads its program from
  stdin (`bash <<'EOF'`, `bash <<< '...'`) is the program itself; into a shell running a script (`bash x.sh <<EOF`)
  it is that script's data, never code; a python heredoc is never code.
- **A `#` comment opens no quote** (P6, in `split_top_level`): the comment runs to the end of its line, and no quote
  opens and nothing splits inside it. So `echo hi # it's` + LF + `rm -rf $d`, typed with no eval at all, is denied
  (live and the earlier stage let the apostrophe open a phantom quote that swallowed the `rm`), and `ls # x; rm $d`
  is no longer a false positive. A `#` starts a comment at the start, after an operator (`; & | ( )` or a line
  break) or after a blank that an odd run of backslashes does not escape. Where that reading could hide a real
  command it is not used and the old reading stands: inside an open backquote (bash ends `` `true #` `` at the
  backquote, so `` echo `true #`; rm -rf $d `` still splits), after a PowerShell backtick-escaped blank (the `#` is
  mid-word), and anywhere in a command holding a PowerShell `<#` block comment (its ` #>` is no line comment).
  (Round 5: the `<#` guard is PowerShell-only now, and W2 / W3 / nested read a PowerShell `<# ... #>` as a blank; see
  "round 5" below.)
- **Unreadable code: the anywhere test.** Nested code is opaque when its command word is itself a variable or
  substitution (`eval "$c"`, `bash -c "$cmd"`, `eval "$(...)"`), when a shell reads a stdin this scanner did not
  see as a literal, or past the reach limits (4 levels, 20,000 characters of nested code, 2,000 pieces). Then, if
  nothing else fired, W2 fires on a delete verb (`rm`, `rmdir`, `del`, `erase`, `rd`, `remove-item`, `ri`, as a word
  of its own or right after a literal `\n` / `\0` / `\t`) followed, before the next `;`, `&`, `|`, line break or
  literal `\n` / `\0`, by a non-literal word (`$name`, `${`, `$(`, a backtick, `%VAR%`) anywhere in the raw command
  text: `c='rm -rf '"$d"; eval "$c"` is denied, `eval "$(ssh-agent)"` and `bash -c "$cmd"; echo removed` are not.
  The test is linear (bisection over the separators and the non-literal words): 30,000 verbs take a few ms.
- **HB-0373 item 2, for W2:** a delete segment shlex cannot tokenize gets the same anywhere test (the reviewer's
  `rm -rf /c/x/${D:-"a"} # 'x`, `${D:-\a}`, `$(echo 'a')`, `` `d` `` before `# 'x`, and `rm -rf /c/x/a" "$d`), except
  when its command is a non-shell interpreter (`python`, `node`, `perl`, `ruby`, `php`): their `-c` program is not
  shell code, and the replay's two `python -c "...rm \"$d\"..."` hook tests were the only false positives this
  test produced on the whole history.
- **A quoted assignment before the command** (found while mutation-testing this round; a live bypass of enforced
  W2). `COMMAND_PREFIX` read an assignment's value as `\S*`, so `X="a b" rm -rf $d` lost `X="a` and kept a lone
  `b"`: the segment no longer tokenized and every token rule skipped it (live allows it, with no log row). The
  value is now any run of `'...'`, `"..."` (with `\"` escapes) and unquoted non-blank characters, so the prefix
  strips whole and the delete is judged. Linear: each branch starts on its own character (100 KB values 0.02-0.04 s).
- **Replay** (`dump_r4.py` / `diff_r4.py`, the `--pre-move` corpus frozen at 2026-10-06T16:25Z, 30,192 calls, live
  7f5112c vs this stage, per call): W2 328 calls / 1,100 hits -> 331 / 1,111, 5 calls changed, none lost a verdict:
  the two `${t}` / `${src}` loop targets read whole (already denied), the 2026-09-05 `bf_*.png` cleanup (relative
  targets, already in round 4; its `\`-newline continuation lines are now read as their own lines, P4, so it lists 7
  targets instead of the 53 the phantom quote had glued together - still denied), and two 2026-09-16 PowerShell
  builds whose `Remove-Item $chk -Recurse` / `Remove-Item ($chk + 'x.exe'),...` live never saw (a `\"` inside a
  PowerShell string desynced the quote reading, so the segment did not tokenize): genuine variable-target deletes,
  now denied by the untokenizable-segment test. **The anywhere test on opaque nested code fired on 0 calls**, and the
  untokenizable test on those 2 only (it had also hit 2 `python -c "...rm \"$d\"..."` hook tests before the
  interpreter exemption): no false positive in the history, so the trigger stays as specified. W3 937 / 2,142 ->
  947 / 2,161, 17 calls: 13 add only `W3-unresolved` rows (log-only: `${...}` read whole, `xargs touch
  $XARGS_INPUT`, an `xargs sh -c 'mkdir -p "$0/..."'`, a PowerShell `cmd /c "git show ... > $tmp"`); 4 add a `W3`
  row - a heredoc opener's `> /tmp/write_payload.json` on the line after a `# ... SIM's ...` comment (genuine, the
  phantom quote had hidden it), two `cmd /c rmdir <in-root junction>` (the typed `rmdir` gets the same verdict:
  the replay judges that session against its cwd, `pm/standards`, not the root), and the `bf_*.png` call's line-end
  `\` read as a target (P4; W2 denies the call anyway). A1, G1 and W1 identical on every call. The aggregate
  `replay.py --pre-move --project-root` agrees: W2 330 calls / 1,112 hits -> 334 / 1,125, W3 shell 206 / 353 -> 208 /
  357, W3-unresolved 756 -> 767, every tool-call rule identical (the live run read one more, newer call: a
  transcript grew between the two runs); W3's median per-call time 0.48 -> 0.28 ms.
- **Pre-existing, seen on the replay, not changed here:** W3 reads a `>` inside a `#` comment as a redirection (`#
  ... -> disk read fails ->` gives a `W3` row on `/`; live has the same row); a `\`-newline continuation is not
  joined (P4).
- **Known limits, out of reach here:** W3 has no anywhere test, so a write in code it cannot read stays unjudged
  (W3-unresolved is log-only anyway); G1, A1 and W1 do not read nested code (G1's own "not covered" list in sect. 31
  stands); a script file (`bash x.sh`, `pwsh -File x.ps1`, `source x.sh`) is not read; a printf format's `%s`
  arguments are not substituted (`printf 'rm %s' "$d" | bash` is read as `rm %s`, a relative target, and
  `printf 'rm -f /c/x/%s' "$d" | bash` reaches the anywhere test through the `$d` beside it; both still fire);
  `xargs -I{}` is cut at its braces by `split_top_level`'s block split (P1 family), so `-I %` is read but
  `-I{}` is not; a here-document's or here-string's code fed to a shell through a variable (`bash <<< "$code"`) is
  opaque; PowerShell scriptblocks `{ ... }` stay the old brace split, not nested code; `cmd /c` code is judged with
  Bash quoting; a fed literal is any producer literal in the command (an over-approximation that only adds checks);
  the inside of a command substitution is not read as code (`x=$(rm -rf $d)`, `` x=`rm y` ``; listed since the
  2026-09-29 hotfix) unless it is an eval / `-c` argument (`bash -c "$(...)"` is opaque, so the anywhere test reads
  it); a `case` arm (`a) rm x ;;`) and a `\`-newline continuation (P4) are read as before. (Round 5 closes the
  `-I{}`, the continuation and the `<#` items; see "round 5" below.)
- **Self-test:** W2 304 -> 405 (+101: `NESTED_CASES` 91 - 58 must-fire: every form above, the reviewer's probe, a
  read/eval loop, printf's decoded `\n` and `\0`, a plain and a quoted assignment before the command word, two
  levels, P6 in Bash and PowerShell, the backquote, `<#` and escaped-blank guards, the reviewer's backtick-before-`#`
  case (`2>`echo #` $d`, which kills the `no_backtick_head` mutant that used to survive) and the five HB-0373 item 2
  shapes; 33 must-not-fire: `bash -c 'rm -f /c/abs/file.txt'`, `eval "$(ssh-agent)"`,
  `bash -c 'echo hi'`, a script's heredoc, a python heredoc, a `git commit` heredoc, an unconsumed printf, a literal
  `-I %` xargs, `-File`, a decoded harmless `-EncodedCommand`, the interpreter exemption, the anywhere test stopping at
  a `;`, ...; 5 timing shapes for the scan and 3 for the anywhere test; one `evaluate_shell` check), and the case
  `rm -f '/c/x/a$d' # x; rm -rf $d` flips to must-not-fire (comment text), with its LF form must-fire. W3 203 -> 210
  (6 nested shell cases and the xargs-redirect assertion). Total 1588 -> 1696. 0 failures in 10 of 10 full runs on a
  quiet machine; an earlier batch of 10, run while another session was building, had 2 runs with timing-only misses
  (A1's 200k case at 2.0-2.5 s; one run with 8 at once, G1's untouched shapes among them). The new one-eval 20k-word
  shape takes 0.25 s quiet (outer 0.14 s, scan 0.10 s) against its 0.5 s limit.
- **Mutation checks** (`mutate_r4.py`, each a stage copy with one change; failures not counting timing lines): every
  one fails the self-test. W2 not reading nested code 34, W3 not reading it 4, no eval 7, no `-c` 15, `-c` only
  alone (no `-lc`) 1, no `-Command` 3, no `-EncodedCommand` 2, no iex 2, no `cmd /c` 2, no wrappers 5, no xargs 3, no
  `find -exec` 1, no fed literals 4, printf escapes not decoded 2, `\0` not a line break 1, fed literals read with no
  stdin reader 13, no read/eval loop 1, no here-string code 2, no heredoc code 1, every shell heredoc read as code 7,
  the old `\S*` assignment value 2, redirections not stripped 2, no anywhere test 3, the anywhere test always on 48,
  without separators 1, without the `\n`-escape word start 1, untokenizable segments skipped 5, comment quotes back
  4, no backquote tracking 1, no `<#` guard 1, no escaped-blank guard 1, the round-4 backtick-before-`#` refusal 1.
  The reach limits fail only on timing (2), which is what they guard. Nested's own assignment skip was dead code
  once `COMMAND_PREFIX` read quoted values (its mutant passed), so it was removed.

### round 5, 2026-10-14 (HB-0373: the W2 / W3 bypasses left open after round 4)

Enforce / log-only status is unchanged: W2 and W3 enforced, W3-unresolved never denies, every other rule as before.
`split_top_level` gains a `powershell` argument; only W2, W3 and `hooklib.nested` pass it. `None` (the default, used by
W1, G1, A1 and F1) keeps the old shell-blind reading, apart from the bare-`{}` word and the `#`-after-`<`/`>` comment
start, which apply in every mode.

- **Item 5, fail-open on a nested-reader fault: fixed.** W2's `find_delete_hits` and W3's `evaluate_shell` judge the
  typed command first and only then call `nested.scan_cached`, inside `try`. If the scan raises, W3 keeps the typed hits;
  W2 keeps them and treats the command as opaque, so the anywhere test still runs. Self-test: the scan is swapped for
  one that raises (W2 3 cases, W3 3 cases).
- **Item 1, the `<#` guard: fixed.** In Bash, `<#` means nothing, so the P6 comment fix stays on and a `#` right after
  `<` or `>` starts a comment, as it does in Bash. In PowerShell, a closed `<# ... #>` is read as a blank: it ends the
  word before it (P3's glued `a<#c#>b` is two arguments), and nothing inside it opens a quote or splits. An unclosed `<#`
  reads as before.
- **Item 4 / P4, command-word disguises: fixed.** `hooklib.shell.command_word` removes quotes, the shell's escape
  character, any directory and `.exe` before the verb is matched, in W2's delete verbs, W2's `git` / `find` exemptions
  and W3's write verbs. So `/bin/rm`, `\rm`, `r''m`, `r"m"`, `rm""`, `rm.exe` and PowerShell's `` R`emove-Item ``
  all count as the verb. Continuations: in Bash mode a backslash-newline joins the lines, and in PowerShell mode a
  backtick-newline does. Any other escaped character is plain text to the splitter, which also closes **P2**
  (`rm -rf /c/x/\'"'&$d"` is one segment and fires on `$d`). One consequence: a delete with continuation lines now has
  its real targets judged, where live read the lone `\` as a relative target (W2) or as `C:\` (W3).
- **Found while replaying, fixed:** inside a PowerShell `"..."` the splitter treated a backslash as the escape, not the
  backtick. A `` "call `"$vc`" " `` string, or `"$b\bin\server\"`, then threw off the quote reading and glued later
  statements onto the segment. This was log-only damage on live (junk `W3-unresolved` targets such as
  `exit=$($p.ExitCode)`), but it could also hide a later `Remove-Item`. PowerShell mode now uses the backtick inside
  strings.
- **Item 2 and P1, braces: fixed as far as is reasonable.** In every mode, an unquoted `{}` is a word, so
  `find -exec sh -c '...' _ {} \;`, `find -exec /bin/rm {} +`, `-execdir` and `xargs -I {} rm ...` are read whole. In
  Bash mode, only a `{` that stands alone as a word opens a group (`{ ...; }`, `f(){ ...; }`). A `{` glued to a word is
  brace expansion: it stays in the word with its matching `}`. Each target then expands (`shell.brace_expand`: nested,
  left to right, `${...}` excluded, at most 64 words per word, and words over 4,096 characters are judged as written).
  W2 judges each expansion, and so does W3 for delete targets, write-verb targets and redirections. So
  `rm -rf /c/x/{$d,b}`, `rm -rf /c/x/{a,b}/$d`, `rm -rf /c/x/a {build,out}` and
  `cp a <root>/{x,../../../../outside}` fire. A brace-expanded command word (`{rm,-rf,$d}`) is expanded too. The
  expansion finder is one stack pass, so 20,000 unmatched `{` take milliseconds. PowerShell keeps the flat `{` / `}` cut
  (scriptblocks).
- **Item 3, opaque eval and pipe-to-shell: fixed for the literal forms.** `base64 -d` / `--decode` / `-D` (also via
  `openssl`) in a command that feeds a shell's stdin adds the base64 decoding of every fed literal as code, so
  `echo cm0gLXJmICRk | base64 -d | bash` is read as `rm -rf $d`. `bash|sh|...|source|. <( ... )`: the substitution's
  output is the program, so its producer literals are read as code (one level deep; a substitution inside one is left
  to the anywhere test, which keeps it linear). When some code is opaque, the quoted value of every `name='...'` /
  `name="..."` assignment that holds a delete verb is judged as code (`assigned_code_hits`, 20,000-character budget):
  `c='rm -rf *'; eval "$c"` and `cmd="rm -rf build"; bash -c "$cmd"` fire. Assignments are not read when nothing is
  opaque, and other quoted text never is, so `eval "$(ssh-agent)"; git commit -m 'rm the build dir'` stays quiet.
  **Accepted:** a decoder fed from a file or a network (`base64 -d f | bash`, `curl ... | bash`) and code built by
  string operations stay opaque, so only the anywhere test reads them. That needs a non-literal target in the raw text,
  and a fully literal hidden delete is missed, as before.
- **Item 6, `git rm` next to an opaque eval: fixed.** The anywhere test skips a verb preceded by `git` and its global
  options (`-C dir`, `-c k=v`, `--flag`) within 200 characters.
- **Item 7, W3 and `-t`: fixed.** For `cp` / `mv` / `install` / `ln`, `-t DIR`, `-tDIR` and `--target-directory[=]DIR`
  name the destination, and every positional is then a source (`cp -t <root>/working a /c/outside` reads from outside,
  which is allowed).
- **Item 4, the wrapper list: fixed for the local ones.** Wrappers now also cover `doas`, `ionice`, `setsid`, `stdbuf`,
  `busybox`, `watch` and `wsl` (with their value options, `wsl -e` / `--exec`). `env -S STRING` / `--split-string`
  reads the string as the command. `su` / `script` / `flock` read their `-c` / `--command` code (`script -qc`), and
  `flock FILE CMD...` runs CMD. `fish`, `csh` and `tcsh -c` are read like the POSIX shells. `git rebase -x` /
  `--exec[=]CMD` is read as code. GNU `parallel` reads its template with `{}` as `$PARALLEL_INPUT` (appended when
  there is no `{}`), or each argument after `:::` as a command when there is no template. **Accepted:** `ssh host ...`
  deletes on another machine, outside this rule's scope. `git bisect run`, `make` recipes and other tools that take a
  script stay unread, as script files always have.
- **P3, PowerShell's argument breaks: fixed.** In PowerShell mode, `prepared_text` turns PowerShell's extra whitespace
  (VT, FF, NEL, NBSP, U+1680, U+2000-U+200A, U+2028, U+2029, U+202F, U+205F, U+3000) into a blank outside quotes. It
  also puts a blank before an unquoted `(` glued to a word, except after `$ @ ( , : = !` or inside `${...}`
  (`${env:ProgramFiles(x86)}` stays one word). So `Remove-Item C:\x\a<NBSP>relative` and `C:\x\a('..')` fire on their
  second argument. Bash keeps NBSP as a word character, which is correct for Bash.
- **P5, the deny size: fixed.** W2 and W3 spell out at most 20 hits in a deny and append the rule's message once
  ("... and N more"). W2 writes at most 20 log rows per call, and the last one counts the rest. The 25,000-target
  shape now gives a 4,650-byte deny, where it used to give 21 MB. **Accepted:** the parse itself is linear but not
  free. 50,000 relative targets (100 KB) take 2.0 s on live and stage alike, spent judging one target at a time and
  well under the hook timeout. The deny is still issued, so the cost falls only on a command that is denied anyway.
- **Still accepted (unchanged):** a `case` arm (`a) rm x ;;`); a script file's contents; `python -c` / interpreter
  programs; a Bash escaped blank inside a word (`rm /c/x/a\ b` reads `/c/x/a\` and `b`, which fires, the safe
  direction, and is the same as live).
- **Replay** (`r5_dump.py`, the project transcripts, 40,223 Bash / PowerShell calls common to both runs, live HEAD
  vs this stage, per call). W2: 262 -> 257 calls, 1,013 -> 1,024 hits. Live-only: 5 calls, all false positives from
  backslash-newline continuations (`rm -f "C:\...\a.py" \` + LF + `"C:\...\b.py"`: live denied the lone `\` as a
  relative target). Stage-only: 0. +11 hits on one call already denied (`rm -f "$D/{bad,badid,...}/world.db{,-shm,-wal}"`
  is now judged per expansion). W3: 175 -> 169 calls, 383 -> 382 hits. Live-only: 6 calls, the same continuation
  false positives (`\` resolved to `C:\`; one `cp -r a b \` continuation). Stage-only: 0. One call keeps its deny and
  swaps the junk `\` for its real out-of-root targets. W3-unresolved (log-only): 801 -> 809 calls, from brace
  expansion, `xargs -I{}` and `find -exec ... {}` now read whole, and the PowerShell string-escape fix (that fix also
  removed junk targets: 5 calls lost every row). No new deny in the history, so there is no new false positive to
  hand-check. The aggregate `replay.py` agrees: W2 262 / 1,013 -> 257 / 1,024, W3 shell 175 / 383 -> 169 / 382,
  W3-unresolved 801 -> 809. W1, G1 (8 hits), W5, W3 (tool), A1, F1, P1, P2, S1 and every C rule are identical. Run a
  staged `replay.py` with `--project-root <the project>`: its default is the hooks tree's own repo, which for a stage
  under `working/` gave G1 5 hits instead of 8. W3's per-call time is median 0.185 -> 0.173 ms and p95
  1.10 -> 0.72 ms. End to end through `shell_guard.py` (stage): `/bin/rm -rf $d`, the base64 pipe, `find -exec sh -c`,
  `cp -t /c/outside`, a brace target, the 25k shape and PowerShell `<# it's #>` all deny; the continuation delete and
  `ls -la` are allowed.
- **Self-test:** W2 405 -> 517 (`ROUND5_CASES` 96, 64 must-fire and 32 must-not-fire, by item; 6
  `ROUND5_TOKEN_CASES`; 3 fail-open; 1 deny-size; 6 new timing shapes for brace bombs, 50k escapes, an assignment
  flood and 5,000 nested `<(`). W3 210 -> 232 (19 shell cases: `-t`, P4, P1 and wrappers; 3 fail-open; 1 deny-size).
  One W3 case had been glued into the comment of the line above it and never ran (`("echo x > /dev/null", False)`);
  it is restored. Total 1868 -> 2002, 0 failures. Under machine load, round 4's existing 0.5 s timing shapes miss by
  0.01-0.09 s in some runs. That happens on live too: in quiet runs, 5 of 5 pass on both live and stage, and the stage
  is faster than live on every W2 timing shape (best of 3).

### round 5 review fixes, 2026-10-14 (changes requested by the read-only reviewer; stage only)

- **W3 `-t` clusters:** any short-option cluster holding `t` takes DIR, either the rest of the word or the next word
  (`cp -rt DIR a`, `cp -vt/c/x a`, `ln -st DIR a`). Any prefix of `--target-directory` from `--t` is accepted
  (`--target-dir=DIR`, `--targ DIR`).
- **ASCII:** the Edit tool had written `PS_EXTRA_BLANKS` and two test rows as raw Unicode. Every non-ASCII character
  in the staged files is now a `\u` escape, and all five changed files are checked as pure ASCII with CRLF endings.
- **Untokenizable delete:** a segment that does not tokenize and whose command word is a delete verb is denied
  whatever its targets (`rm -rf a" "b`, `Remove-Item a" "b`). Non-shell interpreters stay exempt. The round-4 case
  `rm -f /c/x/a" "b` flips to must-fire.
- **PowerShell glued `{`:** a `{` glued to a word lifts its block out as a segment of its own and leaves `{}` in the
  word, so the arguments after the `}` stay with their command (`Remove-Item C:\x\a{b}c build` fires on `build`), and
  `ForEach-Object{Remove-Item $_}` / `%{...}` bodies are still read. `ps_split_arguments` splits before a glued `{`
  as it does before `(`, so `C:\x\a{}..` gives the target `{}..`. Free-standing blocks keep the flat cut, and their
  pairing is tracked on the same stack.
- **Length cap:** a command over `MAX_COMMAND_CHARS` (128 KB) is not parsed. W2 denies it if a delete verb appears
  anywhere in it, and W3 denies it if any write signal does (a `>`, or a write, delete or `git` verb as a word).
  Measured through the real `shell_guard.py`, the worst shape just under the cap takes 2.5 s (the PowerShell comma
  array; Bash relative targets 2.4 s), and over the cap 0.12-0.20 s, against the 10 s hook timeout. The 256 KB the
  review suggested measured about 4.5 s in-process, too thin a margin under load. The bulk of the old time was a
  pre-existing quadratic: every hit re-stripped its whole segment (`seg.strip()` per target, in W2 and W3, live too).
  The strip now runs once per segment, which takes W2 on 32k targets from 1.99 s to 0.19 s. No command in the
  40,421-call history comes near the cap.
- **Nested scan raises:** W2 denies when a delete verb appears anywhere in the text (a literal `eval 'rm -rf build'`
  is no longer lost with the reader), and W3 denies on any write signal.
- **`..` in an absolute target:** a `..` segment in an absolute delete target is denied ("name every directory").
  This covers `/c/x/../..`, `C:\x\..\..` and the brace form `/c/x/{,../../}` (the expansions are judged). `..`
  inside a name (`a..b`) is not a segment.
- **Accepted (reviewer items 8 and 9, documented, not fixed):** W3 sees only redirects, the listed verbs and
  cmdlets. Writes made through a program's own options stay unjudged: `dd of=`, `curl -o` / `wget -O`, `sed -i`,
  `tar -C` / `unzip -d`, `rsync`, `7z -o`, a PowerShell abbreviated `-Dest` (only full flag names are matched), and
  `Invoke-WebRequest -OutFile`. W3 also still reads a `>` inside a `#` comment or an embedded language's string as a
  redirection (the redirect false positive, sect. 25), which can only over-deny. Each needs its own per-tool table;
  they are left for a later round.
- **Re-measured.** Self-test 2002 -> 2034 (W2 517 -> 538, W3 232 -> 243), 0 failures. Per-call replay, 40,421 common
  calls, live vs stage: W2 264 -> 259 calls, W3 176 -> 170, still 0 stage-only denies, and live-only are still the
  5 + 6 continuation false positives. Aggregate replay with `--project-root`: only the W2 and W3 lines differ. E2E
  is unchanged.

### round 5 re-review fixes, 2026-10-14

- **Unreadable delete behind a wrapper:** the deny reads the command past `WRAPPERS`, their options, assignments and
  timeout's duration (`nested.head_command`), so `sudo` / `nohup` / `env X=1` / `exec` / `command` / `timeout 5` /
  `sudo -u root /bin/rm` with `rm -rf a" "b` are denied.
- **W3 fails closed on an unreadable write:** a segment that does not tokenize and whose command (past wrappers) is a
  write verb, a write cmdlet, `tee` or a delete verb is denied with "(not judged)": `cp a /c/outside/a" "b`, `mkdir` and
  `touch` the same, and `sudo cp ...`. This corrects the round-4 note: W3 failed open on these on live.
- **PowerShell here-strings:** the replay showed the W3 fix denying two in-root `Add-Content` / `Set-Content` writes
  whose `@"..."@` / `@'...'@` body held a stray quote. Before W2 or W3 calls a PowerShell segment unreadable,
  `shell.collapse_here_strings` replaces each here-string with `''` (at most 64 per segment). If the segment then
  tokenizes, it is judged normally. An out-of-root here-string write still fires.
- **W3's nested loop sits inside the `try`**, as W2's does, so a fault while judging nested code also takes the
  any-write-denies fallback (self-test: a scan whose code makes `judge_writes` raise).
- **The stage tree carries no `__pycache__`:** each `.pyc` was deleted by literal path, then each empty directory.
  Run the stage with `PYTHONDONTWRITEBYTECODE=1`, or copy without `__pycache__`, so none is installed.
- **Re-measured:** self-test 2058, 0 failures. Per-call replay on 40,562 common calls: W2 266 -> 261 and W3
  177 -> 171, 0 stage-only denies, with the live-only calls still the 5 + 6 continuation false positives. Aggregate
  replay: only the W2 and W3 lines differ (plus C3 / S1 counts that grew with the corpus between the two runs). The
  worst guard time under the cap is 2.3 s. E2E is unchanged.

## 25. writes stay inside the project root - W3 (class b, RETIRED from the project hooks)

**Retired 2026-10-20 (HB-0703), from the project hooks: enforced by the global write guard (`~/.claude/hooks/write_guard.py`).**
The module `rules/write/w3_outside_root.py`, its wiring in `std_guard.py` / `shell_guard.py`, its `ENFORCE` id and its
self-test cases are gone; the path helpers it shared (`w3_root`, `w3_is_inside`, ... in `hooklib/paths.py`) stay, because
G1 and F1 use them. Everything below is the history of the rule as it ran here.

User, 2026-09-28: "any write outside of the C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath is
rejected", then "Or in our case, the working directory claude has referenced" - generalizing it from
a hard-coded path to whatever project the session is in. Allow-list widened the same day: "Memory
folders should be allowed by default" and "C:\Users\ShadowEvil\.claude this entire folder should be
allowed". Recorded in `CLAUDE.md` and `environment.md` sect. 1.2.

- Hookable, and generalized on purpose - nothing about Helbreath is hard-coded, so lifting this to a
  global hook later is a copy, not a rewrite (see the scope discussion in the PM's report).
- **Root**: `CLAUDE_PROJECT_DIR` from the hook environment, else the hook input's own `cwd`
  (`w3_root()`). **Allow-list**: that root, PLUS the whole of `Path.home() / ".claude"` (`w3_allowed_
  roots()`) - covers memory, config, hooks, everything under the user's Claude directory, not just the
  one memory folder the rule started with.
- **Normalization** (`w3_resolve()`): an MSYS path (`/c/Users/...`) is mapped to `C:\Users\...`; a
  relative target is joined against the hook input's `cwd` (also MSYS-mapped) with `os.path.normpath`,
  which collapses `..` lexically - no filesystem access, so climbing above the root is caught even for
  a path that doesn't exist yet; `os.path.normcase` makes the final comparison case-insensitive, which
  is a no-op cross-platform but this deployment is always Windows. A Windows 8.3 short-name segment
  (`SHADOW~1`) is expanded via `GetLongPathNameW` (`expand_short_names()`) for every EXISTING ancestor
  in the path - never for a not-yet-existing tail, since nothing not on disk can have a short-name
  alias - and fails open (keeps the segment as typed) on any OS error. Verified live: `C:\Users\
  SHADOW~1\AppData\Local\Temp\x.txt` expands to `C:\Users\ShadowEvil\AppData\Local\Temp\x.txt` and is
  still correctly rejected (outside the root either way); `C:\SHADOW~1` (a short name that does not
  exist on this machine) is left as typed and still correctly rejected.
- **What counts as a write** - two independent checks, both wired into the SAME shared segmentation
  W2 uses (`split_top_level`/`shell_tokens`, one copy):
  - Tools: `Write`/`Edit`/`MultiEdit` (`file_path`) and `NotebookEdit` (`notebook_path`), via
    `std_guard.py`'s matcher (widened from `Write|Edit|MultiEdit` to include `NotebookEdit`), which
    runs the C++ coding-standard rules (`rules/write/cpp/`) AND W3 side by side and merges
    their verdicts with `combine_deny()` (a PreToolUse hook returns one decision; two independent
    checks on the same call must not have one silently overwrite the other - self-test proves both
    reasons appear together).
  - Shell (`shell_guard.py`, `w3_outside_root.evaluate_shell`): output redirects (`>`/`>>`/`n>`, quote-
    aware so a `>` inside a quoted `echo` argument is not mistaken for one, and with `/dev/null`,
    `NUL`, `$null` and an `n>&m` fd dup excluded); `tee`; `cp`/`mv`/`install`/`ln` (last positional, or the
    `-t DIR` / `--target-directory[=]DIR` directory when given - round 5, HB-0373 item 7);
    `mkdir`/`touch` (every positional); the PowerShell write cmdlets (`New-Item`, `Set-Content`,
    `Add-Content`, `Out-File`, `Copy-Item`, `Move-Item`, `Rename-Item`, `Expand-Archive` - named
    `-Path`/`-Destination`/`-FilePath`/`-DestinationPath` wins, else the cmdlet's own positional slot,
    with an unrecognized flag like `-ItemType` assumed to consume its own value so it is never
    mistaken for the destination); `git worktree add <path>` and `git clone <url> <path>`; and every
    delete target (via `delete_verb_targets`, a new helper factored out of `find_delete_hits` so W3
    sees ALL delete targets, not just the ones W2 flags as violations - a delete W2 considers fully
    qualified can still resolve outside the root; W2 covers HOW a delete must be written, W3 covers
    WHERE).
  - A target containing a `$variable`/`${...}`/`` ` ``/`$(...)` is not statically resolvable, so it is
    never judged as a W3 violation - logged as `W3-unresolved` instead, which W3's `decide_shell` excludes
    from denial UNCONDITIONALLY (not merely by `ENFORCE`'s contents), so it can never become
    a false block even if someone later adds it to `ENFORCE` by mistake.
- Shares W2's 2026-09-29 parser hotfix (see sect. 24): a write in a loop or `if` body (`do cp x
  C:\x`), or on a heredoc opener's own line (`cat <<EOF | tee C:\x`), used to go unseen.
- Not covered (documented, not attempted): files a program writes on its own (MSBuild temp files,
  pip, git internals); a write inside `python -c "..."`. (A write or delete inside `bash -c "..."`, `eval`, a
  literal piped into a shell and the other nested forms is judged since round 4: sect. 24 "round 4, nested shell
  code"; W3 has no anywhere test, so nested code it cannot read stays unjudged.) A subtler gap found while replaying: shell-special
  characters (a quote, a `>`) appearing INSIDE an embedded language's own string literals within a
  `python -c "..."`/heredoc argument can occasionally still confuse the shell-level quote tracker,
  since it has no notion of Python's own quoting rules - an extension of the same "embedded language"
  limitation, not a separate bug; seen twice in ~130 replayed hits (see below).
- **Self-test**: 31 cases (8 tool, 23 shell) plus dedicated checks that W3-unresolved never denies
  even if forced into `enforce=`, that W3 (both tool and shell) denies once enforced and stays silent
  otherwise, and that `combine_deny` merges a C++-standards deny with a W3 (tool) deny on the same
  call. 208 total cases across the whole file, 0 failures.
- **Replay** (this project's transcripts only - W3 is a project hook): 944 Write/Edit/MultiEdit/
  NotebookEdit calls, 94 flagged; 1,696 Bash/PowerShell calls, 29 flagged (35 target hits), 37 more
  logged as `W3-unresolved`. A hand-check of a 100-hit sample (60 + 40, overlapping) found the
  overwhelming majority - the PM's own Write/Edit calls and `>`/`cp`/`rm` targets landing under the
  SYSTEM temp scratchpad (`C:\Users\...\AppData\Local\Temp\claude\...\scratchpad\...`) instead of
  `working/.claude-working/pm/` - to be genuine, exactly what `environment.md`'s "write temp scripts
  to `working/.claude-working/<role>/`, never the system temp scratchpad" line (added the same day)
  now forbids: real positives under the new rule, not hook bugs. Two real false-positive classes were
  found and fixed during measurement: (1) an unquoted redirect target with shell punctuation glued on
  by a following subshell close (`2>/dev/null)`) did not exact-match the null-target set, fixed by
  stripping trailing `)]};,` before comparing; (2) 2 residual hits (of ~130) traced to the embedded-
  language quoting gap described above, left as a documented limitation rather than chased further.
- **Timing**: parse+resolve only (excludes Python interpreter start-up, which dominates a real
  invocation) - min 0.023 ms, median 0.135 ms, p95 0.956 ms, max 9.3 ms over 2,640 calls. The one slow
  outlier is an 8.3-short-name expansion doing a real filesystem stat; every other call is pure text
  parsing.
- Enforced like W2: `decide_write_path()` (tool) and `decide_shell()` (shell) in
  `rules/write/w3_outside_root.py` build correct ASCII PreToolUse denies once `"W3"` is in `enforce=`
  (self-test proves both), and `"W3"` is in the real `ENFORCE` by the user's call since the install.

## 26. agents do not spawn agents - W5 (class b, staged log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

CLAUDE.md "the team": "Agents do not spawn agents; only the PM dispatches" (`team_workflow/3.1-one-agent-per-role-and-model.md`, "Only the PM dispatches"; and the global
`~/.claude/CLAUDE.md`, When dispatching agents). Incident,
2026-09-28: a filer sub-agent spawned 8 agents (the 8 `Triage G3 rationale` calls in the replay).

- Hookable, log-only. A PreToolUse hook on the Agent tool sees the call before it runs, and the one fact
  the rule turns on - "is the caller a sub-agent" - is on the same event.
- **Matcher** `Agent|Task` (transcripts name the tool `Agent`; `Task` is its older name). Entry point
  `agent_guard.py` (same wiring, 10 s timeout and fail-open behaviour as `shell_guard.py`), running
  `rules/dispatch/` through the shared runner. `settings.json` has one PreToolUse entry with that matcher.
- **Signal**: `agent_id` on the hook input, present only inside a sub-agent (the same signal W1 uses). The
  PM has none and may always dispatch. `agent_type` is deliberately NOT a signal: it is also present on
  a main session started with `--agent`, which is the PM's own seat. The spawned `subagent_type` and the
  call's `description` are logged for the reader, never judged.
- Module `rules/dispatch/w5_agent_spawns_agent.py`, lifted whole from the monolith's delimited W5
  section (2026-09-29): `evaluate_agent_spawn_event` (behind `evaluate_tool`), `log_rows`,
  `decide_agent_spawn` (behind `decide`), plus its `W5_CASES` and `run_self_test()`.
  Its `MSG` entry says only the PM dispatches and to report the need to the PM instead.
- Never in `ENFORCE`. `decide_agent_spawn(..., enforce={"W5"})` builds the ASCII deny (self-test proves
  it, and proves the real `ENFORCE` does not deny).
- Self-test: 25 counted cases - 16 table cases (4 must-fire, 12 must-not-fire: the PM, an empty
  `agent_id`, `agent_type` without `agent_id`, Bash/PowerShell/Write/SendMessage/Skill with an `agent_id`,
  an empty and a wrong-case tool name), 4 malformed events, 2 log-only/enforce checks and 3
  end-to-end payloads through `agent_guard.main()` (log line to a temp path, the PM logs nothing, garbage is silent). The file passes
  414 of 414. A separate subprocess run of `agent_guard.py` under `python -I -S` (a copy layout inside
  scratch) logged one line for the sub-agent call and none for the PM, a `--agent` main session or
  garbage; it took a median 78 ms wall including interpreter start-up.
- Replay (`replay.py --pre-move --show W5`; `agentId` on a transcript record stands in for `agent_id`):
  415 Agent calls, 11 hits, 0 false positives. The transcripts split cleanly: all 11 sit in subagent
  transcripts with `agentId` and `isSidechain`, all 404 others are main-session records with neither
  (no hit the rule missed, none it invented). The 11 are 4 spawning agents, each confirmed by its
  `.meta.json` (`spawnDepth` 1): a `client` agent on 2026-09-07 that spawned an Explore (the only
  pre-move hit), a hooks agent that spawned a hooks agent, a read-only reviewer told "do not dispatch
  agents" that spawned `claude-code-guide`, and the filer's 8 general-purpose spawns.
- Policy note for enforcing: the rule text has no exception, so a read-only research helper (Explore,
  claude-code-guide) spawned by an agent counts, 2 of the 11. Whether that should be allowed is the
  user's ruling; today the message tells the agent to ask the PM.
- Not confirmed live: the replay uses the transcript's `agentId`; the live Agent-tool input has not
  been seen yet, since the hook is not installed. Confirm on the first live hit in `hits.jsonl` (`agent`
  is non-null) before enforcing.
- Enforce candidate on the mechanics alone; the two open points above are the user's to weigh.

## 27. lean on Schemata, never fill a gap ourselves - S1q, S1n (class c, log-only permanently)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-09-29: "We should always lean on Schemata to fill gaps, not fill gaps ourselves. This makes the
schemata library more robust". Recorded in `.claude/agents/sql.md` ("Lean on Schemata to fill every gap") and
`.claude/agents/server.md` ("Never write raw SQL"). It extends the same day's "Never work around a Schemata
gap" (sql.md): that one covers a workaround for something Schemata cannot do, this one covers a NEW capability
(a statement cache, multi-row or upsert DML, ...) our facade would build for itself, "however small".

**S1q and S1n stay LOG-ONLY permanently** (user decision, 2026-09-29). The PM periodically reads the hits in
`build/hooks/hits.jsonl` for Schemata reports. Neither id is an enforce candidate, and neither is ever added to
`ENFORCE`: a hit is a question for the PM ("is this a Schemata requirement?"), not an error.

- **Classification: (c) partly checkable.** Not covered by any existing id (C1-C21 police style, W1-W5 the
  workflow). The checkable part is the way a gap gets filled in this codebase: SQL TEXT built in our layer
  (S1q) and the native client library used under Schemata (S1n). Not checkable (d), and left to the PM's
  review of each hit: whether Schemata already offers the thing (a read of `external/schemata/`), and a gap
  filled with no SQL at all (a statement cache of `schemata::driver::Statement`s, a retry or pool wrapper,
  batching logic in C++). A hook sees text, not intent.
- **A build-time check would be a good companion, not a replacement.** A script under `src/tools/scripts/`
  could count the SQL literals and native-client includes in the database layer against a committed baseline
  (today: the 21 literal lines in 3 files below) and fail on growth. It sees the whole tree whoever wrote it,
  and also `src/tools/scripts/db_*.ps1` and `.sql` files, which this hook does not; this hook is the early
  nudge at the moment of the write. Not built.
- **Scope**: Write/Edit/MultiEdit of C++ (`.h .hpp .hh .inl .cpp .cc .cxx`) under `src/shared/db/`,
  `src/schema/`, `src/server/`, `src/loginserver/`. The last two are where raw SQL was already banned
  (server.md); they hold no SQL today. Never `external/`, `reference/`, `working/`, `build/`, `.backups/`.
  Not `src/client/` or `src/tools/`.
- **S1q, SQL text**: a string literal (comments never scanned) that holds a SQL shape.
  - **What is one literal**: adjacent literals `"a " "b"` are joined when only whitespace, comments, blank lines,
    a backslash-newline line splice, or one string prefix (`u8`, `u`, `U`, `L`) sit between them, so
    `"INSERT " \` newline `"INTO t"` and `u8"INSERT " u8"INTO t"` are the statement `INSERT INTO t`. INSIDE a
    literal a backslash-newline splice is removed, and the escapes `\n \t \r` count as spaces (so `"\nDELETE
    FROM t"` is the statement, not the word `nDELETE`). A string prefix in front of the FIRST part is not needed.
  - Upper case as SQL is written, so lower-case prose ("insert into {} failed", a log line in `database.cpp`
    today) never fires. Two kinds of shape:
  - **Anywhere in a literal**: `INSERT [IGNORE] INTO`, `REPLACE INTO`, `UPDATE x SET`, `DELETE FROM`,
    `SELECT ... FROM` (a `FROM` anywhere after the first `SELECT`, found in one pass over the literal) and
    `SELECT COUNT|MAX|MIN|SUM|AVG|DISTINCT|*|{`,
    `ON DUPLICATE KEY`, `CREATE|ALTER|DROP [UNIQUE|FULLTEXT|TEMPORARY] TABLE|INDEX|DATABASE|SCHEMA|VIEW|TRIGGER|
    PROCEDURE|FUNCTION|EVENT`, `TRUNCATE`, `RENAME TABLE`, `ANALYZE|OPTIMIZE|REPAIR|CHECK TABLE`,
    `LOCK|UNLOCK TABLES`, `VALUES (`, `WHERE {` / `WHERE col =|<|>|IN|LIKE|IS`, `INNER|LEFT|RIGHT|CROSS JOIN`,
    `PREPARE x FROM`, `SET SESSION|GLOBAL|NAMES|@`, `PRAGMA x`, a placeholder comparison after a SQL keyword
    (`WHERE|AND|OR|SET|ON|HAVING col = ?`), and, in any case, `information_schema` and `performance_schema`.
  - **Only as the WHOLE literal** (a fragment a builder appends; prose can say "rate LIMIT 5 exceeded", "ORDER BY
    the king", "COMMIT to memory", "unknown value = ? for {}"): a bare placeholder comparison (`" = ?"`,
    `"id = ?"`), a placeholder list (`", ?"`, `"?, ?"`; a lone `"?"` is not), `ORDER BY` / `GROUP BY` + a name
    or `{}` (+ `ASC|DESC`, more columns), `LIMIT` + a number, `?` or `{}` (+ `OFFSET`), `START TRANSACTION`,
    `BEGIN [TRANSACTION|WORK]`, `COMMIT`, `ROLLBACK [TO ...]`, `SAVEPOINT x`, `RELEASE SAVEPOINT x`,
    `CALL proc(`, `USE db`, `SHOW TABLES|COLUMNS|INDEX|CREATE|VARIABLES|STATUS|WARNINGS|DATABASES|...`.
- **S1q fires only on a NEW literal**: its normalized text (whitespace collapsed) occurs more often after the
  write than in the text the write replaces (the file on disk live; an Edit's `old_string` offline). Moving,
  re-wrapping, re-indenting, commenting or renaming around existing SQL never fires, nor does deleting SQL
  (which is the migration path: the facade's builder moving into Schemata). A second copy of a statement, or a
  changed one, does.
- **S1n, native client**: on a changed code line (comments and string contents stripped) a call to a function
  of the libmysqlclient or sqlite3 C API BY NAME (an explicit list of 114 `mysql_*` and 100 `sqlite3_*`
  functions, so our own `mysql_get_config`, `mysql_error_text`, `mysql_ping_worker` or `sqlite3_wrapper_open`
  do not match), and not when namespace-qualified (`hb::mysql_error(`, `db::mysql_info(`, `ns::inner::mysql_close(`
  are ours; a leading `::mysql_query(` is the global API and fires; `.`/`->` member calls never fire), a
  `MYSQL` or `MYSQL_*` name (`MYSQL_RES`, `MYSQL_OPT_RECONNECT`), a real SQLite constant by family (`SQLITE_OK`,
  `SQLITE_ROW`, `SQLITE_CONSTRAINT_*`, `SQLITE_OPEN_*`, `SQLITE_TRANSIENT`, ...; our own `SQLITE_CACHE_SIZE` or
  `SQLITE_BACKUP_DIR` do not match),
  `sqlite3`, `sqlite3_stmt|value|context|blob|backup`, `my_bool`, `my_ulonglong`; or an `#include` of `mysql/`,
  `mariadb/`, `cppconn/`, `mysqlx/`, `sqlite/`, `mysql.h`, `mysql_driver.h`, `mysql_connection.h`,
  `mysqld_error.h` (and the other `mysql_*.h` client headers), `mysqlclient`, `sqlite3.h`. `<schemata/mysql.h>`
  is Schemata's own header and is fine, as are `mysql_binary_collation`, `mysql_model_problems()` and
  `mysql_persistence_backend`. Today the tree holds none of it.
- **Message** (both ids): "this looks like filling a Schemata gap - do not build it here. Raise it with the PM
  as a requirement for Schemata instead" (sql.md, server.md). The PM files the requirement
  (`schemata_requirements.md`) or says why it is not one.
- **Module** `rules/write/s1_schemata_gap.py`, next to W3 (own path scoping, own read, diff and lexer use; it
  is not in `rules/write/cpp/` because it polices the DB layer under `src/server` and `src/loginserver` by
  a different rule than C1-C21). Wired by one line in `std_guard.py` (`{"write": (cpp, w3_outside_root,
  s1_schemata_gap)}`), two in `hooklib/selftest.py` (the import and the module tuple), and the replay.
  `settings.json` is unchanged: `std_guard.py` already runs on every Write/Edit/MultiEdit.
- **Cheap by design, and a true superset**: a prefilter looks for anchor words (`SELECT`, `INSERT`, `WHERE`,
  `LIMIT`, `COMMIT`, ... and a placeholder mark next to `=<>,`) in the changed lines with 2 lines of context,
  GROWN to every whole literal they touch (a raw string, a run of adjacent literals across comments, blank
  lines, splices and prefixes, a backslash continuation). The escapes `\n \t \r` in the window are read as
  spaces first, so a keyword right after one is still an anchor (`"\nDELETE FROM t"`, `"\tSELECT ..."`,
  `"\nCOMMIT"`; a plain `\b` reads them as the word `nDELETE`). Every shape above holds one of the anchors, and
  every literal a write changes lies inside the window, so the full literal scan runs only when the window can
  hold a hit. Written to take time about proportional to the text, not proven so: blank-line gaps go through a
  cache and a raw string is added once (a first cut was quadratic on 100,000 blank changed lines and never finished). Non-vacuous, by
  mutation: the old newline-blind prefilter fails 30 self-test cases, dropping the escape reading 6.
- **Size cap and hostile input**: a hook past its 10 s timeout is an allow, which could cost W3 its deny on the
  same call, so a text (the file on disk, the new text, an Edit's old or new text) over `TEXT_MAX_CHARS` (1 MB;
  `world_runtime.cpp`, the largest file, is 0.5 MB) is skipped before any diffing. Under it the scans are written to be about linear; that is backed by the timed
  hostile cases below, not by a proof.
  Timings, hostile inputs each in its own process (`measure/hostile.py`, before the fixes then after):
  100,000 `SELECT` in a 700 KB raw string 3.17 s -> 0.27 s; a 1.4 MB literal of `SELECT` 6.90 s -> 0.00 s
  (skipped); 100,000 blank changed lines over 40 s (never finished) -> 0.10 s; a 1.4 MB literal 0.18 s -> 0.00 s;
  the slowest case now, 100,000 `UPDATE x` in a literal, 0.66 s; a 950 KB literal 0.15 s; 100,000 unterminated
  `R"(` 0.04 s; 100,000 `mysql_zz(` calls 0.25 s; 900 KB after `UPDATE` or `SET` 0.6 s; 200,000 adjacent
  literals (800 KB) 0.43 s through `evaluate_tool` (`literals()` alone: 3.78 s -> 0.64 s, and 12.4 s in the
  reviewer run, which called it repeatedly; `measure/join_before.py`: joining had rebuilt the growing
  joined string for every adjacent literal, now the parts are collected and joined once). The self-test runs
  six near-cap cases against a 2 s budget (`HOSTILE_SECONDS`, about 3x the slowest), which a quadratic
  regression would blow.
- **The line diff S1 shares with the C rules is bounded** (see the subsection below): S1's size cap alone did
  not bound `changed_lines`, so the bound went into `cpp_source`.
- **Census** (all 70 current database-layer files, each judged as a new Write): S1q 21 literal lines in 3
  files, S1n 0. Every one is existing facade or schema-library code: `src/shared/db/database.cpp` 13 (the
  field-map builder: INSERT, UPDATE, DELETE, SELECT, COUNT, MAX, WHERE, ORDER BY, LIMIT and the `", ?"` marks),
  `src/shared/db/connection.cpp` 3 (the `SET SESSION` statements and the `information_schema` default schema),
  `src/schema/ensure.cpp` 5 (channel stamp read, `information_schema` table count and list, the backup
  `CREATE TABLE ... LIKE` and `INSERT ... SELECT`). `src/server/` and `src/loginserver/`: 0. These are the
  false-positive risk of a naive rule; the new-literal test is what removes it.
- **False-positive test against those (26 literals), live against the files on disk**: a trailing comment
  added to each line holding SQL: 26 edits, 0 fired (naive changed-line matching fires 26); the same line
  indented: 26, 0 fired; the literal really changed (` UNION SELECT * FROM z` appended): 26, 26 fired.
- **Replay** (this project's and the pre-move transcripts, 7,676 Write/Edit/MultiEdit calls, of them 2,053
  Edit/MultiEdit and 39 Write on database-layer C++): S1q 7 calls (3 Edit, 4 Write; 34 lines) and S1n 3 calls
  (2 Edit, 1 Write; 6 lines), unchanged by this round. Hand-checked, all 10 are true positives, 0 false:
  - Edits, 2026-09-08 to 09-16, `src/shared/db/database.cpp`: three calls adding
    `SELECT COUNT(*) FROM {} WHERE typeof(applied_at) = 'text'` and
    `UPDATE {} SET applied_at = unixepoch(applied_at) WHERE {}` (a migration-timestamp repair built in the
    facade), and two calls with `sqlite3_busy_timeout` / `sqlite3_column_*`: the SQLite-era layer, exactly what
    the rule now routes to Schemata.
  - Writes: whole-file rewrites of `database.cpp` (2026-09-16 and 2026-09-29), `connection.cpp` and
    `ensure.cpp` (2026-09-29). Offline a Write is judged as a new file, so every SQL literal of an existing
    file counts as new and these overstate the live figure (live, a Write is diffed against the file on disk
    and reports only what it adds). The tightened patterns add 2 lines over the first staging (the `", ?"`
    marks of the two `database.cpp` rewrites, true).
  - Volume: 3 Edit hits in 2,053 database-layer edits (0.15%). With the added shapes the corpus now shows the
    narrowing once: two 2026-09-15 `database.cpp` Edits carry a `ROLLBACK` / `PRAGMA journal_mode` literal
    that was already in the old text, one of them on a changed line - naive changed-line matching would fire
    on it (4 calls), S1q does not (3). The live test above shows the rest.
  - `--show S1n` and `--show S1q` now print the real hit count (the line printed `len(shown)`, the C++ list,
    so S1n showed 0).
- **Self-test**: 98 table cases (S1q 44 must-fire and 18 must-not-fire, S1n 21 and 15, over all four
  directories plus client, tools, util, external, reference and non-C++ paths; the multi-line ones have no
  `ORDER BY` to hide behind; six keyword-after-escape cases; four joined-literal cases), 14 edit cases
  (unrelated edit, re-wrap, re-indent, comment between parts, new shape, second statement, second copy, SQL
  into a clean function, a change on a far line of a raw string and of six adjacent literals,
  whitespace-only), 3 window-growth checks, a MultiEdit, 7 malformed events, 6 hostile near-cap cases against a
  2 s budget, 3 size-cap cases (a Write over the cap is skipped, one under it is found, an Edit whose old text
  is over it is skipped), the log rows, the ASCII messages and the deny path (log-only never denies, a forced
  `enforce={"S1q"}` denies alone): 134 counted. Non-vacuous, by mutation: without window growth 2 cases fail,
  without fragments 10, with prefix-style client matching 6, with the old loose `= ?` / `LIMIT n` /
  `ORDER BY` shapes 3, without the escape reading 6, without the size cap 2, without the `::` lookbehind 2,
  with a loose `SQLITE_[A-Z0-9_]+` 1, without the string-prefix join 1 and without the splice/prefix join 3.
  Through `std_guard.py` as a subprocess an Edit adding `DELETE FROM` to `src/shared/db/database.cpp` logged
  one `S1q` row (`mode: log-only`) and S1 printed nothing.
- **Cost**: an Edit of the 500 KB `world_runtime.cpp` with no SQL near the change: 7 ms (read, apply, diff),
  against the C++ rules' 118 ms on the same edit; `database.cpp` 0.3 ms. An edit that does add SQL near the
  change runs the full scan: 112 ms on `world_runtime.cpp`, 7 ms on `database.cpp`.
- **Known evasions and limits** (a nudge, not a wall): lower-case SQL (`select * from t`) - deliberate, or every
  log line saying "insert into" fires; SQL assembled from fragments none of which is a shape above, or read
  from a data file or config; a lone `"?"`; a sqlite3 function newer than the list; a write through a shell
  (`sed -i`, a Python one-off), which no Write/Edit hook sees; the C++ scope only, so `.ps1` and `.sql` are not
  judged; and the reverse, UPPER-CASE prose that is itself a whole-literal fragment or a shape (a log line
  `"COMMIT"` or `"UPDATE x SET ..."`) fires, a known false-positive class left as it is because a hit is only a
  question for the PM. The build-time baseline check above closes most of the evasions.
- **Scope ruling**: project-only. It names Schemata and the four directories of this project's database layer;
  nothing about it belongs on a machine-wide hook.

### `src/schema/` joins the C++ scope (user, 2026-09-29)

`hb_schema` (`src/schema/`, the SQL agent's, 10 C++ files) was not in `SRC_AREAS` (`hooklib/cpp_source.py`), so
none of C1-C21 policed it. Now it is: `SRC_AREAS` gains `"schema"` and `rules/write/cpp/__init__.py`'s self-test
pins `repo_rel` for `src/schema/` `.cpp`/`.h` (and not `.vcxproj` or `src/props/`).

- **Census, every current `src/schema/` file judged as a whole-file Write** (before: 0 of 10 files policed;
  after: 10 of 10): C2 9 files / 42 lines, C3 5 / 23, C4 1 / 2, C8 6 / 6; every other C rule 0. Whole-file is
  the upper bound: live, a rule reports only the lines the write changes.
- **Can any C rule deny? No.** `ENFORCE` is `{"W2", "W3"}`; `decide_source` denies only an id in it and the
  self-test fails if `ENFORCE` holds anything else. Of the 10 files, 0 would deny; an end-to-end run of
  `std_guard.py` on a Write to `src/schema/` with C2, C12, C15, C17, C18s and S1q content logged 6 log-only rows,
  printed nothing and exited 0. W3 (write outside the project root) does not fire on `src/schema/`, inside the
  root; W2 is for shell deletes. So no rule in the hooks blocks an sql-agent edit there.
- **Replay delta**, same corpus (7,655 calls), old `SRC_AREAS` against new: C++ judged 4,579 -> 4,589 (+10
  calls in `src/schema/`). C2 2,342 -> 2,349 calls (+7; lines 3,665 -> 3,675, files 188 -> 193), C3 240 -> 243
  (+3; lines 852 -> 871, files 64 -> 67), C4 21 -> 22 (+1; lines 53 -> 55, files 14 -> 15), C8 46 -> 49 (+3;
  lines 46 -> 49, files 37 -> 40); every other C rule and W1, W2, W3, W5 unchanged.

### the line diff is bounded (`cpp_source.changed_lines`, 2026-09-29)

The line diff every C rule and S1 use (`difflib.SequenceMatcher(..., autojunk=False)`) was unbounded, and a
hook past its 10 s timeout is an allow (W3 would lose its deny on that call). Measured on
`src/server/world_runtime.cpp` (11,736 lines then, 11,942 now): a Write changing every 7th line took **59.9 s**
live, a repetitive 500-line rewrite 2.8 s (1,000 lines 20 s). Cost is not the span but the duplicated lines, the
reordering and the length of the old side: two edits 10,000 lines apart cost 0.2 s. Two earlier bounds were
found unsound by review, each by a shape it did not count: an estimate from the differing lines (a pure reorder
has none: 4.5 s for 8,000 lines with adjacent pairs swapped, 11.6 s for 11,736, 9.2 s for 12,000 random lines
over an alphabet of 8), then pairs times searches (it ignored that every search walks the whole old side: 11,700
old lines against 4,402 new took 4.6 s, 30,000 took 12.9 s, 49,000 took 20.1 s, and a 40k/3k gap between two
anchors 8.9 s). The current bound is the third; the evidence for it is its derivation plus the timed shapes
below, and a further shape could still find a gap.

- **The bound** (`hooklib/cpp_source.py`): `diff_cost(old, new)` = (pairs of equal lines + old lines) x
  (2 x min(old lines, new lines) + 1). One longest-match search of difflib walks every old line and every pair of
  equal lines, so it costs at most old lines + pairs (the loops in `find_longest_match`; this is the reasoning,
  read from the difflib source, not a proof of the whole of difflib); each search either finds a block (at most
  min of the two lengths) or ends a branch, so there are at most 2 x min + 1 of them. Measured, difflib costs
  about 20-40 ns per unit of it (an observation, not a guarantee), so `DIFF_EXACT_MAX` (20,000,000) is about
  0.4-0.8 s at the bound. The bound is loose for a clean span with a few far-apart edits (few blocks), which is
  why past it there is a fallback rather than "all changed".
- **What runs, after trimming the common head and tail**: a span over `DIFF_SPAN_MAX_LINES` (50,000) is all
  changed; a span with `diff_cost` at most `DIFF_EXACT_MAX` goes to difflib, exactly as before; past it the lines
  that occur exactly once on each side are anchors, the longest in-order run of them is kept (a reorder keeps the
  larger part), and only the gaps between kept anchors are diffed, each charged its own `diff_cost` plus
  `DIFF_GAP_COST` to ONE shared budget of `DIFF_EXACT_MAX`; a gap that would exceed the budget counts as all
  changed. An over-report, never a miss. The work is difflib runs kept within that budget (by the bound above)
  plus passes over the lines and the anchors (a `Counter`, a longest increasing run in O(n log n)), which are
  not separately timed beyond the shapes below. A pure reorder reports at least one line of every displaced pair
  (the kept run holds one, the other is a gap insert).
- **Computed once per call**: `changed_lines` keeps the last two texts and their result (`LAST_DIFF`; one hook
  call is one process), so S1's `texts_for` and `cpp_source.build_source` no longer diff the same texts twice; it
  hands out a copy. The worst input through the whole `std_guard.py` was 24.0 s (two full diffs); now 0.46 s.
- **Identical on normal edits, proven three ways** (`measure/diff_equiv.py`, run 2026-09-29 on the final code):
  (1) the 4,463 C++ Edit/MultiEdit calls of the real corpus, live `changed_lines` against staged: 4,463 identical,
  0 past `DIFF_EXACT_MAX`; (2) 4,128 random 1-6 line edits, inserts and deletes anywhere in the 344 current `src/`
  C++ files (far-apart included, 95 spans over 1,000 lines): 4,128 identical, of which 110 are past
  `DIFF_EXACT_MAX` and so take the anchored path, and still match live difflib exactly; (3) the replay with the
  previous round's staged `changed_lines` patched in against the final one: every C1-C21 line, S1q (7 calls, 34
  lines), S1n (3 calls, 6 lines) and the call counts identical (`measure/replay_round6_before.txt`,
  `replay_round6_after.txt`; the only differing line is the W3 timing line).
- **Timings**, `measure/adversarial.py` (the round-5 bound, then the final one): 11,700 old lines against 4,402
  interleaved new 2.53 s -> 0.006 s; 30,000 old 13.0 s -> 0.049 s; 49,000 old 22.6 s -> 0.042 s (each reports
  the same 2,202 changed lines, all true); a 40k/3k gap between two anchors 6.7 s -> 0.033 s (it now reports all
  3,002 lines, an over-report; the exact answer was 2,002). The shapes the round-5 bound already handled, with
  the round-4 bound before them: 8,000 unique lines with adjacent pairs swapped 4.73 s -> 0.011 s; 11,736 unique
  lines, same 14.5 s -> 0.011 s; two independent 12,000-line sequences over an alphabet of 8 9.04 s -> 0.009 s
  (all lines reported, which is right: nothing aligns); the every-7th rewrite of 12,000 lines 0.05 s, exactly the
  1,715 true changes; `world_runtime.cpp` every 7th line, live 59.9 s -> 0.050 s (1,706 reported, all true). The
  whole staged `std_guard.py` on `world_runtime.cpp` rewritten every 7th line 0.46 s, pair-swapped 0.51 s (C rules
  ran; W3 denied it only because the staged tree is not that file's project root). A benign one-line Edit of the
  same 526 KB, 11,942-line file (`measure/benign_edit.py`): `changed_lines` 0.004 s, the whole `std_guard.py`
  0.13-0.14 s.
- **Self-test (11 counted diff cases replacing 4, plus 4 for breadcrumbs, in `rules/write/cpp/__init__.py`)**: a
  small edit gives exactly `{1, 5, 6, 10}`; two edits 3,000 lines apart in a 3,200-line repetitive file give
  exactly those two lines, over the bound, so through the anchors; eight timed shapes, each under 1 s
  (`DIFF_SECONDS`), each asserted over `DIFF_EXACT_MAX` so the guard is exercised, and each reporting every truly
  changed line: the every-7th 12,000-line rewrite, the repetitive 500-line rewrite, adjacent pairs swapped in
  8,000 and in 11,736 unique lines (at least one of each pair reported), two independent 12,000-line alphabet-8
  sequences, 11.7k and 30k old lines against 4.4k interleaved new lines (the shape that beat the second bound), and
  a 40k/3k gap between two anchors (the header, trailer and fresh lines all reported); a memo case (repeat calls
  with the same texts do not diff again, and a caller's edit of the result does not reach the memo); and a
  breadcrumb group: a C rule that raises leaves a breadcrumb naming it and never its message, the rules after it
  still run, and 20 calls of it leave exactly `BREADCRUMB_REPEAT_MAX` rows.
  Non-vacuous, by mutation: with the second bound (pairs x searches) the three new shapes fail (2.6 s, 11.6 s and
  5.6 s against the 1.0 s budget, and none is over the bound).
- **Consequence to know**: past the bound the parts that could not be diffed within the budget count as changed,
  so the C rules can log hits on lines the write did not touch (log-only). Only mass edits of a large repetitive
  file reach it; normal edits do not.

## 28. art scaling is nearest neighbour or a high-sharpness resample - A1c, A1b, A1d (class c, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-10-03: "no art scaling without using nearest neighbor or a high sharpness upscale/reduction to
ensure quality". Recorded in CLAUDE.md (code section, "Any art scaling is nearest neighbour or a high-sharpness
resample, never plain linear") and `coding_standards/ui-kit.md` ("How art is scaled"): offline bakes and in-client
draws alike, Lanczos-class for reductions, plain bilinear/box not acceptable, the UI authored for 1440p at 150%.

- **Classification: (c) partly checkable.** Not covered by an existing id (C1-C21 police style, W1-W5 the workflow;
  CLAUDE.md "resize art ON THE ASSET" has none). The checkable part is the place a filter is CHOSEN, which is
  nearly always a literal: SDL's texture scale mode in `src/client` (A1c) and the `resample` / `method` /
  `interpolation` argument of a Pillow or OpenCV resize in a written `.py` file or an inline script (A1b a soft
  filter named, A1d none named). Not checkable (d), left to review: the sharpness of a hand-rolled resampler (a
  kernel written in C++ or numpy); which filter a draw ends up with when the mode is set elsewhere (a texture's
  mode is runtime state, A1c sees only the line that sets it); art made by an external tool (ImageMagick, ffmpeg,
  the Workbench); and whether a given Python resize is art or a view (the exemption below is a heuristic).
- **Build-time or git fits the C++ half better, a bake helper the Python half.** A hook sees only edits, so the
  one existing offender (the census below) was never an edit it could have caught. A one-line tree check in the
  build/verify script (`rg SDL_SCALEMODE_LINEAR src/client` against an allow-list of file:line) would judge the
  whole tree on every build, and a pre-commit hook would judge exactly the staged change; either would make the
  A1c hook a courtesy. For Python the strongest enforcement is not a check: one shared `resample()` helper under
  `src/tools/` that names Lanczos/nearest, so a bake never chooses a filter at all. The hook stays the early
  warning while agents write the code; the PM weighs the build check.
- **Scope: a PROJECT hook, built generalized.** This could be a global hook because the Python half is
  project-agnostic: "never resize art with a bilinear/box/default filter" is the user's art-quality standard and
  holds for any image script on this machine, and `python_rel` / `scan_python` read no project path (the one
  project-specific part is `CLIENT_PREFIX`, the SDL3 renderer under `src/client/`). A global install needs the
  user's approval (global-hooks rule, 2026-09-28) and a split: the Python half global, the C++ half per project.
- **Where it hangs.** One module, `rules/write/a1_sharp_scaling.py`, registered with the write action in
  `std_guard.py` (Write/Edit/MultiEdit of C++ in `src/client` and of any `.py`) and in `shell_guard.py` (the
  inline-script text of a Bash/PowerShell command, the same dual face as W3). `settings.json` needs no change: both
  entry points are already wired. New library: `hooklib/py_source.py` (comment/string masking, call arguments).
- **A1c**: a CHANGED line in `src/client/*.{h,cpp}` that selects plain linear sampling: `SDL_SCALEMODE_LINEAR`,
  SDL2's `SDL_ScaleModeLinear` / `Best`, `SDL_HINT_RENDER_SCALE_QUALITY`, or a soft stb_image_resize filter
  (`STBIR_FILTER_BOX|TRIANGLE|CUBICBSPLINE`). Comments and string contents are ignored; a `#define` line is
  scanned (review fix, 2026-10-03: preprocessor lines were skipped wholesale); a comparison (`mode ==
  SDL_SCALEMODE_LINEAR`, a log label) reads a mode and is not a selection. Exempt: ONLY the world anti-aliasing
  selector expression itself - `<..>antialias<..> ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_PIXELART|NEAREST`, one
  line or wrapped within two lines either side (`sdl_renderer.cpp:376`) - and a `scale-ok` waiver. Review fix:
  the exemption used to be "the line or the two before it mention `antialias`, `world_mode` or
  `world_scale_mode`", which also excused a new LINEAR line just after :376 and any `world_mode_*` variable; now
  only the LINEAR token inside the selector match is excused, so those fire. NEAREST and PIXELART never fire (the
  1:1 composited targets). The waiver is `scale-ok` in a comment on the line OR in the run of comment lines
  (up to 3) directly above it (`// scale-ok: <why>`; Python `# scale-ok: <why>`), parsed by the shared `hooklib/waiver.py`
  (sect. 30 "Waiver"): a real comment token leading with `scale-ok:` and a non-blank reason (a bare marker, one with
  blanks only, one inside a string and `// not scale-ok:` no longer waive; the unbroken-run scan upward is what A1 already
  did, so only the marker test changed; an inline `python -c` script is lexed with the shell's outer quotes blanked,
  2026-10-05); the client agent already writes
  it above the line at `sdl_renderer.cpp` (the `smooth ? LINEAR : NEAREST` texture path), which is why the census
  now reads 0.
- **A1b**: `.resize(` / `.thumbnail(` / `ImageOps.fit|contain|cover|pad(` / `cv2.resize(` whose filter argument
  (`resample=`, `method=`, `interpolation=`, or the positional slot) is BILINEAR, BOX, HAMMING, LINEAR, a
  `cv2.INTER_LINEAR|AREA`, or the integer values of those (Pillow 2 4 5, OpenCV 1 3). Lanczos, nearest,
  antialias and bicubic pass. A filter name bound once (`RS = Image.BILINEAR`) is resolved through ONE alias
  map built per text on first use (review fix: it was rescanned per call, quadratic: 2,000 calls in 72 KB took
  10 s, a 5,000-call heredoc 29 s). An argument this reader cannot resolve (a function parameter) is "unknown"
  and passes. A bare integer is a Pillow filter only in the `resample=` keyword form or when the size argument
  is a tuple/list literal (review fix: `self.resize(3, 4)` in a PIL-importing file fired); a call whose receiver
  is `self`/`cls`, whose size argument is a bare number or is missing is not a Pillow call at all and is skipped
  (also for A1d). Accepted miss: `im.resize(size, 4)` (a bare-name size and a positional int) - if it cannot
  tell, it does not fire. **A1d**: the same calls naming no filter at all; Pillow's default depends on its
  version and the image mode, cv2's is linear.
- Python gate and exemptions: A1d needs a `PIL` / `cv2` import (or `Image.open|fromarray|new`) in the text, so
  `arr.resize((3, 3))` and a class's own `resize()` never fire; A1b may also fire on a qualified `Image.BOX`
  with no import in a snippet. A script is a PREVIEW, not art, and skipped, when its text or file name says
  screenshot / `.jpg` / `quality=` / contact / preview / review / annotate / view-only / `ImageDraw` AND it never
  names an art destination (`stage/`, `.hba`, bake, assetc, ui_kit, UI Assets). Like the C++ rules, only calls on
  lines the write changes are judged (diff against the file on disk; offline an Edit is its new_string against
  old_string). A write that adds neither a resize call nor a filter name is not judged at all (a prefilter on the
  added text).
- Inline scripts: a Bash/PowerShell command is scanned only when one of its shell SEGMENTS is a Python run - the
  command word is `python`/`python3`/`py`/`pythonw` (any path, `.exe`) and it takes `-c`, `-` (stdin) or a
  heredoc (`hooklib.shell.split_top_level`, `shell_tokens`, `heredoc_openers`). Review item, done: Python that
  is only QUOTED by another command - a `git commit -m "... python -c '...Image.BILINEAR'"`, a heredoc commit
  message, an `echo`, a `grep` pattern - has a different command word and no longer fires A1b. Still a known
  false-positive class: a python run whose own text quotes resize code as DATA (a hook author's fixtures, a
  patch script). A shell command past 300,000 characters is skipped.
- **HB-0371, the shell timing case, 2026-10-06.** `A1 shell took too long on 20000 unclosed resize calls` (`python -c "`
  + `im.resize(` x 20,000, one 200 KB word) took 1.3-3.0 s against `HOSTILE_SECONDS` (2.0 s) and failed about one run
  in two. The cost was not A1's: `inline_python` and `inline_lex_text` each tokenize the segment, and shlex is
  quadratic in a word's length (1.4 s per tokenize here). With the linear `hooklib.shell.word_spans` (sect. 24 "round
  4") the case takes 0.14-0.20 s (20 in-process runs, median 0.15 s; live 1.42-2.23 s, median 1.97 s), so the 2.0 s bound
  stays and has about 10x headroom; the full self-test passed 10 of 10 runs. A1's code is unchanged, and its replay
  is identical on every call.
- Never in `ENFORCE`; `decide(..., enforce={"A1b"})` builds the ASCII deny (self-tested, and the real `ENFORCE`
  does not deny).
- **Self-test: 182 cases in the module, 789 across the suite, 0 failures** (`python -m py_compile` clean). 115
  table cases (A1c 20 must-fire / 22 must-not-fire, A1b 17 / 28, A1d 10 / 18), 21 shell cases (9 / 12), 6
  Python and 4 C++ edit cases, a MultiEdit, 3 on-disk diff cases, 9 malformed events, 7 hostile inputs against a
  2 s budget (worst 0.3 s) and 7 + 1 bare-name inputs against a 0.5 s budget (5,000 calls each, in a Write and in
  a heredoc; 0.04-0.11 s), the size cap, log rows, ASCII messages and the deny path. Each review fix has cases
  and a mutant that fails them (checked by monkeypatching the old behaviour back: the quadratic alias scan
  fails the five bare-name budgets at 17-32 s each; integers-always-filters fails 7 cases; the old broad AA
  context fails 6; skipping `#define` fails 2; "any python mention is inline" fails 4).
  Must-not-fire includes the world AA ternary verbatim from `sdl_renderer.cpp:376` (one-line and wrapped, with
  `: NEAREST`, with `m_settings->antialiasing`), the 1:1 NEAREST targets (light, shadow mask), PIXELART,
  `world_scale_mode`, a comparison, LINEAR in a comment or a string, a waiver on the line or above it,
  `src/server`, `src/shared` and a `working/reference/` path. Must-fire includes a LINEAR line right after the
  selector, `world_mode_blur = LINEAR`, `bool antialiasing; ... LINEAR`, and `#define X SDL_SCALEMODE_LINEAR`.
- **Replay** (`replay.py --pre-move`, 6,095 Write/Edit/MultiEdit and 23,389 Bash/PowerShell calls; the transcripts
  hold 134 Pillow resize/thumbnail calls outside this hooks session): A1c 0 hits, A1b 0, A1d 1, hand-checked.
  The 134 split: 98 name NEAREST or LANCZOS, 0 name a soft filter, 36 name none, of which 35 are screenshot
  previews (exempt) and 1 is `sheet.paste(im.resize((480, 360)))`, a contact-sheet montage, a false positive. The
  replay prints more (3 A1b, 10 A1d at the time of writing): every other row is this hooks session's own fixtures
  and probes (heredocs that quote resize code as data, above), and the number grows as the session does. History is
  clean because agents already name NEAREST/LANCZOS.
- **Census** (the 5,101 current files under `src/`, `working/`, `stage/`, `external/`, `build/`, `.claude/`, each
  a whole-file Write): 0 hits. The one it found earlier, `src/client/sdl_renderer.cpp` (`smooth ?
  SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST`, ~line 1339-1342), now carries the client agent's `// scale-ok:`
  comment above it ("`smooth` is asked for only by procedural gradients ... UI art draws through the sharp
  pre-resample path"), so the waiver is honoured. Correction of the earlier note: `smooth_backdrops` is no
  longer in the working tree (the client agent removed it); that `smooth` parameter is what remains, and it is
  the one place the client is replacing with the sharp pre-resample path. Python: 8 files hold a resize call; 6
  already name a sharp filter and the 2 default ones are `working/.claude-working/contact_sheet.py` and
  `annotated_sheet.py`, view-only sheets the preview heuristic skips (without it: 2 A1d). Git history: of the three
  commits that ever added a `SDL_SCALEMODE_LINEAR` line, the AA selector lines are exempt and the `smooth`
  line is the hit; the `world_mode_name` comparison is not a selection.
- Cost: the module adds about 5 ms of import to every Write/Edit and shell call (median of 30 alternating
  subprocess runs, with start-up, 2026-10-03 after the fixes: a client C++ Edit with no scale mode +16 ms, a
  500-resize Python Write +21 ms, a shell call with inline Python +12 ms, a plain shell call +18 ms). The
  prefilter keeps the C++ half from building a second Source for an edit that does not mention a scale mode.
- Open for the user, before any enforcing: (1) is bicubic "high sharpness"? It passes today (Pillow's own default
  is bicubic and the standard names Lanczos only as an example); (2) is PIXELART (SDL 3.4's sharp-edged
  nearest) acceptable? It passes, as the world's non-AA mode; (3) the `scale-ok` waiver is a convention this
  rule invented that the client already uses, not yet written into CLAUDE.md; (4) whether the world AA LINEAR
  stays sanctioned.
- **Waiver parser change, measured 2026-10-05 (the shared `hooklib/waiver.py`, sect. 30 "Waiver").** `scale-ok` used to
  match as a bare substring anywhere on the line (a bare `// scale-ok:`, a marker inside a string, `// not scale-ok:`);
  it now needs a real comment token leading with `scale-ok: <why>`. 23 new cases (A1c 9, A1b/A1d 9, inline shell 5: empty
  and blank reason, marker in a string, `not`, a block comment, a raw string, `//scale-ok:` accepted, heredoc and `-c`).
  The three waivers in `src/client` (`sdl_renderer.cpp:345` and `:1734`, `teleport_smoke.cpp:262`) all carry a reason and
  still waive: a whole-tree census of 410 `src` files (`.cpp .h .py`) through the old and the new modules is identical, 0
  hits. Replay, same 6,613 calls before (live) and after (stage): A1c 0 -> 0; A1b 4 -> 16 calls and A1d 11 -> 13 calls,
  all shell. The 14 new rows are shell commands of 2026-10-05 that embed this change's own test-case text
  (`py("im = im.resize(...) # scale-ok: ...")` inside a Python test script): the old substring waiver hid them, the new
  parser correctly sees the marker inside a string. All 14 hand-checked: none is a real resize, so 0 real, 14 false
  positives of the long-standing "rule text quoted inside a script" kind (the 4 / 11 old rows are the same shape). No
  existing source relies on a bare waiver.
- **Inline waiver lexing, review lows fixed 2026-10-05.** An inline `python -c "..."` script is lexed for its `#` comment
  from a text where (1) the quotes escaped inside the shell string stay QUOTES for the Python lexer (a backslash-escaped one in
  Bash; a backtick-escaped or doubled one in PowerShell, which `evaluate_shell` selects from the event's own tool name), so a
  `# scale-ok: why` inside `s = \"...\"` is a string, not a comment and does not waive (it used to be blanked to spaces and read as
  a comment); and (2) only the `-c` of a PYTHON command word opens the script (`inline_lex_text` walks `split_top_level`
  segments; one that does not tokenize because of a PowerShell escape is read by its head), so `git log -c "x"; python -c "...
  # scale-ok: why"` keeps its valid waiver and two `python -c` in one command each get theirs when they sit on separate lines (on one physical line a `#` waiver in one script also covers the other, since a waiver is line-granular; log-only, accepted). The call scan itself (which text
  the resize regexes read) is unchanged. 22 new cases (Bash 9, PowerShell 9, comment-line 4); each has must-fire and
  must-not-fire. A regression to the old lexer fails 8 of them. BARE_SECONDS (the bare-name timing budget) is now 1.0 s, the
  quadratic version it guards against took 29 s and load noise has been timed at 0.43 s.
- Not ready to enforce. The mechanics are sound (fail-open, ASCII, 0.3 s worst case, linear in the input), but the
  history has no real violation to prove precision on, the Python preview exemption is a heuristic with one
  measured miss, and the waiver convention is not yet in CLAUDE.md. Run log-only for a week of live client work
  and read the A1c rows; enforce A1c only after the waiver convention is in CLAUDE.md.

## 29. every popup has a button, and a waiting popup gets its Cancel late - P1d, P1k (class c, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-10-03: "all popup dialogs need to have an OK or some kind of button, not "esc to do action" type of
thing. Escape should be an option, and any action button requested by the user should be boldened to represent an
action the user should take. But when disconnected or unable to login, a button would be nice along side the ESC
key". Same day, a second clause: "The button should only show when N seconds have passed and allows the player to
cancel, returning to the character screen or login screen. Further more, any "waiting for..." screen should only
have a button after N seconds, as a standard rule." Recorded in `coding_standards/ui-kit.md` sect. 14 ("Every popup
has a button", "Waiting popups get their Cancel late").

- **Classification: (c) partly checkable.** Not covered by an existing id (C1-C21 police style, W1-W5 the
  workflow). The prompt text is `lang.json` inside `general.hba`, edited through the Workbench, so no Write/Edit
  ever shows it. What a write to `src/client` does show is the popup CLASS and its dismissal code.
  - **Checkable (P1d, P1k).** A popup built in a `.cpp` that has no kit-button draw call anywhere in the file
    (this also covers a waiting popup that never grows a Cancel); a localization key whose name is a keystroke
    prompt.
  - **Not checkable (d), left to a test pass.** Bold on the action button (which button is "the action" is a design
    judgement; `draw_kit_button` takes a font argument, and every popup today passes `dialog_font_label`);
    "Esc does what the dismiss button does" (semantic); the waiting popup's Cancel appearing only after N seconds
    (a runtime gate on an elapsed timer, with no marker a write hook can see); that the delay is ONE shared constant
    (a tree-wide property, not a property of one write, and the constant does not exist yet to name); that Cancel
    returns to the screen the wait started from (control flow across screens). Inventing a constant name or a
    "cancel_after" pattern to grep for would be a rule fitted to code that is not written yet.
- **A test-agent UI sweep, then a build check, fit the rest better than a hook.** The test agent drives the bridge:
  open each busy / waiting state (connect, create, delete, enter world), `hb_widgets` at t=0 (no Cancel) and after N
  seconds (a Cancel is listed), press it and read the screen (login or character select), press Esc on every
  message popup and compare with the button's result, and read the label font of the action button. Once the shared
  delay constant exists, a one-line build/verify check (`rg` for a second literal delay in `src/client`, and that
  every `show_busy` caller is on the one constant) judges the whole tree on every build.
- **Scope: a PROJECT hook.** Everything it reads is this repo's client: `src/client`, `notification_dialog`,
  `dialog_tier::modal`, `draw_kit_button`, `lang::get`. Nothing in it generalizes to another project, so it is not a
  global candidate.
- **Where it hangs.** One module, `rules/write/p1_popup_buttons.py`, registered with the write action in
  `std_guard.py` (Write/Edit/MultiEdit of `src/client` C++). `settings.json` needs no change: the entry point is
  already wired.
- **P1d**: a whole `.cpp` under `src/client` that builds a popup and has no `draw_*button(` call. A popup is any of:
  - E1 its constructor initializes the `notification_dialog` base (the modal, no-X base);
  - E2 a `dialog` / `closable_dialog` / `conditional_close_dialog` constructor passes `dialog_tier::modal`;
  - E3 it dismisses on a `key == key_code::escape` AND `key == key_code::enter` comparison plus a
    `mouse_button_down`, with no `.contains(` hit test in the file (the click-anywhere-or-Esc shape);
  - E4 its sibling `.h` (read from disk) makes it non-closable AND non-dismissable (`can_close` and `dismissable`
    both `return false`) and the `.cpp` wraps a message (`wrap_text(`): the forced-choice notice, as opposed to a
    HUD window like the minimap, which wraps none.
  A `confirm_dialog` descendant is not a popup here (its base draws the buttons).
  Reported when the write creates the file, removes the last button call, or changes the reported line (the
  constructor initializer, or the Esc comparison for E3); an edit elsewhere in an old offender stays quiet, like
  every rule here. Whole files only: an Edit that cannot be applied to the file on disk is a snippet and stays quiet.
- **P1k**: a CHANGED line in `src/client` that calls `lang::get("<ns>.<key>")` where the last key segment names a
  keystroke PROMPT: `continue_hint`, `dismiss_hint`, `click_to_continue`, `press_any` / `press_esc`, `esc_to` /
  `esc_hint` (also `escape_`), or `any_key`. A bare `esc` / `escape` token or a `click_` / `press_` / `tap_` prefix
  is NOT a prompt (review note B, 2026-10-03: `settings.click_sound`, `controls.click_to_move`,
  `controls.press_to_talk`, `audio.tap_volume`, `key.escape`, `spell.escape` are settings and keybinding labels and
  are must-not-fire cases). It sees the key NAME only, never the text, so `world.enter_failed` (whose text is the
  Esc prompt) passes: this is the weaker half and advisory.
- **E4 cost, and E's file-level masking (documented limits).** E4's two file-level facts (the header makes it a
  no-X notice; the `.cpp` wraps a message) are computed once per file, not per constructor line: rescanning per line
  was quadratic (32 s at 8,000 constructors, review note A); the self-test now times that repro, 0.125 s. E3, and
  E4's `wrap_text(` and the no-button test, are judged over the WHOLE file: one file that holds a popup and an
  unrelated class that has a button (or one that wraps text) is judged as one, so a button elsewhere in the file
  masks a button-less popup, and a second class's `wrap_text(` can make E4 claim a HUD window. File-level masking is
  the price of not parsing classes; it errs toward silence on the first and toward a log row on the second.
- **Waiver**: `// popup-ok: <why>` on the line, or in the unbroken run of comment lines (up to 3) directly above it, for a
  file the heuristics take for a popup and is not one. Parsed by the shared `hooklib/waiver.py` (sect. 30 "Waiver"): a real
  `//` comment leading with `popup-ok:` and a non-blank reason; a bare marker, a blank reason, a marker inside a string
  and `// not popup-ok:` no longer waive (2026-10-05). The scan upward used to skip over code lines (a waiver two lines up
  with code between was honoured); it now stops at the first non-comment line, like P2 and A1. No existing self-test
  expectation depended on the old skip. A busy / waiting popup is NOT waivable: the second clause gives it a
  Cancel after the delay, so it needs a button call too.
- **Measured 2026-10-03 (log-only).** Census, all 230 current `src/client` `.h`/`.cpp` as whole-file Writes through
  the real module (0.54 s in all): P1d 2 files, both real by reading - `entering_dialog.cpp` (E4: the "entering the
  world" popup and its failure notice, `in_game_screen.cpp` swaps the text and Esc returns to character select, no
  button) and `overlay.cpp` (E3: `show_message` is dismissed by any click, Enter or Esc, with a `continue_hint` line
  instead of a button; it serves every login, account-create, character-create and character-select message, and
  its `busy` state is the "waiting for" popup with no Cancel) - and P1k 1 hit, real (`overlay.cpp:136`,
  `overlay.continue_hint`). 0 false positives of 3. The first cut of E3 also fired on `window.cpp` (the SDL key map
  `return key_code::escape`); requiring a `key ==` comparison removed it. The seven popups that carry buttons
  (`connection_lost`, `drop_confirm`, `quantity`, `resurrect_offer`, `shop_confirm`, `revive`, `dialog.cpp`'s
  `confirm_dialog`) all pass.
  Replay, `--pre-move`, 6,205 Write/Edit calls, 2,976 C++ under `src/`: P1d 0, P1k 0. That is a measurement of the
  history, not of the rule: only 47 of the 1,436 recorded `src/client` writes are whole-file `.cpp` Writes, and none
  creates or touches the two offenders, so the hand-checked false-positive sample is empty. The rule's precision
  rests on the census and the 38-case table (56 cases with the on-disk, log, hostile-input and E4 timing checks). Live: a Write that touches `overlay.cpp:58` logged one
  log-only `P1d` row, printed nothing, 4 ms in the rule, 159 ms wall including interpreter start-up.
- **Because only edits are seen, the two offenders are not catchable by this hook until someone touches them.** A
  tree check at build time (the census script's logic, or `rg -L draw_kit_button` over files that name a popup
  base) would judge them on every build; a pre-commit hook would judge exactly the staged change. Either would make
  the hook a courtesy; the PM weighs it.
- **Waiver parser change, measured 2026-10-05.** `popup-ok` now goes through the shared `hooklib/waiver.py` (see sect. 30
  "Waiver"): a real `//` comment, `popup-ok:` leading, a non-blank reason; the scan up is the unbroken comment run (it used
  to skip code lines). 17 new cases (empty and blank reason, trailing and above, marker in a string, `// not popup-ok:`,
  a block comment, `//popup-ok:` accepted, a code line and a blank line between, a raw-string line that is not a comment,
  and the P1k forms). Replay, same 6,613 calls before and after: P1d 0 -> 0, P1k 0 -> 0. Census of 410 `src` files:
  0 -> 0; no `popup-ok` exists in `src` yet, so no source relied on a bare one.
- **Waiver, review lows (2026-10-05).** A comment-only line for the run above now means "only comment tokens" (see sect. 30):
  `/* x */ // popup-ok: why` waives and a block-comment line keeps the run; 6 new P1 cases. Replay and census unchanged.
- Ready to enforce? **No.** The mechanics are sound (fail-open, ASCII, log-only, linear, timed), but there is no
  historical hit to prove precision on and E4 reads a sibling header, which is the most fitted of the four
  popup shapes. Run it log-only through the UI-remaster work (HB-0291), read the P1d rows, and enforce only after
  the user rules on it. Open for the user: (1) is P1k worth keeping, given it reads a key name and not the text; (2)
  should the waiting-popup delay get a named shared constant first, so a second rule (every `show_busy` caller uses
  it) has something to check.

## 30. popups sit dead centre of the whole window - P2h, P2m, P2p, P2o (class c, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-10-05: "all popup/alert dialogs should sit in the exact center of the width and height of the window,
regardless of UI content unless with reason, which no popups currently do today." Recorded in
`coding_standards/ui-kit.md` sect. 14 ("Popups sit dead centre of the window", the last bullet of "Every popup has a
button").

- **Classification: (c) partly checkable.** Not covered by an existing id (P1 is about buttons, C1-C21 style, W1-W5 the
  workflow). The final on-screen position is a runtime fact (UI scale, the header art that rises above the panel, the
  tab strip below it), so no write shows it. What a write to `src/client` does show is HOW a popup gets placed.
  - **Checkable (P2h, P2m, P2p, P2o).** See below: placement against a view constant, hand-rolled centring math, a
    normal-tier popup that never says it is one, and a popup that opts out of the centring.
  - **Not checkable (d), left to a bridge pass.** That the popup's drawn box really is centred (the rect `hb_widgets`
    reports against the window, at 4:3, 16:9 and 21:9, at UI 100% and 150%); which windows count as "popups" (a design
    call: `stat_allocate_dialog` is a normal-tier prompt P1's classifier never recognised); whether a stated exception
    is a good reason (the waiver comment is the reason, a human judges it).
- **A runtime check and a build-time tree check fit better than a hook, and a git pre-commit hook only fits as well.**
  The client agent landed the structural fix the same day (2026-10-05): `dialog::is_popup()` (true for the modal tier,
  an override for a normal-tier alert) makes `dialog_manager` call `keep_centred` before every draw, which seats the box
  with `dialog::center_in_window(ctx)`. A popup therefore needs no placement code, and the guarantee is the manager, not
  a lint. What can still defeat it is code, which is all this rule watches. The test agent's bridge pass (open every
  popup, read its rect, compare with the window centre) is the real proof; a build-time check (`rg` for `center_in(` with
  a view token inside a file that holds a popup, and for `is_popup() ... return false`) would judge the whole tree on
  every build, where a hook only judges what a write touches. A pre-commit hook judges exactly the staged change.
- **Scope: a PROJECT hook.** Everything it reads is this repo's client (`dialog_view_height`, `center_in`,
  `center_in_window`, `is_popup`, `dialog_tier`). Not a global candidate.
- **Where it hangs: a NEW module, not a sub-check of P1.** `rules/write/p2_popup_centre.py`, registered with the write
  action in `std_guard.py`; `settings.json` needs no change. P1 is "every popup has a button" and owns its own waiver
  (`popup-ok`), message and ids; centring has a different waiver (`centre-ok`), different lines and a different reader
  (placement calls, one `.h` virtual). The module REUSES P1's classifier (`p1_popup_buttons.popup_evidence`) so the two
  rules agree on what a popup is, rather than copying it. Judged on the same Write/Edit/MultiEdit of `src/client`.
- **Popup-shaped file**: P1's E1-E4 (notification base, modal tier, Esc/Enter/click dismissal, non-closable forced-choice
  notice) OR a stem in `EXTRA_POPUP_STEMS` (`overlay`: the login and account message popup, which P1 stopped seeing once
  it grew a button and a hit test).
- **P2h**: in a popup file, a `center_in(<w>, <h>)` call (wrapped over up to 4 lines) whose arguments name a VIEW height
  (`VIEW_HEIGHT_TOKENS`: `dialog_view_height`, `ui_view_height`, `480` - the view above the HUD, not the window), or the
  same call on a popup this file spawned (`auto confirm = std::make_unique<confirm_dialog>(` then
  `confirm->center_in(...)`, as `settings_dialog.cpp` did). Quiet when the line goes through `APPROVED_HELPER`. The ctor
  placeholder `center_in(dialog_classic_view_width, ...)` is quiet while something else centres the popup: a helper call
  in the file, a modal-tier popup (E1, E2: `is_popup()` defaults true), or a header that overrides `is_popup()` to true.
- **P2m**: in a popup file, centring math against a view constant, `(ui_view_height - panel_height) / 2` or
  `dialog_view_height / 2` (`HALVED_VIEW`), instead of the helper. Width math against the live `ui_width()` is quiet.
- **P2p**: a normal-tier forced-choice popup (P1's E4 shape, constructor naming `dialog_tier::normal`) whose sibling
  header does not override `is_popup()` to true - the manager only centres what says it is a popup, so this one would
  stay wherever it was placed. Needs the header on disk; with none, quiet. A base-class constructor that passes the
  tier as a variable (`dialog.cpp`'s own) is not judged: the first cut fired on it, and requiring the literal tier
  removed it.
- **P2o**: any changed line of a `.h` or `.cpp` under `src/client` that overrides `is_popup()` to return false
  (one-liner or Allman body) - a window opting out of the centring. The user's rule allows an exception "with reason";
  the reason is the waiver comment.
- **Reporting.** Only what the write changes (a new file, or a touched line), like P1. P2h, P2m and P2p need the whole
  `.cpp` (an Edit that cannot be applied to the file on disk is a snippet and stays quiet); P2o is line-local and also
  judges an Edit snippet and a header.
- **The two names to set.** `APPROVED_HELPER` (`center_in_window`) and `MANAGER_FLAG` (`is_popup`) are single constants
  at the top of the module. The helper did not exist when this was staged; the client landed it with exactly this name
  while the rule was being built, so nothing needs changing today. If the client renames either, the PM changes the one
  line (the messages and every regex are built from it, and the self-test table follows it).
- **Waiver** (the ONE parser, `hooklib/waiver.py`, shared by P1 `popup-ok`, P2 `centre-ok` and A1 `scale-ok`, 2026-10-05):
  `// centre-ok: <why>` - a REAL line-comment token (`//` in C++, `#` in Python; lexed with the rules' own tokenizers, so
  a `//` line inside a string, a multi-line raw string or a block comment is not a comment) whose leading text after the
  leader, optional blanks allowed, is `centre-ok:` followed by a non-blank reason. It covers the reported line (a trailing
  comment) or the unbroken run of comment-only lines (up to 3) directly above it; the scan up stops at the first line
  that is not a comment (a code line or a blank line breaks it), so a waiver cannot reach across code. A bare
  `// centre-ok:`, one followed by blanks, `// not centre-ok: x`, `/// centre-ok:` and `/* centre-ok: x */` are not waivers.
  Fixed 2026-10-05: a `// centre-ok: why` line INSIDE a multi-line raw string used to waive a placement directly below
  it, and a real trailing waiver after a raw string that closes on the placement line was ignored. The lexer is built
  lazily and only when the file holds the marker text at all, so a file with no waiver costs nothing.
  Low findings fixed 2026-10-05: a line made only of comment tokens is a comment line for the run above (`/* x */ // centre-ok:
  why` waives; a `/* note */` line or the inner lines of a multi-line block comment keep the run going without carrying the
  marker; a code line, a string line or a blank line still breaks it). The run limit `WAIVER_COMMENT_LINES` (3) is defined once,
  in `hooklib/waiver.py`, and the three per-rule `waivers_for` wrappers are one `waiver.for_source(src, MARKER)`. The module
  carries its own cases (43: the table above, the run limit, the cache, the lazy lexing, a 200k-line text), registered with the
  `--self-test` collector.
- **`is_popup` spellings.** `FLAG_HEAD` accepts `const`, an optional `noexcept`, and `override` and / or `final` in
  either order (`const noexcept override`, `const override final`, `const final`), one line or an Allman body. A header
  is read with comments stripped, so a commented-out `// bool is_popup() const override { return true; }` or a
  `/* ... */` one does not count as opted in.
- **Long lines.** A line over `LINE_MAX_CHARS` (2000) is skipped by every check (generated data, a minified blob): the
  regexes were quadratic on it (one 80 KB line took 1.2 s; 0.013 s now, and the self-test times it). A placement or an
  `is_popup` override hidden on such a line is not reported.
- **Known limits.** (1) The classifier misses a popup that is neither a P1 shape nor in `EXTRA_POPUP_STEMS`: at HEAD,
  `stat_allocate_dialog.cpp` (a normal-tier prompt placed with `dialog_view_height`) was NOT reported; the manager now
  centres it through its own `is_popup()` override. Add a stem or a P1 shape if more of these appear. (2) A hand-rolled
  centre that uses a local such as `view_h` instead of one of the view constants is invisible to P2m. (3) P1's file-level
  masking carries over: a popup and an unrelated class in one `.cpp` are judged as one file. (4) A header is only read
  for `is_popup` (sibling of a `.cpp`) and for P2o; a popup built wholly in a header is not judged. (5) Placements and
  centring spellings it does not see: `set_position(...)` with its own arithmetic, a direct `m_panel.x` / `m_panel.y`
  assignment, halving with `* 0.5f` or `>> 1`, centring math wrapped over two lines (P2m reads one line; only
  `center_in` calls are joined across lines), and a `.hpp` or `.cc` file (only `.cpp` and `.h` are judged, as in P1).
- **Measured 2026-10-05 (log-only).**
  - **Census, the committed tree (git HEAD, before the client's centring change)**: 234 `src/client` `.h`/`.cpp` as
    whole-file Writes with their HEAD sibling headers, through the real module (1.5 s in all): 12 hits in 9 files -
    P2h 9 (`connection_lost`, `drop_confirm`, `entering` x2, `quantity`, `resurrect_offer`, `revive`, `settings_dialog`
    spawning its confirm, `shop_confirm`), P2m 1 (`overlay.cpp:31`, `(ui_view_width - panel_width) / 2, (ui_view_height -
    panel_height) / 2`), P2p 2 (`entering_dialog`, `revive_dialog`: normal-tier, no `is_popup`), P2o 0. All 12 real by
    reading, 0 false positives. That is every popup the user means ("no popups currently do today").
  - **Census, the working tree after the client's change** (104 `.cpp`, 132 `.h`): 0 hits. Every popup placement is
    gone or goes through the manager, which is the expected result and the fix landing.
  - **Replay**, `--pre-move`, 6,590 Write/Edit calls (re-run 2026-10-05 after the review fixes; the same 3 hits as the 6,572-call first run), 3,196 C++ under `src/`: P2h 2 calls in 2 files
    (`connection_lost_dialog.cpp` 2026-09-30, `entering_dialog.cpp` 2026-10-04), P2m 1 (`overlay.cpp` 2026-10-04), P2p 0,
    P2o 0; all 3 real, 0 false positives of 3. Every hit is a whole-file Write: the 0 Edit hits are the same snippet
    blindness as P1 (an Edit is judged only against the disk).
  - **Live**: a Write touching `connection_lost_dialog.cpp:35` logged one log-only `P2h` row, printed nothing, 5 ms in
    the rule, 138 ms wall median including interpreter start-up (7 runs, min 133, max 141).
  - **Self-test**: 948 cases, 0 failures (103 new: 83 table cases with every id having must-fire and must-not-fire cases,
    the waiver reason, adjacency and string cases, the `noexcept` / `final` / commented-out header cases, a skipped long line,
    the Windows-path entry, a Read, an Edit snippet, the on-disk touched / untouched / fixed lines and the sibling header,
    the log line and deny path, a 100k-line file, an over-cap file, an unclosed call, one 80 KB line (0.5 s budget), 20k placements and
    20k `is_popup` lines timed under 2 s). A mutated table entry and a regressed waiver regex are both caught.
  - The first cut flagged the ctor placeholder `center_in(dialog_classic_view_width, ...)` (6 of its 15 census hits) and
    `dialog.cpp`'s base constructor (P2p); both were removed by the placeholder exemption and the literal-tier requirement.
- **Waiver parser change, measured 2026-10-05.** The raw-string cases and the `// not centre-ok:` case from the review
  are fixed by moving P2 onto the shared `hooklib/waiver.py` (the "Waiver" bullet above). 9 new cases: a `// centre-ok: why`
  line inside a multi-line raw string above a placement fires, a real trailing waiver after a raw string that closes on the
  placement line is honoured, `// not centre-ok:` and `/// centre-ok:` and a block-comment marker fire, `//centre-ok: why`
  and `//   centre-ok:   why` are honoured. Replay, same 6,613 calls before and after: P2h 2, P2m 1, P2p 0, P2o 0 -> unchanged;
  census 0 -> 0.
- **Waiver, review lows (2026-10-05).** Same comment-only-line rule (sect. 30 "Waiver"); 4 new P2 cases. Replay and census unchanged.
- Ready to enforce? **No.** The mechanics are sound (fail-open, ASCII, log-only, linear, timed) and the census is clean
  (0 false positives of 15 across census and replay), but the structural fix (the manager) now centres every popup, so a
  placement rule adds little, the sample is small, and the classifier is blind to prompts it was not built for. If the
  user wants it to bind: P2o and the non-placeholder P2h are the safest to enforce (a stated reason is one comment away
  through `centre-ok`); P2m and P2p lean on the classifier and a sibling header. Run it log-only through the UI work
  (HB-0291), read the rows, and add the bridge centring check beside it. Open for the user: (1) is the bridge pass (rect
  against the window centre, three aspect ratios, two UI scales) to be a standing test-agent check; (2) should P2 take
  over `EXTRA_POPUP_STEMS` from a shared popup list once P1 gains one.
- **A doc pointer to add at install (not done here, outside the stage):** the `ui-kit.md` sect. 14 bullet "Popups sit
  dead centre of the window" can end with "Hook P2 (log-only, `.claude/hooks/RULES.md` sect. 30) flags a popup placed
  against the view height, hand-rolled centring, a normal-tier popup with no `is_popup()` override, and an `is_popup()`
  opt-out; `// centre-ok: <why>` marks a stated exception."

## 31. nothing under working/ is ever tracked - G1 (class b for the typed commands, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

2026-10-20 (HB-0704): G1 also guards `.claude/scratch/` (project scratch moved there from `working/.claude-working/`; gitignored).
Same id and reasons: an add, forced add (`.claude` itself is a broad pathspec), glob, `update-index --add`, `git mv` into it or a
checkout from another revision of it is flagged; a broad add, glob or whole-tree checkout counts as excluded only when the
exclusions cover BOTH folders (`:!working` with `:!.claude/scratch` or `:!.claude`); one alone still fires.

User, 2026-10-06: "all of working should be untracked by git". Recorded in `.gitignore` (the `working/` rule); all
642 files that were tracked there were untracked in commit 8707e28 and kept on disk. Before it, only
`working/.claude-working/` and `working/tahoma.ttf` were ignored.

- **Classification.** (b) hookable for a typed git command: the command text names the path, so a PreToolUse hook on
  `Bash|PowerShell` can see it before it runs. What it cannot see is the index: after a `git revert 8707e28` (which
  re-adds all 642 files), a merge or cherry-pick that carries `working/` paths, `git reset --hard <old commit>`,
  a stash pop, a GUI client or the user's own terminal, the text names no path. So G1 is an early warning on what an
  agent types, not a guarantee.
- **A git pre-commit hook fits the invariant better** ("no path under working/ is staged"): it reads the index itself,
  whatever put the path there, and runs for the user's commits as well as an agent's. Proposed, not built (it is a
  repository hook, so it needs the user's approval and the review phase, and installing it means a `.git/hooks` write
  or a `core.hooksPath` setting, which is outside a hooks stage). A sketch:

      #!/bin/sh
      # refuse a commit that adds or modifies a path under working/ (a deletion is fine: that is the untracking)
      if git diff --cached --name-only --diff-filter=d | grep -q '^working/'; then
          echo "pre-commit: working/ is never tracked (user rule 2026-10-06). Unstage it: git rm --cached -r working" >&2
          exit 1
      fi

  Keep it in the tree (for example `.claude/hooks/git/pre-commit`, with `git config core.hooksPath` pointing at it)
  rather than in `.git/hooks`, which does not travel with a clone. It is bypassed by `git commit --no-verify`, so a
  `git ls-files working` check in a verify script or CI is the backstop. G1 stays useful beside it: it fires at the
  `git add` step, before the commit, and says why.
- **What git already does.** An explicit `git add working/x` is refused by git itself while `working/` is ignored
  ("paths are ignored ... use -f"), and `git add .`, `-A` and `-u` skip ignored paths. So the ways in are the forced
  ones, and the commands that never ask `.gitignore`. Checked 2026-10-06 in a throwaway repo with `working/` ignored:
  `git add working/x` and `git add working` exit 1 and stage nothing; `add -A` and `add .` stage nothing; `add -f
  working/x`, `add -f .` and `update-index --add working/x` stage it; `add -f . ':!working'` and `add -f -n` do not;
  `checkout HEAD~1 -- working/x` and `restore --source=HEAD~1 --staged working/x` stage it, `restore --source=...`
  without `--staged` does not; and `git revert` of the untracking commit puts the file back in the index.
- **Detects** (judges the command text only, per segment, `shell_tokens` + `split_top_level`; git's global options
  `-C <dir>`, `-c k=v`, `--git-dir`, ... are skipped, `-C` and an earlier `cd`/`Set-Location` in the same command move
  the directory a relative path is read against, the event's own `cwd` is the start):
  - `git add -f` / `--force` (also in a cluster, `-fA`) of a pathspec under `working/` - `working/x`, `./working/x`,
    an absolute or MSYS path, `:/working/x`, `:(top)working/x`, a glob that matches `working` (`work*`, `w*`, `*`);
  - `git add -f` of a pathspec that includes the root or an ancestor (`.`, `:/`, `..`, the repo path) or `-A`/`--all`,
    which takes the ignored `working/` with it - unless a `:!working` / `:(exclude)working` pathspec keeps it out;
  - a plain `git add working/...` (git refuses it; the attempt is logged);
  - `git update-index --add` / `--cacheinfo` of a `working/` path (it does not honour `.gitignore`);
  - `git mv <src> working/...` (a tracked file moved in stays tracked there);
  - `git checkout <rev> -- working/...`, `git restore --source=<rev> --staged working/...` and
    `git reset <rev other than HEAD> -- working/...`, which stage the old file;
  - (round 4, HB-0372) a FORCED `git add` of a glob that can match a path under working/ even though its first part
    does not name it: git's default pathspec globbing lets `*`, `?` and `[...]` match `/`, so `git add -f '*.png'`
    from the root stages `working/x.png` (confirmed against real git by the round-3 review). `glob_reaches` reads the
    pattern (relative to the root) against `working/`: a `*` before its end can absorb the rest, a class or `?` must
    match the next character. `:(literal)` turns globbing off; `:(glob)` is read the same way (an over-report: there a
    single `*` does not cross `/`). An unforced glob add does not fire (git skips the ignored paths);
  - (round 4) the whole tree or such a glob from another revision: `git checkout REV -- .` (or `REV .`),
    `git reset REV -- .`, `git restore -s REV -S .` and `git checkout REV -- '*.png'` stage working/ from any revision
    older than commit 8707e28, unless an exclusion keeps it out;
  - (round 4) an exclusion protects only when it names working/ itself (`:!working`, `:!working/`,
    `:(exclude,top)working`) or the root: `git add -f . ':!working/x.png'` excluded that one file and stages the rest
    of working/, and used to count as protected. A glob exclusion (`:!work*`) is not read and protects nothing here (an
    over-report).
- **Does not fire on**: a dry run (`-n`), `-u` (it only updates tracked files), an exclusion pathspec, removing from the
  index (`git rm --cached -r working`), reading (`status`, `diff`, `ls-files`, `log`, `check-ignore`, `clean -n`),
  unstaging (`git reset HEAD working/x`, `git restore --staged working/x` with no `--source`), `git checkout -- path`
  (from the index, no other revision), `git restore --source=<rev> working/x` (work tree only, never the index), a
  name that only starts with `working` (`working-notes.md`) or sits below another directory (`src/working/x`), a path
  in another repository (`git -C /other add -f working/x`), a pathspec holding a `$` or substitution (not statically
  resolvable, not judged), and `git ...` that is only text (a commit message, an `echo`, a `grep` pattern).
- **Not covered** (the pre-commit hook above is the answer to all of these): everything invisible in the text (merge,
  revert, cherry-pick, rebase, `reset --hard <rev>`, stash, GUI and user terminal), `git add --pathspec-from-file`,
  `git read-tree`, `git apply --index`, `git am`, a git alias, a wrapper (`sudo`, `xargs`, `bash -c "git add ..."`), and
  a directory change the parser cannot follow (`cd $dir`, `pushd` with a stack). Confirmed still uncovered in round 4
  (HB-0372, left as asked): every form whose command word is not `git` - `command git add -f ...`, `env git add -f ...`,
  `xargs git add -f`, `bash -c "git add -f ..."` - plus `git add --pathspec-from-file=<file>` (the paths are in a file)
  and a git alias (`git a -f working/x` with `alias.a = add`); a segment shlex cannot tokenize is skipped as well
  (HB-0373 item 2). `git reset REV` with no pathspec (it resets the whole index to REV) is in the "invisible" class
  above with `reset --hard`. A command over `COMMAND_MAX_CHARS` (100,000 characters since round 4; it was 300,000,
  where one 290 KB word cost about 3.9 s per shell mode in shlex) is skipped (its segmenting is a per-character loop),
  and one command reads at most `MAX_PATHSPECS` (1,000) paths and directories; both fail open.
- **Log-only, never in `ENFORCE`.** Whether to enforce is the user's call. Recommended: enforce after a week of live
  traffic with no false positive and a review; there is no legitimate use to lose (the rule says never), so a deny
  costs nothing but the message. Not global: the rule names this project's `working/`; the module takes the root from
  the event (`project_dir` for tests and replay, then `CLAUDE_PROJECT_DIR`, then `cwd`, as W3 does) and the directory
  name from one constant (`WORKING_DIR`), so lifting it is a copy.
- **Self-test: 114 cases.** `GIT_CASES` 88 (41 must-fire, 47 must-not-fire), `PS_CASES` 8 (5 and 3), 7 parse-timing
  shapes (20,000 paths, 20,000 `cd`s, 20,000 `-C`s, 11,000 and 60,000 segments, 20,000 globs: each under 0.5 s), a
  non-shell tool, five malformed events, the root falling back to `cwd`, and the log-only checks (a log row, no deny
  while log-only, a deny and ASCII output when `G1` is passed in `enforce`, `G1` not in the real `ENFORCE`).
  Mutation-checked, each fails the self-test: no `cd` tracking (3), `-f` ignored (2) or never set (8), the exclusion
  check off (2), a literal-only match for globs (3), dry run not honoured (3), `reset HEAD` treated as a stage (1),
  `restore --staged` without `--source` (1), no `-C` (2), `git mv` judging every word (1), no pathspec budget (4), no
  length cap (1).
- **Round 4 self-test: 179 cases (+65).** `GIT_CASES` 128 (+40: 20 must-fire - 8 globs, 4 subpath or glob exclusions,
  8 whole-tree or glob revisions; 20 must-not-fire - a trailing-slash and a top exclusion, a glob with working/
  excluded, 4 globs that cannot reach working/ or are read from `src`, `:(literal)`, an unforced and a `-u` glob add,
  `checkout -- .` and `checkout .`, a revision of `src` or of `.` from `src`, a whole tree with working/ excluded,
  `reset HEAD -- .`, `reset -- .`, `restore --staged .`, `restore -s REV .`, a revision glob under `src`), `PS_CASES`
  12 (+4), 15 direct `glob_reaches` results, the cap (a command at `COMMAND_MAX_CHARS` is read, one character more is
  skipped, and the cap is pinned at the reviewed 100,000), and 10 timing shapes sized to the cap by `near_cap` (+3:
  globs that cannot reach working/, one word just under the cap, a whole-tree checkout per pathspec), each under
  0.5 s (worst minimum 0.13 s; 0.54-0.59 s spikes on the old 280 KB shapes are gone). Mutation-checked, each fails
  the self-test: no glob reach 8, an unforced glob counted 2, a `*` that does not absorb the rest 11, a subpath
  exclusion counted as protection 5, revisions judged for UNDER only 9, `:(literal)` ignored 1, the cap back at
  300,000 1.
- **Round-4 review N3 (pre-existing timing, fixed because G1 runs in the same process as the enforced W2 and W3,
  so a G1 stall past the 10 s timeout voids their deny).** `git add -f x` + 25,000 `[` + `; rm -rf $d` took 25.8 s
  end to end live: `fnmatch.fnmatch(WORKING_DIR, first)` in `Reader.classify` builds a regex whose translation is
  quadratic on an unclosed `[`. It is now `glob_matches`, which keeps the set of offsets into `working` reachable so
  far (at most 8), linear in the pattern; `glob_reaches` reads its classes with `class_matches` instead of
  `fnmatch.fnmatchcase`, and `fnmatch` is no longer imported. `glob_matches` equals `fnmatch.fnmatchcase` on 200,000
  random patterns and names (`r4/fuzz_glob.py`, 0 mismatches) except where git and fnmatch differ on purpose: a
  leading `^` negates a class in git, as it does here. Separately, `excludes_working` was asked once per pathspec
  (quadratic: `git add -f . . . ...` at 99,000 characters took 4.8 s in-process, 9.3 s end to end); `lazy_excludes`
  computes it once per command. Now 0.39 s and 1.07 s end to end (all rules, with interpreter start-up; G1's own share
  0.26 s). Self-test +26: 7 timing shapes (25,000 `[` with and without the following delete, after a `*`, `[a` and
  `*[a]` runs and `. ` with and without an exclusion, each sized to the cap; each under 0.5 s) and 19 direct
  `glob_matches` results. Mutation-checked: `fnmatch` back fails 5 (19.5 s on the first shape), the exclusion asked
  per pathspec 2 (7.1 s), `^` read as a literal 1.
- **Replay** (`replay.py --pre-move --show G1 --project-root <root>`, 30,091 Bash/PowerShell calls): 0 calls, 0 hits.
  (Round 4: the same corpus frozen at 2026-10-06T16:25Z, 30,192 calls, holds 1 call / 8 hits on both live and stage -
  the round-3 reviewer's throwaway repository under `working/.claude-working/hooks-review/`, where every path is under
  working/; identical on every call, so the round-4 changes added and removed nothing on the history.)
  The history holds no staging of a `working/` path by an explicit forced command, so there is no true positive to
  hand-check; the figure that means something is the false-positive side: all 2,813 git commands in it, including the
  185 git segments that name `working/` (commit 74, status 40, check-ignore 15, diff 15, show 14, ls-files 10, apply 5,
  log 5, `-C` 5, `rm` 1, `restore --staged` 1), draw no hit. It also shows the broad forms were real before the ignore:
  `git add -A -- . ':!bin/server/worldserver.json'` appears repeatedly; unforced, it is safe now that `working/` is
  ignored, and G1 correctly stays quiet on it. Every other rule's replay line is identical to live. Per call (30,091):
  median 0.001 ms; the 2,813 git calls median 0.20 ms, p95 0.64 ms, max 4.96 ms.

## 32. Visual Studio filters: sub-families, no needless filters, entry points at the root - F1f, F1p, F1s, F1r, F1u, F1e, F1d (class c, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-10-07: "I want that to be a requirement for subfamilies"; "Make sure the filters look good and organized. I
don't want filters for no reason."; "the main.cpp can live outside of the filter, since that's the entry point. As well as
the specific application class entry point". Recorded in `coding_standards/project-organization.md` sect. 16 and
CLAUDE.md. Supersedes sect. 9's "nothing in a C++ write shows it": the filters live in a `.vcxproj.filters`, which is
text, so a write to it can be judged.

- **Classification.** (c) partly checkable. Checkable: where an item is filed (families, entry points) and the shape of
  the filter tree (a sub-filter with one unit, an empty filter, two alike). Not checkable: whether a filter's NAME says
  what its files do, and whether two differently named sub-filters share a purpose (a review question); and a
  family with no shared word in its names (a folder-less purpose family such as the dialogs when they are not named
  `*_dialog`) is invisible to a name test. A hook is the wrong tool for the whole invariant, see "Where it belongs" below.
- **Not built, and why: a check on the `.vcxproj` side** ("a ClCompile/ClInclude added with no `<Filter>` entry in the
  filters file"). It depends on the order of two writes. In the recorded history the project file is written FIRST in
  8 of the 9 add-a-file edits (handoff_probe, map_timing, load_probe, loginserver, shared 2026-09-30, shared 2026-10-06,
  server 2026-10-07 and the hb_schema pair as two Writes; shared 2026-10-04 is the one filters-first), usually 1-3 seconds
  apart. A per-write check would fire on the first of nearly every correct pair. The same fact is checked whole by
  `--audit` (below), where order does not matter.
- **Families** (all counted per top-level filter: `helbreath`, `engine`, `window`, `application`; a unit is a `.cpp`
  and its `.h`, the same stem): F1f two or more units in one physical folder (the `Include` path's directory; a folder
  is a purpose by itself); F1p a first word (`world_*`) or first two words (`world_runtime_*`) shared by stems; F1s a
  last word (`*_service`, `*_dialog`) shared by stems. The bare word counts for a prefix (`sprite` + `sprite_collection`
  is a family, as the PM's 2-unit bar says).
  **A prefix or suffix is a purpose only while its members point at one place** (review fix 2026-10-07: the first
  version flagged `game.h` beside `game_settings` and three `world_runtime*` files beside 30 `world_*` units filed across
  about fifteen sub-filters, all four false). The word is a family when (a) its already-filed members span at most ONE
  sub-filter and two stems (three for a suffix, which is weaker evidence) sit flat, or (b) at least one stem sits flat
  and the single sub-filter holding the filed members is named for the word (`alike_key`: last segment, lower case, a
  plural `s` dropped, against the word or its last part). Filed members spread over two or more sub-filters mean the word
  is not a purpose, and nothing is reported (the two-word prefix is tried too, so `world_runtime_*` can still be a family
  when `world_*` is not). The label says how the members are filed: `prefix world_* (2 flat, 3 filed in 1 sub-filters)`.
  A flat member of any family is reported; a member in two families is reported once, folder before prefix before
  suffix. Members already in a sub-filter are not reported. An entry point and an external `$(...)` include are not
  counted.
- **Layout rules** (whole-file only: an Edit snippet or a shell command does not show the declarations):
  F1r - `main`, `app`, `helbreath_game` (the entry points, user 2026-10-07) have no `<Filter>`, every other item has one;
  F1u - a sub-filter, counting its files and everything below it, holds one unit; F1e - a declared filter holds none
  (a top-level one included, so a server whose only `application` file is `app` is told to drop `application`);
  F1d - two sub-filters of one top-level filter with the same last segment after lower-casing and dropping a plural `s`
  (`dialog` / `dialogs`, or `engine\ui` / `engine\x\ui`); it is reported at the member that changed, so a new
  `helbreath\dialog` beside an old `helbreath\dialogs` fires, and an untouched pair stays quiet.
  Limits, by design or known: F1d keys on the LAST segment only (`a\x\ui` and `a\ui` are alike, `a\ui` and `a\ui2` are
  not); F1u counts units as (directory, stem), so two `a.cpp` from different folders are two units; F1e fires between a
  declare-first edit and its follow-up that files the first item (a declaration with no file yet), which is the order of two
  writes again; an item filed in a filter that is never DECLARED is not reported (a possible F1x later: VS shows it
  oddly); and an `Include="""x"""` (PowerShell's doubled quote) in a command is not read by the shell path.
- **Judged on what the write changes.** The file after the write is read (a Write: its content; an Edit/MultiEdit: the
  file on disk with the edits applied; no file on disk or an edit that does not apply: the snippet alone, for the family
  rules and F1r only). A finding counts when its item's filter was added or changed, or its filter is newly declared or
  its contents changed; an old violation the write does not touch stays quiet. Waiver: `<!-- family-ok: <why> -->` on
  the item's line, or on the line above the item or the `<Filter Include>` declaration; XML comments are not parsed
  as items.
- **Shell commands** (`evaluate_shell`, F1f/F1p/F1s only): the dominant way a filters file is edited is a Python or
  PowerShell heredoc (54 of the 67 recorded edits: 13 are Write/Edit calls, 54 are commands). The module reads the
  `<ClCompile|ClInclude Include="x"> ... <Filter>y</Filter>` blocks a command spells out (quotes escaped with `\` or a
  backtick, `\r\n` as text, `\\` doubled, a `" + $nl + "` join between tag and filter; a name that is not a plain file
  name, such as a template hole `scripts\{c}`, is skipped), lays them over the on-disk filters file of the one project
  the command names (looked up as `src/<name>/<name>.vcxproj.filters` or `src/tools/<name>/...`), and reports the added
  or re-filed ones that land flat in a family. Invisible by design: a generator that computes its text, `sed`, a
  command naming two filters files (judged on the blocks alone), and a heredoc that builds the XML from variables.
- **Where it belongs: a check that reads the files, not a hook on the writer.** `--audit` is that check:

      python -I -S .claude/hooks/audit_filters.py [project root]

  (a thin CLI over `f1_vs_filters.audit()`; it prints with non-ASCII escaped, so a cp1252 console cannot crash it.) It
  walks `src/**/*.vcxproj.filters`, prints every finding of all seven rules (`F1r` also covers a vcxproj item the
  filters file does not list), exits 1 when there are any, and exits 2, never 0, when it could not judge: a filters
  file that is unreadable, over 2 MB or over the 1,000,000-character cap, a project file it could not read, or no
  filters file at all under `src/`. Exit 0 means every file was read and none had a finding; so a verify script, an MSBuild pre-build `Exec`, or a
  git pre-commit hook can run it and see the final state whatever wrote it (a script, sed, Visual Studio's own
  "Add filter", a merge). Recommended order: (1) a git pre-commit hook or the verify scripts running `--audit` (a
  repository/tooling change, so it needs the user's approval and its own review, like sect. 31's pre-commit sketch);
  (2) this hook as the early warning at the write, which names the fix. Not wired anywhere by this stage.
- **Log-only, never in `ENFORCE`.** Recommended: do NOT enforce yet. Enforcing the family rules means every `.cpp`
  added to the server needs a declared sub-filter with a fresh GUID first, which agents will write by hand or by
  script, and the heuristics (first word, last word) will meet names they misjudge; the live files are mid-migration
  (the pre-migration snapshots in `stage_vs/snap` hold 165 findings: F1f 76, F1p 69, F1s 14, F1r 6 - the same count before and after the review fix, so nothing real was lost; the live tree after the migration, committed as 34d579b, audits clean: 0 violations, 0 errors). A week of live traffic after the sub-filter migration lands, a read of the hit log,
  and the `family-ok` waiver in use for any false positive would be the evidence to decide on.
- **Scope: project, not global.** The filter names (`helbreath`, `engine`, `window`, `application`), the entry
  stems (`app`, `helbreath_game`) and the layout belong to this project. The parsing, the family test and the `--audit`
  are generic (the constants are at the top), so a global hook would be a copy with those changed; this could be a
  global hook for another C++ project, but the user's rule is stated for this one.
- **Wiring.** `std_guard.py` (action `write`, Write/Edit/MultiEdit; the module judges only `src/**/*.vcxproj.filters`)
  and `shell_guard.py` (action `write`, Bash/PowerShell; only commands naming a `.vcxproj.filters` and containing a
  `<Filter>` block), one line each in their rule tables; no `settings.json` change. `selftest.py` collects it;
  `replay.py` replays it (`--show F1f` ... `--show F1d`; `--filters-snapshot <dir>` gives the shell cases a directory of
  `<project>.vcxproj.filters` files to lay the blocks over, default the project root on disk).
- **Self-test: 172 cases** (87 tool-table, 14 shell-table run under both shells, the rest are the disk path, the
  entries, the log/deny checks, the audit, hostile input): 3-15 must-fire and 2-10 must-not-fire per id; a `.cpp`+`.h`
  is one unit; entry points; external includes; an unclosed comment; a waiver; an old violation untouched; sub-filtered;
  a word spread over two sub-filters, one sub-filter named or not named for the word, the two-word prefix; F1d at the
  changed member, once per pair; a filter that exists only through its items; non-string `content` and edit strings;
  the audit's exit 0 / 1 / 2 (no `src/`, no filters file, a file over 2 MB, over the character cap, an unreadable project
  file, a non-ASCII path); the Edit, MultiEdit and snippet paths; CRLF files; Windows and MSYS paths; `working/`,
  `build/`, `external/` and non-filters files skipped; malformed events; log row, no deny while log-only, a deny when
  `F1p` is passed in `enforce`, none of the seven in the real `ENFORCE`; 20,000 items, 50,000 unclosed tags and comments,
  an over-cap file and an over-cap command each under 1.0 s. Whole collector: 1868 cases (1696 + 172), 0 failures,
  `std_guard.py`, `shell_guard.py` and `agent_guard.py` alike. Mutation-checked: 19 mutations in the first round (3 left
  alive, each given a case) and 17 in the review round (`stage_vs/mutate_f1.py`, `mutate_r2.py`; 3 left alive - the
  "existed" test, the label count and the pair dedupe - each given a case); all are killed.
- **Measurement.** Transcript replay (`replay.py --pre-move`, 8,431 Write/Edit/MultiEdit and 37,362 shell calls; the
  shell cases use a snapshot of the filters files as the on-disk file): F1f 9 hit lines in 9 calls (6 Edit, 3 shell), F1p 7 lines in 6 calls (1 Edit
  call with 2 lines, 5 shell; unchanged by the review fix); F1s, F1r, F1u, F1e, F1d 0. (Later runs show 8 more F1p shell lines dated 2026-10-08:
  this stage's own end-to-end test commands, excluded.) Hand-checked: all 16 are true under the rule - `util\ascii.h` and
  `util\units.h` flat in `engine` beside the other `util` files, `game\object_footprint`, `ranged_attack`, `mana_save` and
  `path_candidates` flat in `helbreath` beside the `game` folder's other 25-30 units, and the `world_runtime_*` adds -
  though all of them predate the 2026-10-07 rule, so they show the rule's workload, not mistakes made after it. One false
  positive existed in the first run, a command with a template hole (`scripts\{c}`), and is fixed: a name that is not a
  plain file name is skipped (the 2 lines are gone, a case holds it). The transcripts hold no write to a filters file
  that the layout rules (F1r/F1u/F1e/F1d) would flag: those 13 tool calls were small adds, and the 4 whole-file Writes
  (hb_schema and three tools projects) are clean. Git history (every
  commit that touched a filters file, judged against its parent with the same `judge()`; an upper bound per change,
  since a commit aggregates writes; `working/.claude-working/hooks/stage_vs/measure_history.py`): 46 commit/file pairs over 8 filters files: F1f 84 findings in 8 pairs, F1p 67 in 11, F1s 16 in 2,
  F1r 6 in 3 (`app` and `helbreath_game` filed in a filter), F1e 2 in 2 (`application` declared and empty once
  `app` is read as an entry point), F1u 0, F1d 0. Hand-checked a random 12 per id: all true under the rule; the borderline
  ones are `game_settings.h` (prefix `game_*`, 2 units: `game.h` + `game_settings`) and two-unit prefixes
  (`creature_*`, `spell_*`), which the 2-unit bar makes families by design. The F1u / F1d zeros are a gap in the
  evidence, not proof: no recorded file had a sub-filter of one unit or two alike, so those three rely on their cases
  and mutation checks. The pre-migration snapshots (every finding, no old text; the review fix changes none of these): client F1p 24,
  F1s 4, F1r 2; loginserver F1r 2; server F1p 45, F1s 10, F1r 2; shared F1f 76; the tools projects and hb_schema clean.
  History now covers 9 filters files and 51 commit/file pairs (the migration commit and `path_bench` joined); counts per id are
  unchanged except that the migrated HEAD itself is clean.
  Per call, one 29 KB client file judges in about 3 ms; a hook call adds one interpreter start, as every module does.

## 33. every database magic value goes to the wiki - WK1e, WK1l, WK1c (class c, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-10-06: "Going forward any magic value in the database such as a item type, npc faction npc flag etc... Should
have that understanding sent to the wiki agent to avoid misunderstanding how things work." Recorded in `CLAUDE.md`
("Every database magic value goes to the wiki", under "findings, and work that is not ours").

- **Classification: (c) partly checkable.** Not covered by an existing id (no rule mentions the wiki; S1 is the
  database layer's SQL text, P1/P2 popups, C1-C21 style). The duty is to SEND a meaning to the `hb-wiki-documentation`
  session, which is another session: no hook sees a message sent there, and the PM sends it, usually after the agent
  that wrote the value has reported. So compliance is not checkable (class d). What a write DOES show is the moment a
  coded value is introduced, which is the trigger for the duty; the hook is a reminder at that moment, never a gate.
  - **Checkable (WK1e, WK1l, WK1c).** The write that adds or changes a coded value, in the two places this project
    defines one: a shared game enum and a migration (below).
  - **Not checkable (d).** That the wiki request was sent, what it said, and whether it was complete; a coded value
    introduced by an INSERT/UPDATE row (the meaning lives in the enum already, and a value in a data row is not told
    from any other number); one defined in `effects.json` / `spells.json` / `lang.json` (inside `.hba` archives, so
    not a file a write hook can read); a value defined in `src/schema/**` model code (its column lists are not
    legends); which of the three a human would call a "magic value" (a sentinel such as `sell_price 0 = not sellable`
    counts to the rule's words and to WK1l).
- **A git pre-commit check fits better than a per-edit hook for the follow-up, and a build step does not.** The hook
  fires per edit, so one migration or one enum fires several times in a wave; the reminder wants to be once per change
  set. A pre-commit check over the staged diff (`git diff --cached` for the same three shapes) would report once, and
  could also require a `wiki:` bullet in `dev-changelog.md` for the change set, which is the nearest thing to a
  receipt for "sent" (`dev-changelog.md` is where agents already report new values to the PM). A build-time check has
  nothing to read: the wiki is out of tree. Neither is built: a git hook is outside `.claude/hooks/` and is the
  user's to approve, and the `wiki:` bullet convention does not exist yet.
- **Scope: a PROJECT hook, not global.** Every pattern it reads is this repo's: the `src/shared/game/` enum headers,
  the `stage/server/db/{world,player,gamedata}/NNNN_*.sql` migration layout, the `wiki-ok` waiver, the
  `hb-wiki-documentation` session and the CLAUDE.md rule. Nothing about it generalises across projects.
- **Where it hangs: a NEW module,** `rules/write/wk1_database_values.py`, registered with the write action in
  `std_guard.py` and the collector; `settings.json` needs no change. Its own id family (WK1), message, waiver and
  self-test cases, as every rule has.

**What it checks** (a rule reports only the lines the write CHANGES, like the C++ rules; a new file is all new):

- **WK1e: an enumerator with an explicit value** (`name = 3,`, a trailing comment allowed) added or changed inside an
  `enum class`/`enum struct` body in a `.h` under `src/shared/game/`. The explicit value is the discriminator, found by
  census: of the 36 enums in that directory, the 33 that carry stored or wire codes all give every enumerator an
  explicit value, and the 3 that do not (`direction`, `creature_action`, `entity_action`) are runtime-only. An enum
  whose comment run directly above its head (up to 8 `//` lines, or the head line) or whose enumerator line says
  `never stored`, `never persisted`, `never in a file` or `runtime only` is exempt: the headers already use that
  wording (`relationship`: "recomputed ... and never stored"; `object_blocked`: "RUNTIME ONLY, never in a file").
  An offline Edit snippet shows no enum head, so there any changed line shaped like an enumerator counts.
- **WK1l: a code legend in a migration comment.** A changed line of a numbered migration whose `--` comment (outside a
  string) holds `<integer> = <word or paren>`: `0 = traveler`, `kind 6 = apply_status`, `-1 = not buyable`. Not
  flagged: `>= 3`, `2.0 = double`, a number inside a string literal, an INSERT value.
- **WK1c: a coded-name integer column.** A changed line of a migration that declares an `INTEGER` column (a CREATE
  TABLE line, or `ALTER TABLE t ADD COLUMN`) whose name is `faction`, `engagement`, `kind`, `category`, `behaviour`,
  `target`, `element`, `action`, `sex`, `pool`, `location`, `status`, `state`, `mode`, `type`, `class`, `flag(s)`,
  `trigger`, `policy`, `shape`, `reason`, `result` or ends in `_type`, `_kind`, `_category`, `_behaviour`, `_policy`,
  `_shape`, `_state`, `_mode`, `_flag(s)`, `_class`, `_element`, `_position`, `_location`, `_status`, `_target`,
  `_stat`, `_pool`, `_trigger`, `_reason`, `_result`, `_code`. Not flagged: a TEXT column, an UPDATE or an index that
  names one, a column such as `hp_max`.
- **Migration scope:** only `stage/server/db/{world,player,gamedata}/NNNN_*.sql`. Never `dev/` fixtures,
  `world/data/`, `authoring/` or a file outside `stage/server/db/`.
- **Waiver:** `// wiki-ok: <why>` (C++, the shared `hooklib/waiver.py` parser) or `-- wiki-ok: <why>` (SQL; a small
  local reader, same line or the unbroken comment run up to `WAIVER_COMMENT_LINES` above it) with a non-blank reason,
  for an enum or column that is not a stored code. A bare `wiki-ok:` does not waive.
- **The message** names the rule and the CLAUDE.md section, says the PM sends table and column, value -> meaning and
  the defining file to the `hb-wiki-documentation` session in the same wave, and that an agent reports the new value
  to the PM with its changelog bullets. The same text serves the PM and an agent; a log row carries `agent`.

**Measured 2026-10-06.**

- **Self-test:** 99 cases for WK1 (79 table cases: WK1e 30, WK1l 24, WK1c 25; the other 20 are the entry, on-disk, log,
  deny and hostile checks); the collector total is 1795 with WK1 alone (1696 before), 0 failures in 3 of 3 full runs. Every id has must-fire
  and must-not-fire cases, including the waiver forms, the `wiki-ok:` bare marker, the dev-fixture and `data/` paths,
  implicit-value enums, the "never stored" comment forms, and a 20,000-line hostile file (inside 2 s).
- **Replay** (`replay.py --show WK1e|WK1l|WK1c`, this project's transcripts, 5,827 Write/Edit calls): WK1e 4 calls (3
  Edit, 1 Write), 11 lines, 2 files; WK1l 0; WK1c 0. The window holds no numbered-migration write (the 34 `.sql`
  writes in it are `dev/` fixtures and scratch under `working/`), so WK1l and WK1c have no replay evidence here. With
  `--pre-move`: WK1e 5 calls / 14 lines, WK1l 1 call (`0012_engagement_default_combatant.sql`, a legend), WK1c 0.
  - **WK1e hand-check, all 4 calls:** `gameobject.h` Write of `gameobject_category` (stored): real. `gameobject.h` Edit
    adding `gameobject_dialog_kind::mailbox` (stored, `gameobject_dialog.dialog_id`): real; the same call's
    `gameobject_action::dialog` is a cache code, not a database column: a false positive by the rule's own words, but a
    coded value all the same. `item.h` Edit adding `ammunition` / `bow` / `arrow` (`item_type`, `item_sub_type`): real.
    `item.h` Edit adding `ammo_type` (`items.ammo_type`): real. 10 of 11 lines are stored codes, 3.5 of 4 calls.
    (The first run also fired on `map_file.h` `object_blocked = 0x10, // RUNTIME ONLY`; the exemption above removed it.)
- **Census, every file as it stands, judged as whole-file Writes (the upper bound a fresh Write would show):** 139
  migrations, 28 shared game headers. WK1e 176 enumerators in 8 of 28 headers; WK1l 91 lines in 35 of 139 migrations;
  WK1c 26 lines in 13 of 139.
  - **Hand-checked random samples, 25 each:** WK1c 25 of 25 are real coded columns. WK1l 24 of 25 are real legends of a
    stored value or sentinel; the one false positive cites the 1999 source (`Type 3 = DEF_MAGICTYPE_DAMAGE_AREA
    (Game.cpp:17822)`, `0059_second_wave_spells.sql`). WK1e: 21 of 25 are stored codes; the 4 that are not are wire or
    computed results (`spell_learn_result::learned`, `spell_hit_result::resisted`, `attack_permission::forbidden` and
    `needs_force`) and by the headers' own comments `attack_permission`, `holiday`, `spell_hit_result`, `spell_learn_result` and
    `gameobject_action` are wire, computed or cache codes: 23 of the 176 enumerators, 13% (`relationship` is exempt).
  - **Honest limit of the figure:** a hit says a coded value is MENTIONED or DECLARED on a changed line, not that it is
    NEW to the wiki. A migration that restates an existing legend (`0117`: `reapply_policy 4 = strongest`) fires, and is
    still the moment to check the wiki has it. False positives by this rule's own words are the non-stored ones above:
    0% (WK1c), 4% (WK1l) and 13-16% (WK1e) by line in the census, 1 of 11 lines on the replay.
- **Cost:** in-process 1.3 ms (a `spell.h` Write against its disk copy) and 1.9 ms (a 472-line migration); a live
  Edit through `std_guard.py`, JSON on stdin, 280-315 ms wall including interpreter start-up and module load, rule time
  1-9 ms in the log row (end to end: an Edit of the real `item.h` logs WK1e, a new migration logs WK1l and WK1c, the
  waived one, a `dev/` fixture and a no-op edit print and log nothing, garbage on stdin allows).

**Is it ready to enforce? No, and it should not be.** It is a reminder for a duty the hook cannot see being met, so a
deny would block a write for something that is done afterwards, by someone else (the PM), in another session. Keep it
log-only permanently, as S1 is. Review the hit log before deciding anything: a pre-commit once-per-change-set check
(above) is the better home for any harder edge. `ENFORCE` is untouched; the self-test asserts no WK1 id is in it.

## 34. player-seen text describes the feature as implemented - PT1 (class c, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-10-06: "Going forward, avoid writing messages like that in player seen area's - assume the feature is
implemented". Refined the same day: "A short comment in the spell creation is fine - or in the code where it might be
implemented, but write descriptions as if the feature is already there. Placeholders where values may go eventually is
fine." Recorded in `CLAUDE.md` ("code (binding)", "Player-seen text describes the feature as implemented"). The trigger
was the Arrow Protection text "No bow exists in this world yet, so it turns nothing aside".

- **Classification: (c) partly checkable.** Not covered by an existing id (C2 is comment length, S1 SQL text, P1/P2
  popups, WK1 coded values). By the user's refinement only the player-seen STRING LITERAL is judged: a SQL comment, a code
  comment and an unbound `{token}` placeholder are never hits.
  - **Checkable (PT1).** A string literal of a `localization` statement (`INSERT [OR REPLACE] INTO localization`,
    `REPLACE INTO localization`, `UPDATE localization`) in a SQL file under `stage/server/db/world/` (migrations and
    `world/data/`), when it says a feature is missing or unbuilt.
  - **Not checkable by a Write/Edit hook (d).** The client's `lang.json` lives INSIDE `stage/client/data/general.hba`, so
    no file write shows it; it is written through the Workbench MCP's `set_entry_text(path, text)`, whose `text` is the
    whole entry, so a `PreToolUse` matcher on that tool could read it but cannot tell which lines are new (it would judge
    the whole file on every save, a flood of old hits). Not built: it needs a `settings.json` matcher and a new action,
    outside this module. Player text in a C++ string literal is a standards fault of its own (strings live in lang.json),
    and text in a table other than `localization`. And the judgement itself: a phrase list is a floor, so wording not on
    it ("No arrow has ever flown here") passes.
- **A scan of the data fits better than a hook for the part a hook cannot reach, and a git pre-commit check for the
  rest.** One script that reads every `localization` row from the built world database (or the migrations) and `lang.json`
  from the archive, and applies PT1's phrase list, would cover the seed dumps, `lang.json` and every writer (Bash, a
  script, the Workbench) once per run, and belongs in the verify scripts. A pre-commit check over the staged diff would
  report once per change set. Neither is built (a git hook is the user's to approve).
- **Scope: a PROJECT hook, not global.** The table, the paths, the `built-ok` waiver and a phrase list tuned to this
  project's corpus are all this repo's.
- **Where it hangs:** a NEW module, `rules/write/pt1_player_text.py`, registered with the write action in `std_guard.py`
  and the collector; `settings.json` unchanged. It reuses WK1's SQL helpers (`migration_source`, `sql_waived`, which gained
  a marker parameter) and `hooklib/output.py`.

**What it checks.** A rule reports only the lines the write CHANGES. The SQL is scanned once with a comment/string/`;`
tokenizer (comments and strings run to the end of the text when unterminated, so a hostile file stays linear); the
statements whose head is a localization write contribute their string literals; a literal that sits in a WHERE clause (a condition on the old row, such as `WHERE text = 'No bow exists ...'`) is
not judged, a WHERE ruling the rest of its own parenthesis level; each literal is matched with its
`{...}` placeholders blanked (to a filler that is neither a space nor a word character, so a token neither joins nor
splits a phrase) and a multi-word phrase matches across a run of up to 16 whitespace characters (`GAP_MAX`), a line wrap included; a match is reported on the line it starts on (a multi-line literal reports the right line).
The phrase families, all case-insensitive except the markers:

- said outright: `unimplemented`, `not (yet) implemented`, `not yet supported | in the game | in this world | exist...`,
  `yet to be implemented | added to the game | added to this world`;
- markers: `coming soon`, `under construction`, `work in progress`, `placeholder text | description | name`, and the upper-case
  `WIP`, `TODO`, `TBD` (`lorem ipsum`);
- promised: `will | would be implemented`, `will | would be added | introduced later | soon | in a future | in the next | with
  a next ... | to the game | to the world`, `in a future | later update | version | patch | release | build`, `when | once it
  | the X is implemented`;
- absent: `no <noun> exists in this world | the game | anywhere in the game` followed by `yet | currently | as of now |
  right now | at present | for now` (without the marker "No finer blade exists in the world." is in-world praise and
  passes), `does not | doesn't exist (in this world) yet`, `exist(s) ... yet` (no comma, so "exists, yet few take it" passes);
- inert: `does | do nothing (at all) yet | for now | at present | currently`, `no effect yet | for now ...`, `nothing uses |
  consumes | fires it yet`.
- **Not matched on purpose (the false-positive risk the user named, and the in-world shapes found in the corpus):** a
  bare `yet` (an NPC "not yet laid out for trade", "Nothing sealed yet", a status "for two seconds yet"), a bare `does
  nothing` (Berserk: "It does nothing whatever for spellcraft"), `not yet ready | built | available`, `will be built`, `once
  the wall is built`, `will be added to your party`, `No finer blade exists in the world`, a literal in a WHERE clause, and lower-case `todo` /
  `wip`. Each is a must-not-fire case.
- **Waiver:** `-- built-ok: <why>` (non-blank reason) on the line or in the unbroken comment run above it, for a phrase that
  is in-world speech and not build state. A bare `built-ok:` does not waive.
- **Scope of files:** `stage/server/db/world/**/*.sql` only. Not `dev/`, `player/`, `gamedata/`, a non-`.sql` file, or a
  text over 1,000,000 characters (the cap every module uses). The generated seed dumps `world/data/0001-0008` are 1.6-2 MB
  ("DO NOT HAND-EDIT ... re-extract") and so are over the cap by design.
- **The message** names the rule and the CLAUDE.md bullet: describe what it does once built, build state belongs in docs and
  tickets, a `{token}` placeholder or a SQL comment may say what is pending, `built-ok` for in-world speech.

**Measured 2026-10-06.**

- **Self-test:** 147 cases (PT1's own; the collector total is 1942, 1795 before), 0 failures in 3 of 3 full runs. 107 table
  cases, 55 must-fire and 52 must-not-fire (every statement form, every phrase family, the ordinary-prose shapes, placeholders, comments in three
  positions, other tables and other statements on the same line, a `;` inside a literal, the waiver forms, the
  other paths) plus line-number checks, the on-disk path (an edit that touches an unrelated line, one that rewrites the
  phrase's line, one that removes it), the log and deny path, and hostile inputs (20,000 statements, an endless `/*`, an
  endless quote, a 100 KB literal, inside 2 s together; and 19 whitespace-run shapes, each inside 1 s: 50,000 spaces,
  newlines or tabs after `no`, `when the`, `once the`, `not` and `does nothing`, `no ` x20,000, `when the ` x20,000,
  `when the` plus five spaces x20,000, and 50,000 spaces before a real phrase). Mutation-style finding while building it: the census showed the
  `world/data` dumps missed because a statement head sat after a long comment block (the head window was capped at 200
  characters); now uncapped, with two regression cases (an 880-character `--` block and a `/* */` block above a statement).
- **Corpus: every localization string literal in the world SQL, 12,214 in 63 of 134 files (12,036 once the 178 literals that sit in a
  WHERE clause are set aside, see the second review fix).** Candidate phrases tried first:
  bare `yet` hits 21 literals (the Arrow Protection phrase and three in-world uses), `does nothing` hits 10 (Berserk
  only); neither is in the rule. The rule's phrase list fires on exactly the three Arrow Protection variants and on
  nothing else: **0 false positives in 12,036 judged literals.**
- **Migration census, as whole-file Writes:** with the 1 MB cap in force, 2 files / 4 lines (`0109` lines 201, 264;
  `0110` lines 222, 241), all the Arrow Protection phrase. With the cap lifted, to see the dumps: 9 files / 18 lines, three
  distinct texts, all the same phrase (`0109`, `0110`, `world/data/0001-0006` and `0008`); `0016_arrow_protection_text_with_bows.sql`,
  which corrects it, is clean. 18 of 18 real. The slowest file (a 2 MB dump) took under 100 ms.
- **Replay** (`replay.py --pre-move --show PT1`, 7,667 Write/Edit calls): 0 hits. The history holds 44 Write/Edit calls
  on `stage/server/db/world/**.sql`, one of which mentions `localization`, and none holds the phrase: the Arrow Protection
  text was written outside the window or by a script. So the replay proves nothing about recall and one real write about
  false positives; the census is the evidence.
- **Honest limit of recall:** only one family of phrase exists in the real data, so the other families (`coming soon`,
  `TODO`, `not yet implemented`, ...) are measured by self-test cases alone. They are guesses at how the wording will recur.
- **Cost:** in-process 2.2 ms on a 242-line migration (median of 20); live, JSON on stdin, 310-370 ms wall including
  interpreter start-up, rule time 2-7 ms. End to end: a new migration holding the phrase logs PT1 on the phrase's line (a
  `-- ... TODO` comment on line 1 is ignored); an edit of the real `0109` that rewrites the phrase's line logs line 201
  only; the corrected text, the waived line, a comment-only phrase, a `{not_yet_implemented}` placeholder, an edit that
  touches another line, a `player/` file and garbage on stdin all print and log nothing.

**Second review, 2026-10-06 (three nits, each fixed with cases, each shown to be caught by reverting it).** (1) WK1's
`sql_waived` (shared by PT1) scanned down to index -1, so a waiver on the LAST line of a file waived a hit in the
first three lines (`lines[-1]`); it stops at 0 now (WK1l 2 and WK1c 2 new must-fire cases, PT1 2; reverting fails 4 and 2
cases). (2) PT1 judged literals in a WHERE clause, so a corrective `UPDATE localization SET text = 'fixed' WHERE ... text =
'No bow exists ...'` fired; only literals outside every WHERE are judged now (reverting fails 5 cases; the corpus drops
178 literals, hits unchanged at 18). (3) the "no X exists in this world" family needs a build-state marker (reverting
fails 2 cases, the keener-blade ones, where words follow the sentence). Also `\s+` in multi-word phrases (4 cases) and a
neutral placeholder filler. The Arrow Protection text still fires.

**Third review, 2026-10-06 (one regression from the `\s+` nit, fixed).** An unbounded `\s+` between two words, beside the
overlapping `[\w' -]` / `[\w ]` classes of the "no X exists", "when the X is implemented" and "once the X is implemented"
alternatives, backtracks quadratically: `when the` plus 4,000 spaces took 8.1 s (`once the` 7.2 s, `no` 2.2 s) against the
10 s hook timeout, which fails open, so a long run could have switched the rule off for that write. The gap is
`\s{1,16}` now (`spaced()`, `GAP_MAX`); a longer run is not a phrase (`not` + 17 spaces + `implemented` passes, with 16 it
fires). Measured after the fix: 50,000 spaces after `no` 0.05 s, after `when the` 0.04 s, after `once the` 0.06 s; the
worst of 100 hostile whitespace shapes (every phrase opener x spaces, newlines, tabs, `no ` x20,000, `when the` plus five
spaces x10,000, ...) 0.22 s. Reverting the bound fails the new cases (3.2 s on `when the` at only 3,000 spaces, plus the
17-space case). The other `[\w ]` classes are bounded and carry no `\s` beside them.

**Is it ready to enforce? No.** The false-positive side is clean on 12,036 literals, but recall is measured on one phrase
and English wording drifts, so a miss is silent while an over-reach would block a legitimate in-world line. It is a
reminder at the moment of writing. Keep it log-only; `ENFORCE` is untouched and the self-test asserts it. The user's call
if hits over time earn more.

## 35. no raw keys: a lang key gets its lang.json entry in the change that first uses it - LK1c, LK1k (class c, log-only)

User, 2026-10-17: "no raw keys, it should have been part of the process when you created the raw key". Recorded in
`CLAUDE.md` ("code (binding)", the localization bullet, "No raw keys"): a new lang key gets its `lang.json` entry in the
same change that first uses it; a change that shows a raw key is not done.

- **Classification: (c) partly checkable.** Not covered by an existing id (P1k looks at key NAMES only; PT1 judges SQL
  text; the "strings have one owner" rule, sect. 20, is class d). `lang.json` is an entry inside
  `stage/client/data/general.hba`, so a write hook cannot read it as a file; `hooklib/lang_keys.py` reads it with
  `hbacli extract` on a copy of the archive (74 ms for the copy and extract), caches the ids in
  `build/hooks/lang_keys.json` keyed by the archive's size and mtime, and fails open (no archive, no hbacli, a timeout,
  bad JSON: the rule is silent).
  - **Checkable.** LK1c: a changed `src/client` C++ line calls `lang::get` / `format` / `localized` with a literal id that
    is not in `lang.json`. LK1k: a changed line carries a key-shaped literal (`"group.name"`) whose first segment is a
    `lang.json` group and which is not a key. Skipped: a literal ending `_` (a prefix a key is built from), file names,
    `#include` lines (other preprocessor lines, `#define` included, are read by the hook and the build check alike), comments, the id of an `add_widget*` agent-bridge widget.
  - **Not checkable by a tool-call hook (d part).** (1) **Order.** The entry lands through the Workbench, so code written
    BEFORE its entry fires and is not yet a violation; only the end of the change can say it is done. (2) An id built at
    run time (`"settings.tab_" + name`) is invisible, and so is a call whose literal sits on a later line than
    `lang::get(` (the patterns read one line). (3) A Workbench `set_entry_text` is not a file write.
- **A build-time check fits better, and is staged: `check_lang_keys.py`** (install target
  `src/tools/scripts/check_lang_keys.py`; staged in `working/.claude-working/hooks/`). It reads every id `src/client`
  names with the same two patterns, extracts `lang.json` with `hbacli` and exits 0 / 1 (a raw key would show) / 2 (could
  not run). Run it before a commit, after a build, or from `world_self_test_verify.ps1`-style verify scripts; a git
  pre-commit hook would call the same script (blocking a commit is the user's call, and a hook that runs hbacli at commit
  time needs hba-lib built). First run on the live tree, 2026-10-17: 893 ids, 3 unresolved (`chat.message`, an agent
  event name; `chatcmd.tell.param.who` / `.text`, `name_key`s the server-cache chat-command list carries), 3 prefix
  literals unchecked. Each takes `// lang-ok: <why>` or an entry.
- Waiver: `// lang-ok: <why>` (non-blank reason) on the line or in the unbroken run of comment lines above it, through the
  shared `waiver.py` parser, for an id that is not a `lang.json` key.
- Scope: `src/client/**.cpp|.h` Write / Edit / MultiEdit, never `working/`. Project hook, not global: it names this repo's
  `general.hba` path, `hba-lib` sibling checkout and the `lang::` API.
- Replay (2026-10-17, 8,650 Write/Edit calls, 3,974 on C++ under `src/`): every key use written, judged against an empty
  `lang.json` then split by today's: LK1c 37 calls / 247 lines, 240 of them resolve today and 7 do not (all in the
  retired skills screen and the mailbox, 7 of 7 sampled real); LK1k 50 calls / 362 lines, 317 resolve today and 45 do not
  (45 of 45 hand-read: all lang ids, 38 in the retired `skills_placeholder.h` / `skills_dialog.cpp`, the rest renamed
  keys). Live, against the lang.json of the moment, only the ids absent AT THE TIME fire, which is the code-first order
  and cannot be told from a forgotten entry. The replay's first run counted agent-bridge widget ids (`"login.login"`) as
  unresolved keys; excluded now, and the build check has the same exclusion.
- Cost: the first live call after the archive changes 97 ms in the rule (copy + extract), 22 ms with the cache; a call
  with no `"` or no key-shaped literal never reads the cache.
- Self-test: 49 cases (`lk1_lang_keys` 44, `lang_keys` 5), 0 failures; the collector total 2304 -> 2351.
- **Ready to enforce? No.** The order problem is intrinsic: a deny at the edit that adds the call would block the correct
  sequence (call first, entry through the Workbench next). It is a reminder at the moment of writing, log-only; `ENFORCE`
  is untouched. The enforcing candidate is `check_lang_keys.py` at the end of a change.

## 36. read a long file in parts, never dump it whole - D1c, D1s (class b, log-only)

**Retired 2026-10-20 (HB-0703).** The project keeps only LK1 (user, 2026-10-20: the read-only hooks scrap except the lang key without a lang.json). History below; the rule no longer runs from the project hooks.

User, 2026-10-19, in a usage-review brief: "A PreToolUse hook on Bash/PowerShell: when a `cat` targets a file over ~300
lines, or a `sed -n a,bp` range is over ~200 lines, block it and tell the agent to `grep -n` first and then read a narrow
range", and "Replay it against past transcripts to check that the thresholds don't cause extra turns (each extra turn pays
setup again)". Recorded in `.claude/docs/team_workflow/3.2-short-runs-and-ticket-packet.md`, "Keep agent runs short", Reading files.

- **Classification: (b) hookable.** The command text names the files and the range, and the file length is one read
  away at hook time. Not covered by an existing id. A build-time or git check does not fit (a dump is a moment in a
  session, not a property of the tree). Nothing to wire: `shell_guard.py` already runs on Bash|PowerShell; it gains the
  action `read` (`rules/read/`), the first rule there.
- **What fires.** D1c: `cat` (Bash and PowerShell), `Get-Content` / `gc` / `type` (PowerShell only: in Git Bash `type` is
  a builtin that names a command) over files totalling more than `CAT_LINES` (300) lines, several files and globs summed.
  D1s: `sed -n` with `a,bp` ranges (`-e` repeated, `$` as the end) printing more than `SED_SPAN` (200) lines, the range
  clamped to the file's length; `sed` with no file (stdin) never fires. Segments are read per `split_top_level`; a `cd`
  earlier in the command moves the base for relative paths.
  - **Exempt (fails open).** Output piped into anything but a pass-through (`cat tee less more sort nl tr Out-String
    Out-Host Write-Output Get-Content`): `grep head tail wc sed -n awk Select-Object Select-String Measure-Object`, a file
    writer, a script, all count as cutting it. An output redirect (`> >>`; `2>&1` and `2>/dev/null` do not count). A
    heredoc (`cat <<EOF`, `cat > f <<EOF`: a write). `cat` with no file or `-`. A word with `$`, a backtick, `%` or `~`.
    A missing or unreadable file. A PowerShell `-TotalCount -Head -First -Tail -Last` (and prefixes). A parenthesised
    `(Get-Content f)[0..40]`. `$(cat f)`. Unbalanced quotes.
  - **Never opened:** a UNC or device path (`//host/x`, `\\host\x`, `//./x`), a path rooted without a drive, `C:name`, and a call with more than `MAX_FILES` (40) path words or files: a dead share stalled a read for 21 s, past the hook's 10 s timeout (review finding, 2026-10-19). `2>&1`, `>&2` and `&>` are masked before the command is split, so `cat f 2>&1 | head` is a pipe into a cutter, not two commands.
  - **Binary files:** the count is of `
` bytes in the first 256 KiB, so a binary file counts whatever newline bytes it happens to hold.
  - **Measured at hook time:** at most `READ_CAP` (256 KiB) of the file read and its newlines counted; replay median
    0.24 ms per call in the rule, p95 0.62 ms, max 9.3 ms (the call's wall time is the interpreter start, unchanged).
- **Message** (both ids): `grep -n <pattern> <file>` first, then the Read tool with offset and limit, or `sed -n 'a,bp'`
  spanning 200 lines or fewer.
- **Two ids so the arms enforce separately**, because the replay finds the arms differ (below). `ENFORCE` is untouched:
  D1c and D1s are log-only.
- Waiver: none. A dump of a file the agent must see whole (a 320-line header it will rewrite) is an ordinary read; the
  rule is a reminder, and it is the user's call whether it blocks.
- **Replay** (2026-10-19, `replay_dump.py` + `analyze_dump.py`, staged next to this hook; 1,189 transcripts, 9 main and
  1,180 subagent; 56,449 shell calls; 11,828 uncut cat / sed / Get-Content segments of any length). The file length is
  the file's length now, checked against what the call returned then (a file that grew since would otherwise be a false
  hit: 213 such calls are rejected). At 300 / 200: **559 hit calls in 245 runs**, 558 inside subagents. D1c 243 (236
  `cat`, 7 `Get-Content`/`gc`; `type` and `cat` in PowerShell never occur in the history), D1s 316. By agent type: client
  168, server 160, review 66, claude 59, sql 58, general-purpose 23, Explore 16, test 7, demo 1, main 1. The hits
  returned **7,981,333 characters** (about 2.0 M tokens; median 14.5k, p90 24k per hit; 96 of them were over the 30 KB
  inline limit and came back as a 2 KB stub, so this undercounts).
- **Hand check, 24 hits drawn at random (seed 7):** 23 of 24 were what the rule means (a whole file, or a range past
  200, no cutting filter). The 24th (a `git diff` chain whose output was persisted, 50 KB) cannot be read back, and is
  not shown to be wrong. No heredoc, redirect, pipe-to-grep or missing-file hit. What the sample shows instead is that
  many D1s hits are chunk reads of 211-261 lines, ordinary work that is not a dump.
- **Does a block cost turns? What the transcripts say about the next 15 calls.** Of the 559 hits, 232 (41%) were not
  followed by another look at the same file, 300 (54%) were followed by a `grep` or a narrow read of it (the dump did
  not settle it), 80 by a second full read. A median 82 tool calls were left in the run after a hit (mean 70, capped at
  100). A block is itself a turn; for `cat` it then needs `grep -n` and a narrow read (+2 turns, +1 when the agent read the
  file in parts anyway); for `sed` the agent re-issues the read shorter (+1).
  - Cost model, in token-turns (one dump token carried one turn = one unit; one extra turn = 60k units), `--cap 100`
    turns carried, the narrow reads that replace a `cat` charged at 25% of it, a `sed` credited only the lines above 200:

    | arm | hits | extra turns (no learning .. learns after the first block) | saved | setup paid | net |
    |---|---|---|---|---|---|
    | D1c cat | 236 | 342 .. 234 | 49.1 M | 20.5 .. 14.0 M | +28.6 .. +35.0 M |
    | D1c Get-Content | 7 | 11 .. 10 | 1.8 M | 0.7 .. 0.6 M | +1.1 .. +1.2 M |
    | D1s sed | 316 | 316 .. 111 | 22.3 M | 19.0 .. 6.7 M | +3.3 .. +15.6 M |

    D1c wins in most cases; **D1s is a coin toss**: 189 of 316 sed hits lose even before learning, and a third of them
    (110) are spans of 201-250 lines, where blocking only costs a retry.
  - **Sensitivity to run length** (turns carried, cap): cap 30: D1c -0.5 .. +6.0 M, D1s -10.2 .. +2.1 M; cap 60: D1c
    +14.4 .. +20.9 M, D1s -3.4 .. +8.9 M; cap 150: D1c +38.4 .. +44.9 M, D1s +8.4 .. +20.7 M. D1c breaks even near
    30 turns left in the run, D1s only pays when a run has 100 or more.
  - Threshold sweep (net M, no learning / learns): cat > 200: +42.0 / +51.2, > 300: +29.7 / +35.0, > 400: +13.8 / +16.1,
    > 500: +9.5 / +11.0. sed > 200: +3.3 / +13.3, > 250: -0.5 / +5.2, > 300: -0.7 / +1.8, > 400: -1.0 / -0.3. Cat hits
    that came back under 3,000 characters (81, nearly all persisted stubs) are net negative (-3.2 M): the output was already
    capped, so the dump was not the cost.
- **Threshold recommendation.** `cat` 300 stays (it is the user's number, and it pays in all but the shortest runs;
  lowering it to 200 would add about +12 M for 127 more hits, which is worth a look after a week of live log). `sed` 200 does not clearly pay at any threshold (best case +3 M on 316 hits with 189 losers); the genuine
  dumps in that arm are the 28 hits over 500 lines. If the arm is ever enforced, use `SED_SPAN = 400` (49 hits, near
  neutral, and it catches only the near-whole-file reads); at 200 it mostly blocks 211-261 line chunks and pays a
  retry. The constants are `CAT_LINES` and `SED_SPAN` in `rules/read/d1_whole_file_dump.py`. Staged at the user's 300 /
  200 because the rule is log-only and a log needs the user's number.
- Scope: project hook, generalised (root from `CLAUDE_PROJECT_DIR` or the event's cwd, nothing about this repo in the
  rule). **It could be global**: nothing in it names this project, and the rule is useful in any repo where agents
  read with `cat` and `sed`. It stays a project hook because the global tree is the user's decision (global hooks need
  approval), and because the thresholds were measured on this project's files.
- Self-test: 83 cases in `d1_whole_file_dump` (70 command cases) (must-fire: cat, several files, `cat -n`, MSYS paths, `cd` then cat,
  `cat | cat`, `2>&1`, sed ranges and `$`, `Get-Content`, `gc`, `type`; must-not-fire: small file, exactly 300 / 200,
  missing file, every cutting pipe, redirects, heredocs, `cat -`, variables, `$(cat f)`, stdin `sed`, `sed -i`, narrow
  sed, PowerShell cutting flags, the Write tool; plus five real-file cases and the independent-arm check). The collector
  reports 2435 cases, 0 failures.
- **Ready to enforce? D1c: a candidate, after a week of live log (nothing in the log yet).** The replay supports it, but
  two things the replay cannot see are a deny's effect on how an agent works (does it grep or does it fight the block)
  and a file that was legitimately needed whole; both are what the live log is for. **D1s: no**, for the reasons above.
  Enforcing either is the user's call, and nothing has been added to `ENFORCE`.

## install, 2026-09-28

Installed by the PM after the hooks3 audit (208/208 self-test; W2 and W3 "install enforced as is").
W2 and W3 are in ENFORCE by the user's decision; W1 stays log-only. Known gap in W3: a UNC path to
this same machine (`\\host\C$\...`) that points inside the root is treated as outside - agents do not
emit UNC paths for local files, so it is recorded rather than handled.
