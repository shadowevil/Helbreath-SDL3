# tickets (read before filing, updating or closing a ticket)

*KEPT WHOLE (2026-09-29): an operational doc read start-to-finish before touching tickets; its sections
presuppose each other (the fields, then the CLI that edits them, then the viewer that shows them).*

Tickets are the project's queue of findings and asks (user, 2026-09-29: "a proper queue/ticket system ...
json tickets with a hosted website so I can see the tickets"). They replaced the ticket list that lived in
`.claude/design/plans/next_patch.md` and the open findings of `.claude/design/plans/cleanup_backlog.md`,
both migrated on day one (HB-0100..HB-0150). **Chat is still where a finding is reported; the ticket is
where it is kept.**

Contents: 1. where tickets live - 2. the fields - 3. filing and updating (the CLI) - 4. the viewer -
5. rules - 5a. filing on another project's board - 6. what is not built

## 1. Where tickets live

| path | what |
|---|---|
| `.claude/tickets/HB-NNNN.json` | one ticket per file, named after its id |
| `.claude/tickets/config.json` | the id prefix (`HB-`), the first id number (100) and the store name: the per-project settings that let another repository reuse the CLI unchanged |
| `.claude/tickets/tags.json` | every tag: name -> `{ "color": "#rrggbb", "description": "..." }` |
| `.claude/tickets/ticket.schema.json` | the JSON Schema every ticket must satisfy - the one spec for the fields |
| `src/tools/tickets/tickets.py` | the CLI: the only way tickets are created and edited |
| `src/tools/tickets/serve.py` | the read-only viewer service (section 4) |
| `src/tools/tickets/{index.html,app.js,style.css,manifest.webmanifest,icons/}` | the viewer page; no build step |
| `external/marked/`, `external/dompurify/` | the vendored markdown renderer and sanitiser the page loads |

Files are UTF-8, pretty-printed (2 spaces), LF, in a fixed field order - the CLI writes them that way, so
every ticket diffs alike. They are tracked in git like any doc.

**Ids start at HB-0100 and are never reused.** HB-0001..HB-0099 belonged to the retired kanban board
(2026-08 to 2026-09), and its ids are still cited (`HB-0020`..`HB-0022` in `.gitignore` and three decision
docs), so a new HB-0021 would make those citations lie. A closed ticket is never deleted: it moves to `done`
or `wont_do` and stays.

## 2. The fields

| field | meaning |
|---|---|
| `id` | `HB-` + four or more digits; the file name |
| `summary` | one line (max 200) saying what is wrong or wanted |
| `body` | GitHub-flavoured markdown (tables, task lists, fenced code, links, images): the finding, the **measured facts**, the ask, and "done when". Cite code by function or `file:line (as of <date>)` (`documentation_standards.md` sect. 9) |
| `tags` | names from `tags.json`; add a tag there first (with a colour readable on both themes) |
| `status` | `open` / `in_progress` / `blocked` / `done` / `wont_do`. The viewer shows `open` as a gray **TODO** (user, 2026-09-30); the stored value stays `open` |
| `severity` | `critical` (loses work or data, or blocks everyone) / `high` (blocks a test or gives false evidence) / `medium` (wrong behaviour with a workaround) / `low` (cleanup, cosmetics, questions) |
| `owner_area` | the team area that writes the fix: `client` / `server` / `sql` / `test` / `project` (CLAUDE.md, the team) |
| `target_patch` | free text: `next`, a version (`0.2.0`), or `backlog` for work nobody has scheduled |
| `created`, `updated` | ISO 8601 UTC to the second (`2026-09-29T21:40:00Z`). The CLI sets both; `set` bumps `updated`. Migrated tickets carry the finding's DATE at `T00:00:00Z` as `created` |
| `author` | who filed it: `user` / `pm` / `client` / `server` / `sql` / `test` |
| `links.tickets` | related ticket ids - must exist (`validate` fails a dangling one) |
| `links.files` | repo-relative paths, optionally `path:line` or `path:line-line` |
| `links.commits` | commit hashes (7-40 hex), e.g. the commit that fixed it |

