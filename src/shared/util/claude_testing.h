#pragma once

// Agent/automation testing hooks - the MCP agent bridge is the ONLY client testing surface - compiled in debug
// builds only. DEF_CLAUDE_TESTING derives from _DEBUG (CLAUDE.md, code); never define it by hand.
#ifdef _DEBUG
#define DEF_CLAUDE_TESTING
#endif