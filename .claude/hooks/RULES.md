# hook rules

One section per rule the user has stated, whether or not a hook can check it. Each rule's text in its
owning doc points here by id.

## the framework

Hooks are separate files grouped by action (user standard, 2026-09-28): thin entry points, a shared
library by concern, and one module per rule under `rules/<action>/`, each module carrying its own
self-test cases. Split out of the one-file `hb_hooks.py` on 2026-09-29 as a pure move: same logic,
messages, rule ids and `ENFORCE`; replay counts, self-test total and deny output byte-identical.

    .claude/hooks/
      std_guard.py        PreToolUse Write|Edit|MultiEdit|NotebookEdit  -> action write
      shell_guard.py      PreToolUse Bash|PowerShell                    -> actions execute, delete, write
      agent_guard.py      PreToolUse Agent|Task                         -> action dispatch
      replay.py           offline: the same rule modules over recorded transcripts
      hooklib/            output.py      hit log (build/hooks/hits.jsonl) and the deny JSON
                          policy.py      ENFORCE
                          paths.py       project root, allow-list, MSYS/8.3/junction resolution
                          shell.py       command segmentation, tokenizing, every delete's targets
                          cpp_source.py  C++ lexer, Source, the rule registry, evaluate()
                          runner.py      the PreToolUse flow every entry point shares
                          fixtures.py, selftest.py   the `--self-test` collector
      rules/write/        w3_outside_root.py (W3); cpp/ - one module per C++ rule section below,
                          cpp/__init__.py the aggregate that runs them over one shared Source
      rules/delete/       w2_literal_delete_paths.py (W2)
      rules/execute/      w1_dev_servers.py (W1)
      rules/dispatch/     w5_agent_spawns_agent.py (W5)

| sect. | ids | module |
| --- | --- | --- |
| 1 | C1n, C1d | `rules/write/cpp/c01_scope_indent.py` |
| 2 | C2 | `rules/write/cpp/c02_short_comments.py` |
| 3 | C3 | `rules/write/cpp/c03_constant_placement.py` |
| 4 | C4 | `rules/write/cpp/c04_types_in_headers.py` |
| 5 | C5p, C5i | `rules/write/cpp/c05_pragma_and_includes.py` |
| 7 | C7h, C7c | `rules/write/cpp/c07_using_namespace.py` |
| 8 | C8 | `rules/write/cpp/c08_anonymous_namespace.py` |
| 10 | C10r, C10b | `rules/write/cpp/c10_switch.py` |
| 11 | C11 | `rules/write/cpp/c11_initialized.py` |
| 12 | C12 | `rules/write/cpp/c12_magic_numbers.py` |
| 15 | C15 | `rules/write/cpp/c15_c_strings.py` |
| 16 | C16 | `rules/write/cpp/c16_anonymous_structs.py` |
| 17 | C17 | `rules/write/cpp/c17_raw_arrays.py` |
| 18 | C18s, C18w | `rules/write/cpp/c18_fixed_width_integers.py` |
| 21 | C21 | `rules/write/cpp/c21_true_path_line.py` |
| 23 | W1 | `rules/execute/w1_dev_servers.py` |
| 24 | W2 | `rules/delete/w2_literal_delete_paths.py` |
| 25 | W3, W3-unresolved | `rules/write/w3_outside_root.py` |
| 26 | W5 | `rules/dispatch/w5_agent_spawns_agent.py` |

- Entry points: each is wired in `.claude/settings.json` as
  `python -I -S "$CLAUDE_PROJECT_DIR/.claude/hooks/<entry>.py"`, so a git worktree runs its own copy,
  with a 10 s timeout. `-I` leaves the script's own directory off `sys.path`, so each entry puts it
  back before importing `hooklib`/`rules`. An entry classifies the call into its action(s)
  (`ACTIONS_FOR_TOOL`) and names each action's rule modules; `hooklib/runner.py` runs them, logs every
  hit, and prints one deny merging every module's reason (`combine_deny`: a PreToolUse hook returns
  one decision, so two rules denying one call are joined, never one overwriting the other). It
  catches every error itself (an error allows the call) and always exits 0.
- A rule module offers `evaluate_tool(event)` and/or `evaluate_shell(event)` (each returns `[]` for an
  event it does not judge), `log_rows(...)`, `decide(...)` and `run_self_test()`, and each sees only
  its own hits. The C++ rules register with `@rule` in `hooklib/cpp_source.RULES`;
  `rules/write/cpp/__init__.py` imports them in section order (the order hits are logged and a deny
  is worded) and reads, lexes and diffs the file once per call for all of them.
- A new rule is a new module in its action's directory plus one line in its entry point's rule table
  (a C++ rule: one line in `rules/write/cpp/__init__.py`). A new action is a new `rules/` directory
  and a new `ACTIONS_FOR_TOOL` entry.
