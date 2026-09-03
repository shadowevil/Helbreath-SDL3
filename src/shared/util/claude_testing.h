#pragma once

// Agent/automation testing capabilities: the MCP agent bridge (src/client/agent_bridge.*), which is
// the ONLY client testing surface, plus the --start-screen / --no-agent-bridge / --agent-bridge-port
// command-line hooks that drive it. All of it compiles ONLY in debug builds - release builds contain
// none of these hooks.
//
// Any new testing capability hangs off the bridge. Batch capture, environment-variable hooks and
// scripted test specs are not the direction here - do not reintroduce them.
//
// DEF_CLAUDE_TESTING derives from _DEBUG automatically (user rule); never
// define it by hand in build files.
#ifdef _DEBUG
#define DEF_CLAUDE_TESTING
#endif