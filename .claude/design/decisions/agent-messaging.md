# agent messaging - SendMessage, and the retired mailbox

*How the project manager and the specialist agents reach each other mid-task, and why. The working rules
themselves are `.claude/docs/team_workflow.md` (Dispatching, and "Reaching a running agent").*

## SendMessage and ListAgents - BUILT 2026-09-11

On 2026-09-11 the user reported that `SendMessage` works again in the desktop app and directed the team back
onto `SendMessage` and `ListAgents`, retiring the mailbox. The same day a throwaway background agent verified
the round trip in both directions:

- the agent's `SendMessage` to `main` arrived in the PM's conversation while the PM was mid-task, with
  nothing polled;
- the PM's `SendMessage` to that agent's id, sent after the agent had finished, RESUMED it from its
  transcript, and its reply arrived the same way;
- `ListAgents` listed it as `<agent id> - general-purpose - running`, so the type of every live subagent -
  for our agents, the role - is visible before a dispatch.

| mailbox job | now |
|---|---|
| PM to a running agent (`send --to <role> --for <guid>`) | `SendMessage` to the agent id from the `Agent` result |
| agent to PM (`send --to pm`) | `SendMessage` to `main` |
| agent to agent (`send --to server`) | through the PM: the agent messages `main`, and the PM relays it or dispatches the other side |
| priorities `stop` / `soon` / `fyi` | the first word of the message: STOP / SOON / FYI, with the same meanings |
| polling between tool calls | none - a message is delivered at the recipient's next tool round |
| one agent per role (`claim`, refused with exit 3) | the PM checks `ListAgents` before dispatching or resuming a role |

**Agent to agent goes through the PM** because sibling-to-sibling delivery was not tested, and because the PM
owns every contract anyway - two agents that disagree already hand it to the PM under the deadlock rule.

**What the retirement gives up.** The claim file guarded a role against an agent dispatched by ANY session on
the machine; `ListAgents` shows only this session's own subagents. Specialist work started from a second
session is therefore agreed with this one first - peer sessions appear in `ListAgents` and are reachable with
`SendMessage`.

## The mailbox - RETIRED 2026-09-11

`src/tools/scripts/mailbox.py`: a pull-based message drop under `working/.claude-working/mailbox/<role>/`.

- **Why it existed (2026-09-05).** The desktop app blocked `SendMessage` twice over - the child spawn carried
  `--disallowedTools SendMessage`, and a `PreToolUse` hook denied it as `cli_native_send_message` - so a
  running agent could not be reached. A decision that changed mid-task either landed too late or cost a kill
  and a re-dispatch.
- **What it did.** One inbox per role; reading a message moved it into `read/`; priorities `stop`, `soon` and
  `fyi`; tags (`--for`) so two agents of one role could not consume each other's mail; and from 2026-09-06 a
  per-role claim, minted as every agent's first tool call, that enforced one agent per role behind a
  45-minute heartbeat.
- **What it could never do: push.** It worked only while agents polled, and the PM had to poll its own inbox
  during every wave - an unread message had already left a decision unmade twice.
- **What retired it.** `SendMessage` pushes in both directions and needs no polling, claims or tags.
- **Where it went.** The script moved to `working/reference/historical/scripts/mailbox.py` (gitignored, so local only;
  the tracked copy stays in git history). The message store was deleted rather than kept (user direction,
  2026-09-11). It held 391 messages, 69 of them never moved to `read/` - 42 to the PM, 21 to `client` and 6
  to `server` - which says more about how reliably read state was kept than about what went unhandled.
- Migration `0117`'s header mentions a contract the server agent restated by mailbox. Migrations are
  append-only, so that line stays as history.
