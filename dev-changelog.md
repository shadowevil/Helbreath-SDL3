## The client release moves to 0.0.2-alpha, the servers and databases stay put

### Project
**Changed**
- `client_release` -> `0.0.2-alpha` in `src/shared/util/version.h` (user-approved, as a release bump must be). `server_release` and `sql_release` stay at `0.0.1-alpha`: `git diff b8959ab..HEAD` shows 23 changed files under `src/client/` and **zero** under `src/server/`, `src/loginserver/`, `stage/server/db/` or `src/shared/db/`, so neither had anything to show for a bump. The only shared change is the `log.h`/`log.cpp` observer hook, which is inert unless registered and is registered only by the client.
- Verified in the running binaries rather than assumed: the client banner reads `0.0.2-alpha:DEV.1647+24279`, the world server `0.0.1-alpha`, and `database release 0.0.1-alpha` - the three components now legitimately differ, which is the point of versioning them separately.

Summary: `client_release` moves to 0.0.2-alpha for the footstep, map-load and agent-bridge work; server and sql hold at 0.0.1-alpha because nothing in them changed. (2026-09-03)
