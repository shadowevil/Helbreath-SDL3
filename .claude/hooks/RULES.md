# hook rules

One section per rule the user has stated, whether or not a hook can check it. Each rule's text in its
owning doc points here by id.

## the framework

- `std_guard.py`: the PreToolUse entry for `Write|Edit|MultiEdit`. It is wired in
  `.claude/settings.json` as `python -I -S "$CLAUDE_PROJECT_DIR/.claude/hooks/std_guard.py"`, so a git
  worktree runs its own copy, with a 10 s timeout. It catches every error itself (an error allows the
  call) and always exits 0.
- `hb_hooks.py`: the rule table (`RULES`, `MSG`), the `ENFORCE` set (empty), `decide()` and
  `--self-test`.
- The deny path: a hit whose id is in `ENFORCE` makes `decide()` print a PreToolUse
  `permissionDecision: "deny"` as ASCII JSON. The reason names each enforced rule, its first line and
  the fix. Log-only ids never print. The self-test proves an enforced id denies and a log-only id does
  not.
- `replay.py`: runs the same rules over past transcripts (`--pre-move` adds the `repos4-Helbreath`
  history; `--show <id> --sample N` prints hits).
- Hits are appended to `build/hooks/hits.jsonl`. The file rotates to `.1` at 5 MB. With `ENFORCE` empty,
  nothing is printed and nothing is blocked.
- Scope: C++ (`.h .hpp .hh .inl .cpp .cc .cxx`) under `src/{client,server,shared,loginserver,tools}/`.
  Never `external/`, `reference/`, `working/`, `build/` or `.backups/`.
- A rule reports only the lines the write CHANGES: live, the file after the write is diffed against the
  file on disk. An edit is judged on what it adds, never on what the file already held.
- Offline (replay), an Edit is judged on its `new_string` diffed against its `old_string`. The rules that
  need the whole file (C5p, C18w) then see Writes only, and C7c sees file scope only when the snippet
  shows it.
- Cost: a live Edit on the largest file (`world_runtime.cpp`, 16k lines) takes about 120 ms, plus
  interpreter start-up.
- Enforcing is the user's call (SKILL.md Step 3). Rules that allow an argued exception (C4, C8, C15, C16)
  need a waiver design before any of them can deny.

Measured 2026-09-28. Replay: 4,994 Write/Edit calls, 3,289 of them on C++ under `src/`, all from the
pre-move history (the new path holds no C++ writes yet). Census: all 331 current source files, judged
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
