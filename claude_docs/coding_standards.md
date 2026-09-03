# helbreath remake â€” coding standards

**Convention: `snake_case` throughout**, matching the C++ standard library. All identifiers â€” types, functions, variables, constants, enum values â€” use `snake_case`. The only exceptions are template parameters (`T`, `U`), macros (`SCREAMING_CASE`), and wire-protocol structs (Â§11).

These standards apply to **all code in this repository**. This is a ground-up remake: there is no legacy code to grandfather in. The 1999 source under `reference/original/` is read-only reference material â€” it is never edited, restyled, or compiled, so no rule here applies to it. When porting logic *out* of `reference/original/`, the ported code is new code and follows these standards fully (Hungarian prefixes dropped, `DEF_` macros become named `constexpr`, magic numbers get names).

Companion docs: `design/decisions.md` (architecture/design decisions â€” naming rules here implement its lowercase-filenames and no-magic-numbers rules).

---

## 1. Encoding, Indentation & Whitespace

- **ASCII only** in all source files â€” code, comments, and string literals. No unicode
  characters, ever (em dashes, curly quotes, accented letters, emoji). Console/log output is
  therefore ASCII by construction; user-facing text is data in `data/lang.json` (an entry inside
  `stage/client/data/general.hba` - see `claude_docs/assets.md`), not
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

**Allman style** for all bodies â€” classes, functions, namespaces, control flow:

```cpp
class weather_manager
{
	void set_weather(bool start, char effect_type);
};

void weather_manager::set_weather(bool start, char effect_type)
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

void resolve_attack()
{
	// ...
}

} // namespace hb::client::combat
```

Single-statement bodies **may** omit braces only if both the condition and body fit on one line:

```cpp
if (ptr == nullptr) return false;
```

Multi-line conditions or bodies always use braces.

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

When porting from `reference/original/`, the legacy `C`-prefixed / Hungarian names are renamed at the port boundary: `CSprite` becomes `sprite`, `DXC_ddraw` functionality lands in `hb::client::render`.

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
uint32_t get_item_count();   // Not GetItemCount(), not dwGetItemCount()
void draw();                 // Not Draw()
void update(uint32_t time);  // Not Update()
```

### Member Variables

**`m_` prefix + `snake_case`**. No type encoding.

```cpp
class player
{
	int m_position_x;                // Not m_iPositionX
	bool m_is_visible;               // Not m_bIsVisible
	uint32_t m_last_time;            // Not m_dwLastTime
	std::unique_ptr<item> m_weapon;  // Not m_pWeapon
	std::string m_guild_name;        // Not m_guildName (camelCase)
};
```

### Struct Data Members (Non-Class)

Plain data structs (no private state; trivial accessors are fine) use **`snake_case`** without `m_` prefix:

```cpp
struct weather_particle
{
	short x = 0;             // Not sX
	short y = 0;             // Not sY
	short base_x = 0;        // Not sBX
	char step = 0;           // Not cStep
};

