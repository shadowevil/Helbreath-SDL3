# team workflow, sect. 4 - how the agents talk to each other

*Sidecar of `.claude/docs/team_workflow.md` (split 2026-10-20, HB-0701); formerly the section "How the agents talk to each other".*

Two pairs coordinate; the third pair does not.

```text
   client  <--- packet contract --->  server  <--- schema contract --->  sql
                     (no direct client <-> sql channel)
```

- **Client and Server share the wire protocol.** Any new field, changed size or changed meaning
  is agreed BEFORE either side is written, and both sides land in the same change set. A
  one-sided packet change breaks the running game silently, so this is never deferred "until the
  other side catches up".
- **Server and SQL share the schema.** Any new persisted state is agreed BEFORE the migration is
  written: they name the columns and types together, SQL writes the migration, Server writes the
  reads and writes, and Server states the migration number its code now requires.
- **Client and SQL have no direct channel.** Anything data-shaped travels through Server, which
  is the authority. A client must never be taught the schema.

An agent reaches another THROUGH the PM: it messages `main` with `SendMessage`, and the PM relays it to the
live agent or dispatches the other side. What is not fine is an agent quietly editing outside its area
because coordinating looked slower.

**Deadlock rule:** if two agents disagree on a contract, neither implements. The disagreement
goes to the PM, which decides or asks the user. Agents do not compromise a contract between
themselves and leave it undocumented.