- The deny path: `ENFORCE` (`hooklib/policy.py`) is `{"W2", "W3"}`, the user's call (2026-09-28). A
  hit whose id is in it makes the module's `decide()` build a PreToolUse `permissionDecision: "deny"`
  as ASCII JSON, naming the rule, its first line (or command excerpt) and the fix. Every other id is
  log-only and prints nothing. The self-test proves an enforced id denies and a log-only id does not,
  for both the C++ path and the shell path.
- `--self-test` on any entry point (`python -I -S .claude/hooks/std_guard.py --self-test`) runs every
  rule module's own cases and checks, then the few that span modules (every message ASCII, `ENFORCE`
  holds only the user's ids, one call's C++ and W3 denies merged). 414 cases, 0 failures (2026-09-29);
  the "23 rules" it prints is the C++ ids plus W1, W2 and W3, as the monolith counted it.
- `replay.py`: runs the same rule modules over past transcripts (`--pre-move` adds the
  `repos4-Helbreath` history; `--show <id> --sample N` prints hits, including `--show W1`,
  `--show W2`, `--show W3` and `--show W5`).
- Hits are appended to `build/hooks/hits.jsonl`, resolved from `hooklib/output.py`'s own location, so a
  copy of the tree elsewhere logs under its own grandparent, never here. The file rotates to `.1` at
  5 MB.
- Scope: C++ (`.h .hpp .hh .inl .cpp .cc .cxx`) under `src/{client,server,shared,loginserver,tools}/`.
  Never `external/`, `reference/`, `working/`, `build/` or `.backups/`.
- A rule reports only the lines the write CHANGES: live, the file after the write is diffed against the
  file on disk. An edit is judged on what it adds, never on what the file already held.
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

"Comments need to be short and sweet and concise" (code-structure.md sect. 7).

- Fires on a run of 3 or more comment lines (`//`, or a `/* */` spanning 3+ lines). Section dividers
  (`//====`) are exempt, so the sect. 7 divider block passes.
- Replay: 2,110 calls (64% of all C++ writes), 3,301 runs, 25 of 25 sampled real.
- Census: 276 of 331 files, 4,411 runs.
- Real hits, at very high volume. Enforcing it changes how every agent writes.

## 3. constant placement - C3 (class c)

"scoped to the header file if possible as private const variables" (formatting-and-naming.md sect. 3).

- C3 checks the ".cpp" half: a `constexpr` variable anywhere in a `.cpp`, or a file-scope or
  namespace-scope `const` with an initializer.
- Replay: 176 calls, 696 lines, 14 of 14 sampled real.
- Two questions need usage analysis across the tree (checker): whether a header constant is used by one
  class only (so it should be `private static constexpr`), and whether it sits at the top of its header.

## 4. types and class state in headers - C4 (class c)

"Structs and general class variables need to live in the header file" (code-structure.md sect. 4).

- C4: a `struct`, `class` or `union` defined in a `.cpp`.
- Replay: 20 calls, 52 lines, 14 of 14 sampled real (tool `main.cpp`s included).
- The rule allows "an exception argued at the site", so it needs a waiver before it can deny.
- File-scope mutable state in a `.cpp` is left to the checker.

## 5. pragma first, includes at the top - C5p, C5i (class b)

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

"only in CPP files and ideally only inside the function that uses them" (code-structure.md sect. 4).

- C7h: any `using namespace` in a header.
  - Replay: 0. Census: 0.
- C7c: a `using namespace` in a `.cpp` outside a function body.
  - Replay: 4 of 4 real (`load_probe`). Census: 2 of 2 real.
- Using-declarations (`using std::string;`) and aliases are not flagged.

## 8. anonymous namespaces - C8 (class b, advisory)

"This should be used VERY sparingly" (code-structure.md sect. 8).

- Replay: 38 calls, all real anonymous namespaces. Census: 118 files.
- Whether a given one is justified is a judgment call, so this stays log-only: a count to watch, not a
  gate.

## 9. Visual Studio filters (class d)

"The only files that should not be filtered are the entry point file" (project-organization.md sect. 16).

- Nothing in a C++ write shows it. Checker: every `.vcxproj` has a `.vcxproj.filters`, and every
  `ClCompile`/`ClInclude` except `main.cpp` has a `<Filter>` rooted in helbreath, engine, window or
  application.
- Today: 7 projects, 0 filters files.

## 10. no large switches - C10r, C10b (class c)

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

"Any variable declared needs to be set to the default or our default value" (formatting-and-naming.md
sect. 3).

- C11: a fundamental, fixed-width, Win32 or pointer declaration, or a `std::array` of those, with no
  initializer. Class types are default-constructed and not flagged.
- Replay: 5 calls, 7 of 7 real.
- "No unused": better as compiler warnings. The build is at `/W4`; make C4189, C4101 and C4100 errors
  in `common.props`.

## 12. no magic numbers or values - C12 (class c, noisy)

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