struct sprite_frame
{
	uint16_t x = 0;
	uint16_t y = 0;
	uint16_t width = 0;
	uint16_t height = 0;
	int16_t pivot_x = 0;     // Not pvx
	int16_t pivot_y = 0;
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

void enable_dialog(int box_id, int type, int value1, int value2, char* text)
{
	// Not (int iBoxID, int cType, int sV1, int sV2, char* pString)
}
```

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

Never `#define` for constants. Every constant ported from a `DEF_` macro or a bare literal in `reference/original/` gets a named `constexpr` (the no-magic-numbers rule in `design/decisions.md`).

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
enum class screen_type : uint8_t
{
	splash,
	main_menu,
	login,
	on_game,
};
// Requires static_cast for conversion â€” intentional.
```

### Namespaces

**`snake_case`**, structured as `hb::<scope>::<name>`:

```cpp
namespace hb::shared::net      { }  // Shared networking
namespace hb::shared::limits   { }  // Shared game limits
namespace hb::client::combat   { }  // Client combat system
namespace hb::client::ui       { }  // Client UI
namespace hb::server::entity   { }  // Server entity management
namespace hb::tools::pak       { }  // Tooling (asset pipeline, paktool, gamedriver)
```

Scopes:
- `hb::shared::` â€” code used by both client and server (lives in `shared/`)
- `hb::client::` â€” client-only code
- `hb::server::` â€” server-only code (game server and login server)
- `hb::tools::` â€” offline tooling under `tools/`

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

### Globals

Minimize globals. When unavoidable, prefix with `g_`. New code should use dependency injection or singleton access patterns instead.

---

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

## 11. Wire Protocol / Network Structs

Network-serialized structs are an **intentional exception** to member naming rules. They use Hungarian notation without `m_` prefix to mirror the original 1999 binary protocol layout â€” this is load-bearing for the wire-compatibility mandate (`design/decisions.md`): a struct that *is* a packet should read like the packet documentation in `reference/analysis/networking-protocol.md`.

```cpp
#pragma pack(push, 1)
struct player_appearance
{
	int16_t iBodyType;
	int16_t iWeaponType;
	int16_t iShieldType;
	bool bFrozen;
	// ... matches wire format byte-for-byte
};
#pragma pack(pop)
```

This convention is **only** for packed protocol structures. All other structs follow standard naming.

---

## 12. Data File Conventions

- JSON keys in files we author (manifests, `lang.json`, game data tables) use `snake_case`,
  matching the code that reads them.
- All file and directory names lowercase (repo-wide rule; see `design/decisions.md`).

---

## 13. Logging

The shared logger `hb::log` (`src/shared/util/log.h`) is the **only sanctioned output
channel** â€” and deliberately the first piece of code shared between client and server.

- **Log everything worth logging.** All warnings and all errors MUST be logged.
- Call style mirrors `std::format`, no formatting at the call site:

```cpp
log::debug("frame time {}ms", frame_ms);
log::info("loaded {} sprites from {}", count, pak_name);
log::warning("invalid --agent-bridge-port value: {}", value);
log::error("connection lost: {}", reason);
```

- Output goes to **both** sinks: the console when one is present (short `HH:MM:SS.mmm`
  timestamp, color-coded level tag) and `<application>.log` in the working directory
  (full `YYYY-MM-DD HH:MM:SS.mmm` timestamps, truncated each run, flushed per line).
- **Crashes always produce `runtime_error.log` in the working directory.** Every entry
  point follows the pattern: `log::initialize("<app>")` as the first line of `main()`,
  body in `try`, `catch` calls `log::report_crash(error.what())`. `initialize` also
  installs a `std::terminate` handler that captures crashes which never reach that catch.
- Direct `std::cout` / `printf` is **highly unadvisable**; permitted only when genuinely
  necessary. Sanctioned exception: a CLI tool's *primary data output* (e.g. paktool's
  results on stdout, which exist to be piped) â€” its diagnostics still go through `log`.
- No per-frame logging in hot paths (game loop, rendering) outside `log::debug`.

---

## 14. Reuse & the UI Kit

Do not re-implement what the codebase already provides. Before writing UI draw code, reach
for the shared helpers; a copy-pasted draw loop is a defect to be collapsed, not a style
choice. This section codifies the `/simplify` consolidation pass, which removed roughly eight
duplicated button-draw loops, six per-screen font loads, five copies of the title-plate math,
and several screen-local color sets. Reusing the kit is now the standard, not an option.

### Shared draw helpers (`content_box.h`)

- **Kit buttons** -> `draw_kit_button(target, buttons_sprite, label_font, area, label, base_frame, hovered, pressed)`.
  It owns the normal/hover/pressed frame selection (`base_frame` + 0/1/2) and the centered,
  shadowed label. Never re-write the "pick the frame by state, draw it, then center the label"
  loop in a screen.
- **Title on a content-box plate** -> `draw_content_box_title(...)` centers a title on a
  dialog header's label plate; `draw_standalone_title_plate(...)` draws a floating plate above
  a headerless panel. Do not hand-roll the label-rect + `measure_text` + centering math.

### Shared resources

- **Colors live in `ui_colors.h`** - `button_label`, `button_label_shadow`, `title_on_label`,
  `dialog_good`, `dialog_bad`, the panel inks, and so on. Reference them; never redeclare a
  color literal inside a screen `.cpp`. A new shared shade goes in `ui_colors.h`, once.
- **Fonts come from `screen_context`** - `font_regular`, `font_bold`, `font_title`, `font_damage`,
  `font_label`, `font_icon` (and the `dialog_font_*` set at dialog density). They are pinned
  `font_cache` entries, baked once per process and rebaked in place on rescale. Never load a
  per-screen font (no screen-local `m_label_font` and its rescale plumbing). A size no pinned
  binding covers is asked for through `ctx.fonts` (the cache), never resampled from a near one.
- **Panel and dialog titles use `font_title`** (avqest), not the body face - `draw_content_box_title`
  and `draw_standalone_title_plate` take it explicitly, and `draw_content_box_header1_title`
  resolves it itself from the cache.

### Measure once, draw many

Static layout - text metrics, auto-sized panels, button rectangles that never change for a
screen's lifetime - is computed in the constructor and cached. `render()` only draws; it does
not re-measure every frame. (`exit_screen` is the reference: it measures its farewell block
and panel once in the constructor.)

### When a helper is missing

The signal is the fourth screen that needs the same draw. At that point add a shared helper
next to the content-box / UI-kit helpers rather than copying the third one again.

### Resizing art is done ON THE ASSET, not in code

To make a sprite / panel / widget bigger or smaller, **the frames themselves must become the new
size**, so the draw code - which derives all geometry from the frame sizes - follows automatically.

> **The baker this rule was written for no longer exists.** `assetc` and its successor `assetpack` are
> both retired to `reference/historical/projects/`, and the HBA Workbench has no resize tool (its
> `replace_frame` is size-locked). There is currently **no supported way to re-bake art at a new
> size** - if a task needs one, ask the user rather than inventing a path. See `claude_docs/assets.md`
> §4. The prohibition below still stands regardless.

Do **not** add render-time draw scaling (a `draw_scaled` pass, a
`chrome_scale` factor, new `*_scaled` sprite methods) to resize art. The only thing code may adjust
after a re-bake is an absolute-pixel layout offset that needs to re-seat the resized art - that is
positioning, not scaling. Reach for in-code scaling ONLY when explicitly asked for it. (Binding
user rule.)

### Slicing art is baked too - no client-side slicing

9-slice / 3-slice widget art (panels, tabs, scrollbars) is baked as **individual slice frames
(rectangles) in the pak**, exactly like the content-box slices live under the ui_kit sprite. Slice
art is authored **9-patch style**: 1px **fully-transparent guide rows/columns** mark the slice
boundaries. The recipe declares `"slice": "horizontal" | "vertical" | "grid"` and assetc reads the
guides - dropping the guide lines and emitting one frame per opaque span (left..right / top..bottom /
row-major). A fill piece therefore never carries the empty guide pixels, which would otherwise tile as
gaps. Do NOT hand-author fixed-inset crop rectangles for slice art; let the guides drive it. The
widget then COMPOSITES the baked slices at draw time: blit the corner frames
(position only) and **TILE the fill pieces** (the 3-slice middle, the 9-slice edges + center) with
`draw_tiled` - tiling repeats the texture at native scale; **never stretch the fills** (it loses
texture quality), the way `draw_content_box` already tiles its header parchment. Do **not** slice an
image in client code (no runtime sub-rect extraction, no `draw_region`). The slices live in the pak
under their sprite as rectangles; the code only positions, blits, and tiles whole frames. (Binding
user rule.)

### A derived bake MUST report its cost (binding user rule, 2026-07-28)

Any pass that DERIVES data from sprite art at runtime - a light mask, a shadow band, a normal or depth
map, an atlas built from frames - has to **measure and report what it cost**, per asset and in total, at
`log::info`:

- **input megapixels** (the source area actually scanned or blurred),
- **wall time**,
- **output bytes** (texture and any retained CPU buffer).

Three reasons, and the third is the one that bites:

1. **Caching is then a decision, not a guess.** Whether a bake is worth persisting to disk depends
   entirely on what it costs; without the number the argument is vibes. The light-mask bake measured
   ~60 ms/Mpx release and ~300 ms/Mpx debug, which is what let the caching question be settled by
   arithmetic rather than opinion.
2. **Where the cost lands matters as much as its size.** The same 220 ms is nothing once per process at a
   loading screen and painful on every world entry. The number has to be attributable to a phase.
3. **Bake cost regresses silently.** Nothing fails, nothing warns - a widened blur or a lowered threshold
   just makes loading slower, and it is attributed to "the game got bigger" months later. A logged
   per-asset cost makes the regression visible in the run that caused it.

The existing counter-example is `shadow_caster::build`, which bakes a shadow band per (sheet, frame) from
sprite alpha and memoizes it, reporting nothing. New bakes should not copy that; it predates the rule.

Do NOT make this a debug-only measurement. It is `log::info` in every build, because the interesting
number is the one on a player's machine, not a developer's.

## 15. Window-resolution UI layout

The in-game UI is laid out against the WINDOW, not the fixed 640x480 view. The renderer exposes
`ui_width()`: the UI logical view is always `m_logical_height` (480) tall and `ui_width()` wide - either
the screen-aspect width (it FILLS the window, anchored to its edges) or the classic 640 (a centred 4:3
band). A screen chooses via `screen::fills_ui()` - the in-game screen returns true; menus, the
front-end, and loading keep the default false - and the screen manager applies it each frame through
`renderer::set_ui_fill`. Borderless-letterbox always stays 640, so letterbox and widescreen give
identical real estate (no PVP edge), matching the world's stretch-vs-letterbox choice.

### Position against ui_width(), never a hardcoded 640

Screen-anchored UI derives its HORIZONTAL placement from `target.ui_width()` - a centre is
`ui_width() / 2`, a right/corner anchor is `ui_width() - margin`. The vertical stays 480 (the UI is
always full-height). A literal `640` / `view_width` used as an anchor is a defect: it lands
left-of-centre once the window fills. At 4:3 `ui_width() == 640`, so the new paths are mathematically
identical to the old - **4:3 is the regression baseline** whenever you touch a UI coordinate.

### Full-window overlays draw in OUTPUT space

Anything that must cover or track the WHOLE window - screen fades, the modal / page dim veils, the mouse
cursor, the front-end cover backdrops, a corner version stamp - draws in output space via
`begin_overlay()` / `end_overlay()` (for a sprite/text pass) or `fill_output()` (a solid fill). NEVER
use `fill_rect({0, 0, 640, 480})` for a full-screen overlay: it only covers the centred 4:3 region and
the scene leaks through at the widescreen sides. (This was the most repeated widescreen regression.)

### World-anchored UI overlays scale x by ui_width / 640

A UI-layer overlay placed over a world entity - a nameplate, a floating damage number - computes its
screen x from the camera (`to_screen_x(world) / zoom`, a 640-logical x) but is drawn in the UI present,
which now fills the window. Scale that x by `ui_width() / view_width` so it stays over the entity;
otherwise it drifts left in widescreen. The vertical (480) needs no adjustment. (Entity SPRITES are not
affected - they draw inside the world layer, which fills the output on its own.)

### Scale sliders are literal multipliers; 100% = native

The action-bar / interface / cursor scales are runtime multipliers where 100% applies NO scaling (the
art at its native baked size), 50% is half, 200% double. To change a DEFAULT size, re-bake the art at
the new size (the resize-on-asset rule, section 14) - never hide a base factor behind the slider.

### Front-end backdrops

Front-end backgrounds are 16:9 art drawn as a centre-cropped "cover" fit (`sprite::draw_screen_cover`):
one image fills the window (whole at 16:9, central 4:3 region at 4:3). Overlays locked to the scene
(lantern glows, ground fog, dust) map source-image pixels to output through `cover_fit` (`cover_fit.h`),
so they track the image as the visible crop changes with resolution.

---

## Quick Reference

| Element | Convention | Example |
|---------|-----------|---------|
| Encoding | ASCII only | no unicode in code/comments/literals |
| Indentation | Tabs | `\t` |
| Braces | Allman | `{\n\t...\n}` |
| Classes/Structs | `snake_case` | `weather_manager` |
| Interfaces | `snake_case` (no prefix) | `renderer`, `game_screen` |
| Methods | `snake_case` | `get_map_index()` |
| Members | `m_` + `snake_case` | `m_position_x` |
| Struct data | `snake_case` (no `m_`) | `x`, `color`, `step` |
| Params/Locals | `snake_case` | `target_id` |
| Constants | `constexpr snake_case` | `constexpr int max_slots = 50;` |
| Enums | Namespace + `snake_case` | `attack_type::normal` |
| Enum (type-safe) | `enum class snake_case` | `screen_type::login` |
| Namespaces | `hb::<scope>::snake_case` | `hb::client::combat` |
| Files | lowercase `snake_case` | `screen_login.cpp` |
| Header guards | `#pragma once` | universal |
| Comments | `//` only | no `/* */` |
| Null | `nullptr` | never `NULL` or `0` |
| Ownership | `std::unique_ptr` | `std::make_unique<T>()` |
| Non-owning | Reference or raw ptr | `entity&` or `entity*` |
| Errors (fatal) | Exceptions | `throw std::runtime_error(...)` |
| Errors (recoverable) | `bool` return | `bool load_map(...)` |
| Output | `hb::log` only | `log::info("x {}", y)` - never raw `std::cout` (CLI data output excepted) |
| Crashes | `runtime_error.log` | `log::initialize` first in `main`, `report_crash` in catch |
| JSON keys | `snake_case` | `"pivot_x": 3` |
| UI draw | shared kit helpers | `draw_kit_button`, colors from `ui_colors.h`, fonts from `screen_context` |
| Reuse | no copy-paste boilerplate | 4th copy of a draw -> extract a shared helper (Â§14) |
