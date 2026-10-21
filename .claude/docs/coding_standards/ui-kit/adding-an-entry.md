# adding a kit entry: when, where and how

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before adding a control, widget, helper or layout to the UI kit, before extending an existing one, and before writing the doc that goes with it._

**What it is.** The procedure for putting a new piece into the kit: decide whether it belongs there, extend before
you add, put the files in the right place and filter, follow the kit's conventions, and document it in the same
change.

## 1. Decide: one-off, generic, or an extension

User rulings, 2026-10-16 (binding):

- A one-off surface may be bespoke.
- Generic pieces (a button, a field, a list, a dialog design or layout) go into the kit from their first use.
- Extend a control, never fork it: no `button_round` or `button_yellow`; a property instead, with its own render
  path where needed and the rest shared.

The decision list, top to bottom, first yes wins:

1. Does the kit already do it? Look in the [catalogue](../ui-kit.md#kit-catalogue), then grep `src/client` for the
   same draw or behaviour (a `fill_rect` + `draw_outline` well, a scrubber's position maths, a list's row
   hit-test, a lang template with one argument). Yes: use it, whether the copy is in the kit or in another
   screen; if it lives in a screen, lift it into the kit in this change. Never paste it from a sibling screen or
   pane (this replaced the old "fourth screen" threshold: the second copy is the trigger).
2. Does a kit control exist that is "almost" it (a button that needs another look, a list that needs another
   row)? Yes: **extend it with a property** (section 2). Never a sibling class or function.
3. Is it generic, i.e. will a second place use it or is it likely to (a button, field, list, popup, dialog design
   or layout)? Yes: **new kit piece from its first use**, even though one screen needs it today.
4. Is it a surface that only ever appears in one place (the action bar's map/status box)? Then draw it by hand in
   its screen. Colours still come from `ui_colors.h` and it still measures once. When a second place needs any
   part of it, that part is lifted into the kit (the second copy is the trigger).

## 2. Worked example: extend, don't fork

Need: a destructive confirm ("Delete character") wants a red button. Wrong: `kit_button_red`, a copy of `kit_button`
with another frame and ink. Right: a property on the one control (hypothetical, to show the shape):

```cpp
// content_box.h: the role gains a value; the control, its pointer core and its click stay shared
enum class kit_button_role : std::uint8_t
{
	secondary,
	primary,
	destructive, // a confirm that cannot be undone: the red label ink
};

// content_box.cpp: only the DIFFERENT part has its own path - the label ink, picked in one place
const color& label_ink_for(kit_button_role role)
{
	return role == kit_button_role::destructive ? ui_colors::button_label_destructive : ui_colors::button_label;
}
```

Then: the new ink goes into `ui_colors.h` once; the hover, pressed, disabled, release-inside activation, click and
`cancel_press()` are untouched because they were never copied; the catalogue row for `kit_button` gains the
property in its text; and `buttons.md` gets the property listed under "Properties and variants". Callers write
`kit_button m_delete{ui_widgets::button_width::m, kit_button_role::destructive};`.

If the new look needs its own geometry or art, it still lives inside the control as a branch on the property with
its own render path ("each property can have its own render path where it must").

## 3. Where the files go

- **Names**: lowercase snake_case, a `.h` and a `.cpp` pair under `src/client/`. A kit widget uses the `ui_`
  prefix (`ui_icon_button.h`, `ui_badges.h`, `ui_return_pill.h`); content-box helpers sit in `content_box.h`; a
  control that belongs with its family goes in that family's header (`ui_controls.h`, `ui_layout.h`) when it is
  small and shares its conventions, otherwise it gets its own pair. Types and functions are snake_case, members
  `m_`; the namespace is `hb::client`; `#pragma once`, then every include at the top.
- **Both project files**, same change: `client.vcxproj` gets
  `<ClCompile Include="ui_example.cpp" />` and `<ClInclude Include="ui_example.h" />`; `client.vcxproj.filters`
  gets the same two items, each with a `<Filter>`. A NEW sub-filter also needs its own `<Filter Include="...">`
  definition with a `<UniqueIdentifier>` GUID in `client.vcxproj.filters`.
- **The filter**: every project is filtered and every sub-family gets its own sub-filter; only the entry point
  stays unfiltered (rule and rationale: [project-organization](../project-organization.md), sect. 16). The kit is
  engine work: plain kit pieces sit in `engine\ui` (`ui_controls`, `ui_layout`, `content_box`, `ui_icons`);
  widgets in `engine\ui\widgets` (`ui_icon_button`, `ui_badges`, `ui_return_pill`); list-popup family in
  `engine\ui\widgets\popups`. A new piece joins the filter of its siblings. A sub-filter needs a family (two or
  more units sharing a purpose) and a reason: no single-unit sub-filter, no two sub-filters for one purpose.
- Strings the piece shows are lang.json entries, supplied by the owning dialog; the kit holds no user-facing text.

## 4. Conventions the new piece must follow

- **Activation is release-inside through `press_state`.** A pressable that runs an action fires on a left RELEASE
  inside a press that began inside, draws its pressed look while held, and uses `press_state::handle` as its pointer
  core (a selector - tab, segmented choice, list row - picks on the press). Never hand-written hover booleans.
- **Held controls get a `cancel_press()`** (pressables, thumbs, drag-selects, a move or resize) **and its owner's
  call in the same change**: the dialog forwards it in `cancel_page_press()`, and the in-game screen's chat block and
  NPC bar let go through the manager's `set_on_modal_opened`.
- **Colours from `ui_colors.h`**; a new shared shade is added there once, named for its purpose.
- **Radii and borders from the kit constants**: `ui_corner_radius_tooltip | tight | wide | round` and
  `kit_border_px` / `kit_max_border_px`; never a literal radius or a thick border.
- **Fonts from `screen_context`** (or the cache for a size none covers); titles use `font_title`.
- **Measure once, draw many**: metrics, text widths and wraps are computed in the constructor or when the content or
  width changes, cached, and `render()` only draws. (`exit_screen` is the reference: it measures its farewell block and panel once in the constructor.)
- **Formatted text goes through `rich_text`**; templates with arguments through `lang::format` / `lang::fill`.
- **Strings are lang.json ids**, never literals; server content is data, never parsed.
- **No magic numbers** (every literal a named `constexpr`), **ASCII only**, tabs, Allman braces, the true path on its
  own line, `unique_ptr` ownership, `hb::log` output.
- **Reuse the kit**: buttons from `kit_button`, titles from the content-box helpers, panes from `two_pane`, lists
  from `row_list` / `list_popup_rows`, fields from `text_box`. One convention per control kind: if the new piece must
  differ, change the convention in the kit, once, for every control. Conventions: activation (press or release),
  field look, scrollbar and popup chrome.
- **Art is baked, never resized or sliced in code**: [art-on-the-asset](art-on-the-asset.md). A popup piece obeys
  [popups](popups.md).
- Testing hooks (agent bridge widget reports) hang off `DEF_CLAUDE_TESTING` only.

## 5. The doc steps (same change as the code)

1. **Catalogue row** in [`../ui-kit.md`](../ui-kit.md) "Kit catalogue": job, piece (the type and the key
   functions), file, and a link to the entry. A kit piece with no catalogue row is a review finding; that covers a new `ui_*` file or any helper a second
   screen can call.
2. **Entry file** `ui-kit/<entry>.md` from the skeleton below, or an added section in an existing entry when the
   piece is one control with its siblings (a new button look is `buttons.md`, not a new file). Lowercase,
   hyphenated; group where pieces are one control; do not create a file of a few hundred bytes.
3. If the piece introduces a rule the user stated, record it verbatim with its date in the entry, and if the rule
   is binding for every UI writer, in the index under "Before writing UI".
4. Check relative links (an entry is one directory deeper than the index: `../ui-kit.md`, `../../assets.md`).

Copyable skeleton:

````markdown
# <name>: <the pieces it covers>

_Entry of the UI kit index (`../ui-kit.md`, sect. 14). Read before <when>._

**What it is.** <one line>

## Use it when / don't

- Use it when ...
- Don't use it when ...; use <alternative> instead.

## API (`<file>.h`)

- `<type>`: `<function>`, `<function>(<real signature>)` ... (names and signatures read from the header, never
  guessed; cite files and functions, not line numbers)

## Example

<Short C++ in house style, adapted from a real call site; name the call site. Measure once on construction or
change, draw per frame, route events, forward cancel_press.>

```cpp
...
```

## Properties and variants

<Which property to extend instead of forking, and how a new look or behaviour is added.>

## Gotchas

- <Traps from the current doc and from review findings.>
````

## 6. The review

Every change that draws or handles input in `src/client` is read by the `review` agent against **check 6, "The UI
kit"** in [`.claude/agents/review.md`](../../../agents/review.md). It looks for: a control the catalogue already
covers or another screen already has; a new kit piece with no catalogue row; colours, sizes or radii as literals;
measuring, string building or layout per frame; hand-formatted text `rich_text` can express. A generic piece built
inside a screen is a finding even with one user; a variant beside an existing control (a `button_round` next to
`button`, a second list popup) is a finding; a second copy of an existing UI routine is at least medium.

## Gotchas

- The two doc edits (catalogue row and entry) are part of "done"; a piece that works but is not catalogued will be
  rewritten by the next person who cannot find it (that is exactly what the dev-22 audit found).
- Adding a control to the Settings window: add a `settings_catalog` row with the right `kind`; do not hand-place a
  widget in two Settings surfaces.
- Adding a glyph: add its constant and its `baked_codepoints()` entry with the first draw call.

### Why this file exists (the dev-22 audit)

Why (the dev-22 audit, 2026-10-16): eight kit widgets added on that branch (HB-0560: `ui_dropdown`, `press_state`,
`ui_badges`, `icon_button`, `message_input`, `return_pill`, `ui_conversation`, plus `tooltip_style`) never reached
this file. Later work (the Social tab, mail) could not find them and wrote its own. The audit found:
- four scrollbars, three list popups, four tooltip boxes and four item wells;
- five plain-text wrap caches and four lang one-argument formatters;
- a text area that re-implements half of `text_box`;
- two click rules in one window;
- one pane copied into its sibling.

All of these passed twelve correctness reviews that had no kit check.
