# headers, ownership, errors, comments, modern C++, control flow, class design (sections 4-10)

*Kept whole (assessed 2026-10-20, HB-0705): the rules are read together while writing code and cross-reference each other (ownership drives errors, errors drive control flow), so splitting would fragment a cohesive topic. Contents: 4 Header Files, 5 Memory Management & Ownership, 6 Error Handling, 7 Comments, 8 Modern C++ Usage, 9 Control Flow, 10 Class Design.*

_Split out of `.claude/docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `.claude/docs/coding_standards.md`._

## 4. Header Files

- **`#pragma once`** — universal, no exceptions.
- **No `using namespace` in headers** — ever. This pollutes all includers. **In a `.cpp`, slim to
  none** (user rule, 2026-09-28): "using namespaces should be slim to none. Occasionally they are ok to
  use, but only in CPP files and ideally only inside the function that uses them." Qualify names, or
  put the `using` inside the one function that needs it - not at file scope.
- **Include order** (separated by blank lines):
  1. Own header (`#include "pakformat.h"`)
  2. Project headers (`#include "player.h"`)
  3. Shared-library headers (`#include "shared/net/protocol.h"`)
  4. Third-party headers (`#include <SDL3/SDL.h>`, `#include <nlohmann/json.hpp>`)
  5. Standard library (`#include <vector>`)
  6. Platform headers (`#include <windows.h>`)

```cpp
#pragma once

#include "combat_system.h"

#include "player.h"
#include "weapon_config.h"

#include "shared/game/item_enums.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <vector>
```

(Third-party library headers keep their upstream casing — `<SDL3/SDL.h>` is correct.)

**Includes at the top** (user rule, 2026-09-28): "All includes should be at the top pragma's come
first." `#pragma once` is the first line of a header; every `#include` follows it in one block before
any declaration or code, in the order above. No include appears mid-file, in a `.cpp` or a header.

**Types and state in headers** (user rule, 2026-09-28): "Structs and general class variables need to
live in the header file. There are exceptions, but largely it needs to be scoped to the header file in
a namespace and class." A struct, and a class's member state, is declared in the header, inside the
project namespace and (where it belongs to one) its class - not defined privately in a `.cpp`. An
exception is argued at the site, briefly.

**Aggregate headers** (user rule, 2026-09-28): "When we have multiple or similar derived class header
includes or object helpers, we should create a parent header file which holds all of those potentially
used derived class header. This reduces the amount of single header usage where not needed." A family
of derived classes or helper objects (every dialog, every screen, every service) gets one parent
header that includes the whole family, and consumers include that one header rather than a run of
single ones.

**Header layout by use** (user rule, 2026-09-28): "In header files the rule should be to group
functions together by uses, an empty line to denote a different use unless it's a generic use-case
then that is fine. Categorizing them using a comment is fine as well, just keep it short and simple
Variables should follow suit." Within each access section (sect. 10), methods that serve one purpose
sit together, one blank line between groups; an optional one-line comment may name a group. Members
are grouped the same way.

---

## 5. Memory Management & Ownership

### Ownership: `std::unique_ptr` only

```cpp
class entity_manager
{
	std::array<std::unique_ptr<entity>, max_entities> m_entities{};

	// Factory method transfers ownership
	std::unique_ptr<entity> create_entity(int type_id);
};
```

### Non-owning access: References preferred, raw pointers when necessary

Use **references** (`&`) when the target is guaranteed to exist:

```cpp
void apply_damage(entity& target, int amount);     // target always valid
void render(const renderer& renderer);             // renderer always valid
```

Use **raw pointers** only for optional/nullable non-owning references or storage in fixed-size arrays:

```cpp
entity* find_entity(int id);                   // May return nullptr
std::array<entity*, max_clients> m_client_list{};  // Non-owning, nullable slots

void process_entity(entity* entity)
{
	if (entity == nullptr)
		return;
	// ...
}
```

### Rules