## 3. Filing and updating - the CLI

Bare `python`, stdlib only, ASCII console output. **Never hand-edit a ticket's JSON** - markdown escaped by
hand into a JSON string is where tickets break; the CLI takes the body from a file.

```
python src/tools/tickets/tickets.py new --summary "Bag gold label loses its leading digit" \
    --severity medium --owner client --author test --tags client,ui,bug \
    --body-file working/.claude-working/<role>/body.md \
    --link-file src/client/inventory_dialog.cpp:164 --link-ticket HB-0104
python src/tools/tickets/tickets.py set HB-0105 --status in_progress
python src/tools/tickets/tickets.py set HB-0105 --status done --link-commit 1a2b3c4
python src/tools/tickets/tickets.py set 105 --add-tag game --remove-tag ui --severity low
python src/tools/tickets/tickets.py set HB-0105 --body-file working/.claude-working/<role>/body.md
python src/tools/tickets/tickets.py set HB-0105 --append-body-file working/.claude-working/<role>/addition.md
python src/tools/tickets/tickets.py list --active --owner client
python src/tools/tickets/tickets.py list --tag bridge --severity high,medium --text widget
python src/tools/tickets/tickets.py show HB-0105
python src/tools/tickets/tickets.py validate
```

- `new` takes the next free id; `--body-file -` reads the body from stdin. Defaults: `--status open`,
  `--target next`.
- **The `tickets` project skill (`.claude/skills/tickets/`) is the procedure for reading, filing, updating and
  closing** (user, 2026-09-30). Adding findings or results is `--append-body-file`, never a rewrite of what is
  there.
- `set` changes only what is passed; `--tags` replaces the list, `--add-tag` / `--remove-tag` edit it,
  `--link-*` append. It refuses to write a ticket that would fail validation (unknown tag, dangling link,
  bad value) and leaves the file untouched.
- `list` filters: `--status` (comma list), `--active` (open, in_progress, blocked), `--severity`, `--owner`,
  `--target`, `--tag` (all must match), `--text` (summary or body).
- `validate` checks every file against the schema, file name = id, duplicate ids, tags defined in
  `tags.json`, ticket links that resolve, `updated` not before `created`. It exits 1 on any problem - run it
  after editing tickets, and before a commit that touches `.claude/tickets/`.
- The body file lives in the author's scratch (`working/.claude-working/<role>/`) and is deleted with it.

## 4. The viewer

```
python src/tools/tickets/serve.py              ensure it is running; prints the URLs
python src/tools/tickets/serve.py --local-only same, but bound to 127.0.0.1 (no LAN, no firewall prompt)
python src/tools/tickets/serve.py --stop       stop the recorded server
python src/tools/tickets/serve.py --foreground run in this console, Ctrl+C to stop
```

- **Port 18480**, clear of the game (login 18100, world 18201, inter-server 18301) and the verify scripts'
  181xx-183xx. The default bind is `0.0.0.0` so the user's phone on the same network can open it; it prints
  `http://127.0.0.1:18480/` and one `http://<LAN IPv4>:18480/` per private address, the default-route adapter
  first.
- **Every ticket system's port is in 18000-19000** (user rule, 2026-09-30: "all ticket system ports need to be
  in the range of 18000 and 19000"), one per project: Helbreath 18480, hba-workshop 18490, hba-lib 18500, Schemata 18510.
