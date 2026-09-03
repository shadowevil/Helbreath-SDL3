# headers, ownership, errors, comments, modern C++, control flow, class design (sections 4-10)

_Split out of `claude_docs/coding_standards.md` to keep lookups cheap. Section numbers are UNCHANGED, so an existing citation like "coding_standards.md sect. 14" still resolves - here. Index + quick reference: `claude_docs/coding_standards.md`._

## 4. Header Files

- **`#pragma once`** â€” universal, no exceptions.
- **No `using namespace` in headers** â€” ever. This pollutes all includers.
- **Include order** (separated by blank lines):
  1. Own header (`#include "pakformat.h"`)
  2. Project headers (`#include "player.h"`)
  3. Shared-library headers (`#include "shared/net/messages.h"`)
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

(Third-party library headers keep their upstream casing â€” `<SDL3/SDL.h>` is correct.)

---

## 5. Memory Management & Ownership

### Ownership: `std::unique_ptr` only

```cpp
class entity_manager
{
	std::unique_ptr<entity> m_entities[max_entities];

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
entity* m_client_list[max_clients] = {};       // Non-owning, nullable slots

void process_entity(entity* entity)
{
	if (entity == nullptr) return;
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

- **No `goto`** â€” ever. Use RAII, early returns, or scope guards for cleanup.
- **No error codes as integers** â€” use `bool` or exceptions only.

---

## 7. Comments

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
  (`reference/analysis/bugs-and-quirks.md`) at the site â€” that is a "why" comment.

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

### Avoid

- **`#pragma comment(lib, ...)` and any MSVC-only pragma** â€” link dependencies belong in
  build files (vcxproj `<AdditionalDependencies>`), never in source; GCC/Clang ignore the
  pragma silently. `#pragma once` is the sanctioned exception (universally supported).
- `auto` for primitive types or when the type isn't obvious from context
- `std::shared_ptr` (use `std::unique_ptr` + raw non-owning pointers)
- Multiple inheritance (single inheritance + interfaces is fine)
- Exceptions in hot paths (game loop, rendering, per-frame logic)
- Templates for the sake of templates â€” use only when they eliminate real duplication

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
	if (entity == nullptr) return false;
	if (!entity->is_alive()) return false;

	// Main logic at low nesting level
	entity->update();
	return true;
}
```

- `switch` statements must have a `default` case (even if just a `break`).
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
