# formatting and naming (sections 1-3)

*Kept whole (assessed 2026-10-20, HB-0705): three short sections read together whenever any code is written, and the brace rules lean on the indentation and naming rules; sidecars would be a few KB each. Contents: 1 Encoding, Indentation & Whitespace, 2 Braces, 3 Naming Conventions.*

_Split out of `.claude/docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `.claude/docs/coding_standards.md`._

## 1. Encoding, Indentation & Whitespace

- **ASCII only** in all source files (`CLAUDE.md`, "code"). No unicode
  characters, ever (em dashes, curly quotes, accented letters, emoji). Console/log output is
  therefore ASCII by construction; user-facing text is data in `data/lang.json` (an entry inside
  `stage/client/data/general.hba` - see `.claude/docs/assets.md`), not
  literals. (`common.props` compiles with `/utf-8` so any stray byte is well-defined rather
  than locale-dependent, but the standard is: there are no such bytes.)
- **Tabs** for indentation (single `\t` character).
- No trailing whitespace.
- Blank line between method definitions.
- Blank line between logical sections within a method.
- Space after keywords: `if (`, `for (`, `while (`, `switch (`, `return `.
- Space around binary operators: `a + b`, `x == y`, `i < count`.
- No space after unary operators: `!flag`, `++i`, `*ptr`.
- No space inside parentheses: `foo(a, b)` not `foo( a, b )`.

---

## 2. Braces

**Allman style** for all bodies — classes, functions, namespaces, control flow:

```cpp
class weather_manager
{
	void set_weather(bool start, std::uint8_t effect_type);
};

void weather_manager::set_weather(bool start, std::uint8_t effect_type)
{
	if (start)
	{
		m_is_active = true;
		m_effect_type = effect_type;
	}
	else
	{
		m_is_active = false;
	}
}

namespace hb::client::combat
{
	class resolver
	{
	public:
		void resolve_attack();
		void resolve_spell();
	};
}
```

**Indent namespace bodies** (user rule, 2026-09-28): "Rule of thumb, indentation means scope. While
the `{}` indicates scope as well, we want to make sure we indent when we first enter the scope." Every
body is indented one tab inside its braces, namespaces included (named and anonymous alike), exactly as
a class or function body is. This replaces the earlier unindented-namespace convention.

**Brace placement is not a rule** (user, 2026-09-28): "I don't mind either way whichever is fine." Allman
stays the house style so new code matches its neighbours, but a same-line opening brace is not a violation
and is never churned for its own sake.

**No over-indentation** (user rule, 2026-09-28): "Avoid double indenting. As stated in the prior
message, indentation denotes scope." One tab per scope entered, never two for a single scope.

**The true path goes on its own line** (user rule, 2026-09-28): "for one-line if statements, the true path
should be on it's own line. Makes it easier to put a breakpoint for only the true path instead of checking
it over and over again." It applies to every control statement with a body - `if`, `else`, `else if`,
`for`, `while` - since a breakpoint on a loop body has the same problem. This replaces the earlier
permission to write `if (ptr == nullptr) return false;` on one line.

```cpp
if (ptr == nullptr)
	return false;
```

A single-statement body on its own line may omit its braces (PM reading - the rule is about the line, not
the braces). Multi-line conditions or bodies always use braces.

---

## 3. Naming Conventions

### Classes & Structs

**`snake_case`**, no prefix.

```cpp
class weather_manager;       // Not WeatherManager, not CWeatherManager
class combat_system;         // Not CombatSystem
struct player_appearance;    // No prefix
struct sprite_frame;         // Not SpriteFrame
```

When porting from `working/reference/original/`, the legacy `C`-prefixed / Hungarian names are renamed at the port boundary: `CSprite` becomes `sprite`, `DXC_ddraw` functionality lands in `hb::client::render`.

### Interfaces (Abstract Base Classes)

**`snake_case`**, no prefix. The name describes the abstraction. Implementations get descriptive names.

```cpp
class renderer;              // Abstract interface (not IRenderer)
class game_screen;           // Abstract interface
class dialog_box;            // Abstract interface

class sdl_renderer;          // Concrete implementation
class login_screen;          // Concrete implementation
```

If disambiguation is genuinely needed, suffix with `_base` or `_interface`:

```cpp
class renderer_base;         // Only if 'renderer' alone is ambiguous
```

### Methods & Free Functions

**`snake_case`**, no Hungarian return-type prefixes.

```cpp
bool initialize();           // Not Initialize(), not bInitialize()
int get_map_index();         // Not GetMapIndex(), not iGetMapIndex()
void process_entities();     // Not ProcessEntities()
std::uint32_t get_item_count();   // Not GetItemCount(), not dwGetItemCount()
void draw();                 // Not Draw()
void update(std::uint32_t time);  // Not Update()
```

### Member Variables

**`m_` prefix + `snake_case`**. No type encoding.

```cpp
class player
{
	int m_position_x;                // Not m_iPositionX
	bool m_is_visible;               // Not m_bIsVisible
	std::uint32_t m_last_time;            // Not m_dwLastTime
	std::unique_ptr<item> m_weapon;  // Not m_pWeapon
	std::string m_guild_name;        // Not m_guildName (camelCase)
};
```

### Struct Data Members (Non-Class)

Plain data structs (no private state; trivial accessors are fine) use **`snake_case`** without `m_` prefix:

```cpp
struct weather_particle
{
	std::int16_t x = 0;      // Not sX
	std::int16_t y = 0;      // Not sY
	std::int16_t base_x = 0; // Not sBX
	std::int8_t step = 0;    // Not cStep
};

struct sprite_frame
{
	std::uint16_t x = 0;
	std::uint16_t y = 0;
	std::uint16_t width = 0;
	std::uint16_t height = 0;
	std::int16_t pivot_x = 0;     // Not pvx
	std::int16_t pivot_y = 0;
};
```

### Parameters & Local Variables

**`snake_case`**. No Hungarian prefixes.

```cpp
void apply_damage(int target_id, int damage_amount, bool is_critical)
{
	int final_damage = damage_amount * multiplier;
	bool target_alive = true;
}

void enable_dialog(int box_id, int type, int value1, int value2, std::string_view text)
{
	// Not (int iBoxID, int cType, int sV1, int sV2, char* pString)
}
```

**Initialized, no unused** (user rule, 2026-09-28): "Any variable declared needs to be set to the
default or our default value. That way there is no uninitialized garbage values. Standard C++
practice." Every local, member and struct field is initialized where it is declared (`= 0`,
`= nullptr`, `{}`, or the named default), and a variable nothing reads is deleted.

**Names must be self-documenting.** Expand abbreviations: `mouse_x` not `ms_x`, `direction` not `dir`, `current_time` not `time`. A reader should understand what a variable holds from its name alone, without needing type prefixes or surrounding context.

### Constants

**`constexpr`** preferred. **`snake_case`** name within appropriate scope. No `k` prefix, no `SCREAMING_CASE` (that is reserved for macros, which new code should not need).

```cpp
// Class-scoped
class player
{
	static constexpr int max_inventory_slots = 50;
	static constexpr int max_bank_slots = 1000;
};

// Namespace-scoped
namespace hb::shared::limits
{
	constexpr int max_players = 2000;
	constexpr int view_range_x = 25;
	constexpr int view_range_y = 17;
}
```

**Where a constant lives** (user rule, 2026-09-28): "I noticed you use a lot of constexpr variables,
which is fine - however they are scattered and not organized in the code base. They should be scoped
to the header file if possible as private const variables if only for that class and won't be used
elsewhere. If they would be used elsewhere, they should be at the top in the header file they should be
in, a shared header if necessary." So:

- used by one function only -> a `constexpr` inside that function, at its top (user ruling, 2026-09-30:
  "shouldn't the constants live inside the function?");
- used by one class only -> a `private` `static constexpr` member in that class's declaration, in its
  header;
- used beyond one class -> at the TOP of the header that owns the concept, inside its namespace; a
  shared header when several areas need it;
- never scattered through a `.cpp` or declared mid-file next to first use.

Two exceptions (user rulings, 2026-10-06, HB-0243), each marked by a one-line reason comment:

- **A table-only `.cpp`** (today `settings_catalog.cpp`) may keep its entry tables and their row
  vocabulary at file scope: the file IS the table, and moving it into one function or into the header is
  worse.
- **A type may stay private to its `.cpp`** when moving it to the header would drag heavy or platform
  headers (`<mutex>`, `<fstream>`, Win32) into widely included files: a pimpl, a parser's token, the
  logger and timer internals.

**No magic numbers** (user rule, restated 2026-09-28): "No magic numbers or values. If it goes into the
client or server, it has a reason, the variable should state that reason." The name says why the value
is what it is (`npc_interaction_range_tiles`, not `six` or `range`); that covers strings and other
values, not only numbers.

Never `#define` for constants. Every constant ported from a `DEF_` macro or a bare literal in `working/reference/original/` gets a named `constexpr` (the no-magic-numbers rule in `.claude/design/decisions.md`).

### Enums

**Namespace-wrapped unscoped enum** with explicit underlying type and **`snake_case`** values when implicit conversion to int is wanted (e.g. values that flow into packets or indexing):

```cpp
namespace attack_type
{
	enum type : int
	{
		normal = 1,
		strong = 20,
		super_attack = 30,
		critical = 40,
	};
}

int attack = attack_type::normal;   // auto-converts, works in switch
```

For enums that should **not** implicitly convert (type safety matters more), use `enum class`:

```cpp
enum class screen_type : std::uint8_t
{
	splash,
	main_menu,
	login,
	on_game,
};
// Requires static_cast for conversion — intentional.
```

### Namespaces

**`snake_case`**, structured as `hb::<scope>::<name>`:

```cpp
namespace hb::shared::net      { }  // Shared networking
namespace hb::shared::limits   { }  // Shared game limits
namespace hb::client::combat   { }  // Client combat system
namespace hb::client::ui       { }  // Client UI
namespace hb::server::entity   { }  // Server entity management
namespace hb::tools          { }  // Offline tooling under src/tools/ (load_probe, map_timing, ...)
```

Scopes:
- `hb::shared::` — code used by both client and server (lives in `shared/`)
- `hb::client::` — client-only code
- `hb::server::` — server-only code (game server and login server)
- `hb::tools::` — offline tooling under `src/tools/`

### Files

**`snake_case`**, always lowercase (the repo-wide lowercase rule), with system prefixes for categorized files:

```
screen_login.cpp              // Screen implementations
dialog_box_inventory.cpp      // Dialog implementations
network_messages_combat.cpp   // Network handler categories
```

Standalone systems use plain `snake_case`:

```
weather_manager.cpp
combat_system.cpp
audio_manager.cpp
pakformat.cpp
```

### Identity names (user rules, 2026-11-08: HB-0898, HB-0899)

- `id` - a table's own row primary key (`row_id` in code where the row is an item instance).
- `uiid` - the 32-bit item identity carried across tables (`item_uiid`).
- `ucid` - the creature / NPC identity: `spawned_creatures.ucid`, the entity id and wire `npc_ucid`, starting at
  `creature_ucid_base`.
- `guid` - only a true 128-bit GUID (machine profile, cache file names, `ProjectGuid`).

### Globals

Minimize globals. When unavoidable, prefix with `g_`. New code should use dependency injection or singleton access patterns instead.

---
