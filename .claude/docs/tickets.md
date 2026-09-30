# tickets (read before filing, updating or closing a ticket)

*KEPT WHOLE (2026-09-29): an operational doc read start-to-finish before touching tickets; its sections
presuppose each other (the fields, then the CLI that edits them, then the viewer that shows them).*

Tickets are the project's queue of findings and asks (user, 2026-09-29: "a proper queue/ticket system ...
json tickets with a hosted website so I can see the tickets"). They replaced the ticket list that lived in
`.claude/design/plans/next_patch.md` and the open findings of `.claude/design/plans/cleanup_backlog.md`,
both migrated on day one (HB-0100..HB-0150). **Chat is still where a finding is reported; the ticket is
where it is kept.**

Contents: 1. where tickets live - 2. the fields - 3. filing and updating (the CLI) - 4. the viewer -
5. rules - 6. what is not built

## 1. Where tickets live

| path | what |
|---|---|
| `.claude/tickets/HB-NNNN.json` | one ticket per file, named after its id |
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
| `status` | `open` / `in_progress` / `blocked` / `done` / `wont_do` |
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
python src/tools/tickets/tickets.py list --active --owner client
python src/tools/tickets/tickets.py list --tag bridge --severity high,medium --text widget
python src/tools/tickets/tickets.py show HB-0105
python src/tools/tickets/tickets.py validate
```

- `new` takes the next free id; `--body-file -` reads the body from stdin. Defaults: `--status open`,
  `--target next`.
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
python src/tools/tickets/serve.py --foreground run in this console (debugging), Ctrl+C to stop
```

- **Port 18480**, clear of the game (login 18100, world 18201, inter-server 18301) and the verify scripts'
  181xx-183xx. The default bind is `0.0.0.0` so the user's phone on the same network can open it; it prints
  `http://127.0.0.1:18480/` and one `http://<LAN IPv4>:18480/` per private address, the default-route adapter
  first.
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
  read fresh from disk per request, `Cache-Control: no-store`) and `/api/health`. Anything else is 404 - no
  directory listing and no path traversal (a path is matched exactly, never joined). It sends a
  Content-Security-Policy allowing scripts only from itself.
- **Refresh shows edits**: the page reloads the tickets on the refresh button and whenever the tab or the
  home-screen app comes back into view.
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
- **Close with evidence**: `set <id> --status done --link-commit <hash>`, and add a line to the body saying
  what verified it. `wont_do` needs a line saying why.
- **Agents may file and update tickets in their own area**; the PM owns severity and `target_patch` calls on
  tickets the user filed, and anything the user must decide (PM default, 2026-09-29 - the user may rule
  otherwise).
- A ticket that becomes a design question moves its reasoning to a plan or the decisions ledger and links it;
  the ticket keeps the ask.

## 6. What is not built

- No editing from the page - it is view-only by the user's decision (2026-09-29).
- No comments, assignees beyond `owner_area`, or history beyond `git log` of the file.
- No authentication: anyone on the LAN who can reach port 18480 can read the tickets. Use `--local-only` on an
  untrusted network.
