# Cache ledger (HB-0796) - contract agreed, build pending

User ruling 2026-10-30: "use the same hashing we already do - it doesn't have to be cryptographically secure, it's
strictly a ledger of cache file names we are expecting. The client reads that list and checks. If the content hash and
file name hash do not match, it re-gets the cache from the server."

Design: read-only Opus pass, 2026-10-30. PM defaults taken (user may overturn): no byte size in the ledger (the ruling
needs the hash only); the client's startup disk load goes, so a failed login-phase cache request shows character select
without presets (login just succeeded against the same server).

## 1. Client files

- Today: `<guid>.bin`, guid = FNV of a seed + resource id, not content (content_cache.cpp:60-63, 140-148); locale not in
  the name (content_cache.h:351); hash recomputed on load (:202) and only offered, never checked; startup loads
  `cache_resources::all` (helbreath_game.cpp:231); hand lists char_select / world_enter / all (content_cache.h:26-93).
- New: `<fnv1a_64(bytes):016x>.bin` in the same folder. The name is always the hash the client computed; a server hash
  that disagrees logs a warning (as content_cache.cpp:255-261) and is not re-fetched that session. Content-addressed:
  identical bytes share one file, so deletes are reference-counted over held resources.
- Removed: `file_id`, the guid constants, `cache_resources` lists, the startup `load()`. Files are read only when a
  ledger names their hash.
- Migration: none. Old guid files never match; a returning client downloads once (~75 KB), the sweep deletes them.

## 2. Messages (next to protocol.h:117-120; re-check the ids are free)

| Message | Id | Direction | Layout |
|---|---|---|---|
| `cache_ledger_request` | 0x00CA | client -> server | `string locale` (u16 length + bytes, as protocol.cpp:5005) |
| `cache_ledger` | 0x00CB | server -> client | `string locale` (the locale served; falls back to `cache_default_locale`), `u8 count`, `count` x `{u16 resource, u64 hash}` |

- `count` <= `max_cache_resources` (enum-derived); one entry per resource; localized entries carry the served locale's
  hash. `entry_fixed_size = sizeof(u16) + sizeof(u64)`. Send over the cap throws via `require_cache_resource_count`
  (protocol.cpp:219); read refuses over-cap, id outside `[cache_resource_first_id, id_end)`, duplicate id, truncation.
- Fronts `cache_sync_request` / `cache_sync_response`, whose layout is unchanged: ledger request -> ledger -> client
  checks each entry (in memory? else `<hash>.bin` exists and hashes to its name? keep : delete + want) -> only if
  something is wanted, `cache_sync_request(locale, wanted, client_hash = 0)`; 0 never matches, so bytes come back
  (cache_service.cpp:1514-1540). Only 0x00C0's comment changes.
- Login: `login_screen::begin_cache_sync` (login_screen.cpp:203) sends the ledger request; on the ledger, `finish()`,
  then `begin()` a second request for the sync when needed (server_request has no resend, server_request.h:30-60), else
  character select. Failure: proceed as today (login_screen.cpp:280).
- World: `begin_world_entry` (in_game_screen.cpp:261-283) queues only the ledger request; on the ledger it queues the
  sync request (if any) then `world_enter_request`, so missing bytes still precede `world_enter_response`
  (in_game_screen.cpp:270). One extra round trip, inside `world_enter_deadline_seconds = 20`. The resend path
  (in_game_screen_network.cpp:467) goes through the same function.
- Server: `cache_service::ledger(locale)` lists every `m_entries` key under `""` or the locale (cache_service.h:185);
  the world adds `chat_commands` with the per-session hash (as world_runtime_sessions.cpp:880-893). Routed like
  `cache_sync_request` (world_runtime_sessions.cpp:598-605, loginserver/app.cpp:796-800).

## 3. Push batches per locale

`cache_update` has no locale (protocol.h:2725-2735) and `apply_rebuild` pushes only `push_locale`'s bytes to every
client (cache_service.cpp:1634-1666, world_runtime_content.cpp:112-160): wrong once a second locale exists. Fix:
`apply_rebuild_all` / `supply_localized` / `supply_structure` return `std::map<std::string, std::vector<cache_update>>`
(per locale: all structure updates + that locale's localized ones; `push_locale` dropped); `client_session` gains
`cache_locale` (from the ledger's served locale); `push_cache_updates` sends each session its locale's list. One entry
per resource per list, so the cap and u16 count stay. Callers: content_reload.cpp:384-442, world_runtime.cpp:310,
world_runtime_content.cpp:206, loginserver/app.cpp:755.

## 4. Client deletes

- On replace (`store()`): the old `<hash>.bin` goes unless another held resource shares the hash.
- A file whose content does not hash to its name is deleted when found.
- Sweep after the world reconcile, only when a login ledger was also seen this process: delete every `*.bin` that is
  neither held nor in a ledger seen this process (removes the old guid files). A direct-to-world path skips it.
- Memory-only mode (content_cache.h:134): no disk reads, writes or deletes.

## 5. Verification

- Server self-tests (world_runtime_self_test.cpp, registered like app.cpp:435-436): byte layout and round trip; cap,
  bad id, duplicate, truncation refused; ledger == service entries and each hash == fnv1a of `handle()`'s bytes at
  client_hash 0; world `chat_commands` hash matches `handle_cache_sync`; unknown locale falls back and says so;
  two-locale push lists carry their own bytes, one entry per resource, never throw. Login self-test (app.cpp:1042-1072)
  covers the new request.
- Client `content_cache::self_test()` on a scratch subfolder via the self-test hook (in_game_screen.cpp:239): matching
  file kept; mismatched deleted + wanted; missing wanted; in-memory skipped; name = computed hash even when the server
  claims otherwise; shared-hash file survives one replace; sweep keeps both phases' files and deletes guid files.
- Live: a cold folder ends with only 16-hex `.bin` names; a second login sends no `cache_sync_request`; one changed
  byte in one file fetches exactly that resource.

## 6. Split

- Server (owns the shared files; lands protocol first as the contract): `src/shared/net/protocol.{h,cpp}`,
  `src/shared/net/cache_service.{h,cpp}`, `src/server/world_runtime.h`, `world_runtime_sessions.cpp`,
  `world_runtime_content.cpp`, `world_runtime.cpp`, `content_reload.{h,cpp}`, `world_runtime_self_test.cpp`,
  `src/server/app.cpp`, `src/loginserver/app.cpp`, `.claude/design/plans/partial/cache-system.md`.
- Client: `src/client/content_cache.{h,cpp}`, `helbreath_game.cpp`, `login_screen.{h,cpp}`,
  `in_game_screen.{h,cpp}`, `in_game_screen_network.cpp`, `packet_journal.cpp`.