"raw char* or char arrays are not desired" (code-structure.md sect. 8).

- C15 flags `char*`/`const char*`, a `char name[N]`, and calls to the C string family (strcpy, strlen,
  sprintf, atoi, strtol and the rest).
- Not flagged: `main`/`WinMain` argv, `what()`, `reinterpret_cast<const char*>` for byte I/O, and
  `unsigned char*`.
- Replay: 55 calls, 123 lines, 16 of 16 sampled real.
- A required C-callback signature is an argued exception and needs a waiver before C15 can deny.

## 16. no anonymous C-style structs - C16 (class b)

"Modern C++ is desired" (code-structure.md sect. 8).

- C16: `typedef struct|union`, or an unnamed `struct {` / `union {`.
- Replay: 0. Census: 1 hit, `stb_config.h` `typedef struct colr_vertex`. That one is kept verbatim for
  stb interop and argued in its comment: an FP on intent.

## 17. no raw arrays - C17 (class b)

"raw `[]` arrays are not" (code-structure.md sect. 8).

- C17: an array declaration or an array parameter. Not flagged: subscripts, `delete[]`, structured
  bindings, lambdas and `main`'s argv.
- Replay: 14 calls, 28 lines, 16 of 16 sampled real.

## 18. fixed-width integers - C18s, C18w (class c)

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
changes. But dryruns and reviews and tests are a must." (team_workflow.md "Dispatching", lines 91-103).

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

User, 2026-09-28: "As the project manager why are other agents launching servers? They should request
a restart - unless it's because they are in their own worktree to which fair." Recorded in
`team_workflow.md` ("is the only one who starts, stops or restarts the dev servers") and in each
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

User, 2026-09-28: "Can we make sure when we do `rm` commands we do fully qualified paths not
static-unresolvable targets?", refined the same day: "wildcards are allowed, but only for files.
Directories and paths up to the file need to be fully qualified." Recorded in `CLAUDE.md` and
`environment.md` sect. 1.

- Hookable. Every target of a typed `rm`/`rmdir`/`del`/`erase`/`rd`/`Remove-Item`(`ri`) is judged
  against the command text alone - no filesystem access needed, so it is fast and side-effect-free
  even though (once enforced) it must run before every delete.
- Applies to the PM and every sub-agent alike, in every worktree - no exemption, unlike W1.
- **Parsing** (`hooklib/shell.py`, shared with W1 and W3): `split_top_level()` splits the command on an unquoted `; && || | &` or a bare newline
  (quote-aware), and swallows a heredoc body (`<<EOF` ... `EOF`) whole, as bash reads it: the body
  starts at the line AFTER the operator (the rest of that line is still commands) and ends at a line
  that is exactly the delimiter (`<<-` strips leading tabs first), so text fed to another program is
  never mistaken for a typed command. `shell_tokens()` drops a leading compound-command keyword
  (`do`/`then`/`else`/`elif`/`if`/`while`/`until`/`time`/`!`/`(`) and env assignments, then tokenizes each segment with
  `shlex.split(..., posix=False)` (so a Windows `C:\...` path never has its backslashes eaten) and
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
- Not covered (documented, not attempted): a delete verb that is not the first word of its own
  segment, e.g. the `rm` inside `bash -c "... ; rm ..."`; a delete inside `python -c "..."`
  (`os.remove`, `shutil.rmtree`) - neither is a shell command this parser can see. cmd.exe-style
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
  `command`) or in a `case` arm (`a) rm x ;;`); a backslash-escaped quote outside quotes (`don\'t`)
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

## 25. writes stay inside the project root - W3 (class b, enforced)

User, 2026-09-28: "any write outside of the C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath is
rejected", then "Or in our case, the working directory claude has referenced" - generalizing it from
a hard-coded path to whatever project the session is in. Allow-list widened the same day: "Memory
folders should be allowed by default" and "C:\Users\ShadowEvil\.claude this entire folder should be
allowed". Recorded in `CLAUDE.md` and `environment.md` sect. 1.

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
    `NUL`, `$null` and an `n>&m` fd dup excluded); `tee`; `cp`/`mv`/`install`/`ln` (last positional);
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
  pip, git internals); a write inside `python -c "..."`; a delete verb that is not the first word of
  its own segment (`bash -c "...; rm ..."`). A subtler gap found while replaying: shell-special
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

CLAUDE.md "the team": "Agents do not spawn agents; only the PM dispatches" (`team_workflow.md`). Incident,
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

## install, 2026-09-28

Installed by the PM after the hooks3 audit (208/208 self-test; W2 and W3 "install enforced as is").
W2 and W3 are in ENFORCE by the user's decision; W1 stays log-only. Known gap in W3: a UNC path to
this same machine (`\\host\C$\...`) that points inside the root is treated as outside - agents do not
emit UNC paths for local files, so it is recorded rather than handled.