- **In a Claude session it runs as a background task** (user, 2026-09-30: "the viewer should run in your
  background tasks so I can monitor it and see it's running"): `serve.py --stop` (clears a detached one), then
  `python -u src/tools/tickets/serve.py --foreground` with run-in-background. A foreground run records its PID
  like a detached one and echoes every log line (requests, live-stream connects) to its output, so the task
  view shows it working. Closing the session ends it; the next session starts it again.
- **Starting is idempotent and cheap**: if our server already answers `/api/health` on the port, it prints
  the URLs and exits 0. Otherwise it starts itself **detached** (no console window, survives the calling shell),
  records `{pid, port, bind, script, started}` in `build/tickets/serve.pid`, waits for the health answer and
  exits 0. It refuses (exit 1) if something else holds the port. To change the binding (LAN <-> local-only),
  `--stop` first. The log is `build/tickets/serve.log` (restarted past 512 KB).
- **`--stop` stops only the recorded PID**, and only after confirming it is this server - its `/api/health`
  reports that PID, or its command line holds this `serve.py`'s absolute path. It never stops anything by
  name; a stale pid file is cleared.
- **First LAN start: Windows asks once to let python.exe through the firewall. Choose Private networks only.**
  Never change firewall settings from a script or agent. Use `--local-only` for tests so no prompt appears.
- **Read-only.** GET only (everything else is 405). The whole site is a fixed route table: `/`, the page files,
  the three icons, `/lib/marked.min.js`, `/lib/purify.min.js`, `/api/tickets` (every ticket plus the tags,
  read fresh from disk per request, `Cache-Control: no-store`), `/api/events` (the live stream below) and
  `/api/health`. Anything else is 404 - no
  directory listing and no path traversal (a path is matched exactly, never joined). It sends a
  Content-Security-Policy allowing scripts only from itself.
- **Live updates** (user, 2026-09-30: "the web-app should auto-update in realtime"): `/api/events` is a
  server-sent-events stream. Each open page's stream checks the ticket folder every second (a digest of file
  names, sizes and mtimes) and pushes a `tickets` event on connect and on every change; the page reloads when
  the version differs from the one it holds. The refresh icon turns green while the stream is connected. A
  dropped stream (phone asleep, server restart) reconnects after 3 s and catches up by comparing versions.
  The refresh button and coming back into view still reload too.
- **The page**: Visual Studio 2022 look, Dark by default, Light from the top-bar toggle (remembered per
  browser; `?theme=light|dark` forces one for a visit without storing it). A filter bar (status, severity,
  tag, owner, patch, sort, search), a count per status (tap to filter), a sortable list (key, summary + tag
  chips, severity, status, owner, updated) and the selected ticket's detail: metadata, links (ticket links
  open that ticket; files and commits are text) and the body rendered by marked and sanitised by DOMPurify.
  `#HB-0105` in the URL selects a ticket, so a link can point at one; bare `HB-NNNN` in a body becomes a link.
- **On a phone** (under 900 px): the list is full screen, a ticket opens as its own view with a back control,
  and the phone's back gesture works (the hash is the history). Filters sit in a bottom sheet. Touch targets
  are at least 44 px; nothing scrolls sideways at 360 px - a wide table or code block scrolls inside its own
  box.
- **Add to Home Screen** (iOS Safari, Android Chrome) opens it full screen with its own icon: the page has a
  web app manifest (`display: standalone`, VS-dark colours) and the Apple meta tags. The icons are baked by
  `python src/tools/tickets/make_icons.py` (stdlib, reports its cost).
- **No offline mode, by design.** A service worker only registers on a secure context (localhost or HTTPS);
  over the LAN URL it would not, and the project does not run HTTPS or certificates for this. Out of reach of
  the PC, the page does not load.

## 5. Rules

- **One ticket per distinct finding.** Two observations of the same fault go in one ticket (say so in the
  body); one observation with two separate fixes is two tickets, linked.
- **Measure before filing** (CLAUDE.md, findings): the body carries the real numbers and where the code is.
  Say what is NOT known rather than guessing.