- **Never** use `new` / `delete`. Use `std::make_unique`.
- **Never** use `std::shared_ptr` unless there is a proven shared-ownership requirement (there almost never is).
- Raw pointers **never** own memory. If you hold a raw pointer, someone else owns the object.
- Prefer references over pointers in function parameters when null is not a valid input.
- Use `nullptr`, never `NULL` or `0` for null pointers.
- C-API handles (SDL3 `SDL_Window*` etc.) are non-owning raw pointers paired with explicit destroy calls or RAII wrappers; wrap them once the usage stops being trivial.

---

## 6. Error Handling

### Critical failures: Exceptions

Use exceptions for conditions that indicate programmer error, corrupted state, or unrecoverable system failures:

```cpp
if (!renderer.initialize())
	throw std::runtime_error("Failed to initialize renderer");

if (map_file.empty())
	throw std::invalid_argument("Map file path cannot be empty");
```

### Recoverable errors: Bool returns

Use `bool` return values for operations that can legitimately fail at runtime:

```cpp
bool load_map(const std::string& path);      // File might not exist
bool send_packet(const packet& packet);      // Network might be down
bool equip_item(int slot_id);                // Item might not be equippable
```

### Prohibited

- **No `goto`** — ever. Use RAII, early returns, or scope guards for cleanup.
- **No error codes as integers** — use `bool` or exceptions only.

---

## 7. Comments

**Short comments** (user rule, 2026-09-28): "Comments need to be short and sweet and concise. Large
comments do not belong in the code. If the code is not readable and telling the story, it's not good
code." A comment is a line or two. Rationale, history and measurements belong in the design docs and
the changelog, not in the source; if code needs a paragraph to be understood, rewrite the code.

- Use `//` exclusively. No `/* */` block comments.
- Comment the **why**, not the **what**. The code explains what it does.
- Section dividers for logical groupings within large files:

```cpp
//=============================================================================
// Combat Resolution
//=============================================================================

//-----------------------------------------------------------------------------
// Private helpers
//-----------------------------------------------------------------------------
```

- Do not add comments to self-explanatory code.
- Do not add doc comments or comment headers to methods unless the behavior is non-obvious.
- When ported logic preserves an original quirk on purpose, reference the quirks ledger
  (`working/reference/analysis/bugs-and-quirks.md`) at the site — that is a "why" comment.

---

## 8. Modern C++ Usage

### Use

- `constexpr` over `#define` for constants
- `std::unique_ptr` for ownership
- `static_cast<>` over C-style casts
- Range-based `for` when iterating full containers
- `std::format` for all string formatting (no sprintf/itoa)
- `std::string_view` for non-owning string parameters
- `auto` for iterator types, `make_unique` results, and complex template return types
- `= default` / `= delete` for special member functions
- `override` on all virtual method overrides (no redundant `virtual` keyword)
- **`std::string` / `std::string_view` for text** (user rule, restated 2026-09-28): "raw char* or char
  arrays are not desired." **No C-style strings** anywhere ("Simple") - no `char*`, `const char*` or
  `char[N]` holding text, no `strcpy`/`strlen`/`sprintf`. A C API that demands one gets `.c_str()` /
  `.data()` at the call, nothing more.
- **Standard containers, never raw arrays** (user rule, 2026-09-28): "Using std::array or a vector or
  map is desired. raw `[]` arrays are not." `std::array` for fixed size (it is layout-identical, so it
  serves packed wire structs too), `std::vector` / `std::unordered_map` / `std::map` otherwise.
- **Fixed-width integers** (user rule, 2026-09-28): "the <cstdint> family: std::uint8_t,
  std::uint16_t, std::uint32_t, std::int8_t, std::int16_t, std::int32_t (and the 64-bit ones), no
  project alias. Replaces int/short/char/long where a size is meant. IF we are in Windows scope, using
  their type replacements such as DWORD, WORD, BYTE are fine, but only in the scope of the Windows
  OS." Always `std::`-qualified; `short`, `long` and `char`-as-number go; `DWORD`/`WORD`/`BYTE` only
  in code that talks to the Windows API.
