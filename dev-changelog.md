## Working rules brought up to date - remote git writes on request, agent models per job, and dev servers the PM keeps up

### Project

**Changed**
- Pushes and pull requests happen only when the user asks in chat, never on the PM's own initiative: `CLAUDE.md`'s git rules and `claude_docs/team_workflow.md` lifecycle step 7 (user rule, 2026-09-11).
- `claude_docs/team_workflow.md` Dispatching picks each agent's model by the job - Sonnet 5 for contained work with a concrete lead, Opus 5 for genuinely hard reasoning - and keeps briefs token conscious (user rule, 2026-09-11).
- The PM's duties in `team_workflow.md` add restarting the dev servers at every session start and polling its own inbox during every wave; `claude_docs/environment.md` records that the supervisor dies with the session or a reboot and that there is deliberately no Windows autostart (user rule, 2026-09-11).
- `claude_docs/agent_bridge_playbook.md` warns that `hb_clients discover` attaches to any client on 8791-8798, the user's included, so an agent drives only a client it launched, and that two clients share `bin/client/client.log`.

Summary: working rules brought up to date - remote git writes only on request, agent models chosen per job, and the PM keeping the dev servers and its own inbox; the magic shop work follows on this branch. (2026-09-11)