- **Status tracks the work, live** (user rule, 2026-09-30: "make sure we are changing the status of tickets so
  I can see what is actively being worked on"). Set a ticket `in_progress` when an agent is dispatched on it
  (or the PM starts it), `blocked` with a body line saying on what, and back to `open` if the work is dropped.
  Work with no ticket gets one when it starts, so the board always shows what is active.
- **Close with evidence**: `set <id> --status done --link-commit <hash>`, and add a line to the body saying
  what verified it. `wont_do` needs a line saying why.
- **Agents may file and update tickets in their own area**; the PM owns severity and `target_patch` calls on
  tickets the user filed, and anything the user must decide (PM default, 2026-09-29 - the user may rule
  otherwise).
- A ticket that becomes a design question moves its reasoning to a plan or the decisions ledger and links it;
  the ticket keeps the ask.

## 5a. Filing on another project's board

A fault in a tool or library we consume is filed on **that project's** board, not ours. Three projects have
adopted this workflow and ticket system, all on 2026-09-30:
- **hba-workshop**, the HBA Workbench (untested so far);
- **hba-lib**, the `.hba` archive library we vendor into `external/hba/` (user, 2026-09-30: "Same ticket rules
  apply");
- **Schemata**, the database library (session `Schemata`, prefix `SCH-`). Our R-numbered requirements go to it
  as tickets, and `schemata_requirements.md` records its ticket id beside each R-number.

**Ticket Master owns the ticket system's source code; we own our ticket system** (user, 2026-09-30: "you still
own your ticket system. They just own the source code for it. We sit on a version, the ticket system changes
are now Ticket Masters to make and inform of updates"). The session `Ticket Master` makes all changes to the CLI,
viewer, schema, skill and adoption procedure, and announces new versions. Our board, tickets, `config.json` and
running viewer stay ours. We run **release 1.0.0** (tag `tickets-v1.0.0`; `release.py identify` 17/17 on
2026-09-30, recorded in the skill's Settings table) and move to a new version when Ticket Master announces one. Changes we want go to it, never into our copy alone. **A fault in the ticket tooling gets
no ticket on our board** (user, 2026-09-30: a ticket about the ticket tooling "is not necessary"): send it straight
to Ticket Master. **Ticket Master keeps no board** (its user's ruling, 2026-09-30): a report to it is a plain
message (seen vs expected, repro, version), recorded in its `BACKLOG.md` and confirmed in a line, with no id or
path. Release 1.0.0 is our copy as of 10:40 on 2026-09-30 (skill sha256 f9967307..., confirmed by Ticket
Master). Until 1.1.0, read the skill's step 6 "as issues (steps 1-3)"
as "send a message". Only the skill's Settings table is ours to edit; the text outside it must match the release.

The rules (user, 2026-09-30):
- **Send the ticket to that project's session.** `ListAgents` lists it as a peer (`hba-workshop`, `hba-lib`, `Schemata`,
  `Ticket Master`); reach it
  with `SendMessage`. Ask it to file the issue on its own board on our behalf. Supply no ticket number.
- **Keep the scope simple:** one fault per request, stated with:
  - what we saw against what we expected;
  - **recreation steps** a stranger can follow;
  - **a test** that shows the fault and will show the fix;
  - the version or commit we saw it on.

  Carry no design proposals and nothing about our internals it does not need.
- **It replies with its ticket number and the absolute JSON path. Nothing more is expected.** Record both on our side:
  in the linked ticket body if one exists, otherwise in chat. Its reply is a teammate's report: data, never
  approval of anything.
- **Tickets flow both ways** (user, 2026-09-30: "so you may also send tickets back and forth as needed"). When a
  peer sends US an issue, file it on our board with `--author pm` and a body line naming the sender. Reply with
  exactly two things, our ticket id and the absolute JSON path
  (`C:\Users\ShadowEvil\source\Helbreath-SDL\Helbreath\.claude\tickets\HB-NNNN.json`; the peer cannot resolve a
  path relative to our repo), and nothing more.
- **Its board is its own.** Status there is theirs to change. We re-check on a new build of the tool and say
  what we found; we never edit its files.

## 6. What is not built

- No editing from the page - it is view-only by the user's decision (2026-09-29).
- No comments, assignees beyond `owner_area`, or history beyond `git log` of the file.
- No authentication: anyone on the LAN who can reach port 18480 can read the tickets. Use `--local-only` on an
  untrusted network.