- **One function, not duplicated lambdas** (user rule, 2026-09-28): "If we have lambda functions we
  need to make sure we aren't duplicating the lambda's to other scopes, when we could create a single
  function to use in both places. Avoids drift. Cleaner code." The second copy of a lambda becomes a
  named function.
- **Accepted exceptions to the type rules** (found in the 2026-09-28 analysis): a `const char*` or
  byte pointer only at the boundary of a C API that demands one (SDL and sockets; sqlite was a third until P6 of the
  MySQL plan removed it, 2026-09-30);
  `static_cast<unsigned char>(c)` before a `<cctype>` function, which the C library requires;
  `DWORD`/`WORD`/`BYTE` in Win32 code; third-party interop structs such as `stb_config.h`'s.

### Avoid

- **`#pragma comment(lib, ...)` and any MSVC-only pragma** — link dependencies belong in
  build files (vcxproj `<AdditionalDependencies>`), never in source; GCC/Clang ignore the
  pragma silently. `#pragma once` is the sanctioned exception (universally supported).
- `auto` for primitive types or when the type isn't obvious from context
- `std::shared_ptr` (use `std::unique_ptr` + raw non-owning pointers)
- Multiple inheritance (single inheritance + interfaces is fine)
- Exceptions in hot paths (game loop, rendering, per-frame logic)
- Templates for the sake of templates — use only when they eliminate real duplication
- **Anonymous namespaces** (user rule, 2026-09-28): "If we are using these, it just looks like lazy
  code. This should be used VERY sparingly." File-local helpers usually belong to a class (a private
  method) and file-local constants to a header (sect. 3); an anonymous namespace needs a reason.
- **Anonymous C-style structs** (user rule, 2026-09-28): "Modern C++ is desired." No `typedef struct
  { } name;` and no unnamed struct members; every struct is a named type.

### `override` Convention

```cpp
class sdl_renderer : public renderer
{
	bool initialize(int width, int height) override;  // Correct
	void shutdown() override;                          // Correct
	~sdl_renderer() override = default;                // Correct

	// WRONG: virtual bool initialize(...) override;   // Redundant virtual
};
```

---

## 9. Control Flow

- Prefer early returns to reduce nesting:

```cpp
// Good
bool process_entity(entity* entity)
{
	if (entity == nullptr)
		return false;

	if (!entity->is_alive())
		return false;

	// Main logic at low nesting level
	entity->update();
	return true;
}
```

- `switch` statements must have a `default` case (even if just a `break`).
- **No large switches** (user rule, 2026-09-28): "if we must do large switches, we should do minimum
  case content, deferring to a properly named function. Enums should be used instead of raw values."
  A case is a call to a named function (and its `break`/`return`), and it switches on an enum, never
  on a raw number.
- Avoid deeply nested conditionals. Extract helper methods when nesting exceeds 3 levels.

---

## 10. Class Design

### Declaration Order

```cpp
class my_system
{
public:
	// Constructors, destructor
	// Public interface methods

protected:
	// Protected interface (for subclasses)

private:
	// Private methods
	// Private data members (always last)
};
```

Within each section, group by use (sect. 4, header layout by use).

### No pass-through functions

User rule, 2026-09-28: "There are exceptions to this, but avoid these as much as we can, C++ is a bit
weird about read only variables, so some pass through functions are fine. However a function that
passes another function is frowned upon without clear reason." A function whose whole body forwards to
another function goes; the caller calls the real one. Read-only accessors (a `const` getter over a
member) are the accepted exception.

### Singletons

Use the Meyers singleton pattern:

```cpp
class audio_manager
{
public:
	static audio_manager& get()
	{
		static audio_manager instance;
		return instance;
	}

	audio_manager(const audio_manager&) = delete;
	audio_manager& operator=(const audio_manager&) = delete;

private:
	audio_manager() = default;
};
```

### Virtual Destructors

All base classes with virtual methods **must** have a virtual destructor:

```cpp
class renderer
{
public:
	virtual ~renderer() = default;
	virtual bool initialize() = 0;
};
```

---
