## Development guard rails, the first rebuilt art packages, and on-screen text rendering

**Fixed**
- The developer completed a hand verification of every one of the game's 1111 items
  using the review tool - every item's ground, inventory and equipment pictures
  checked against the live game rendering. The corrections (99 fixes across 41
  items, including locating the late-era icons the original's own loading tables
  never wired up - hero capes, helms, caps and pendants) are merged into the
  shipped item map and recorded durably, surviving any future regeneration.
- Mouse cursor images now have proper transparent backgrounds instead of the original's
  solid backing color. One cursor frame is intentionally all black and was deliberately
  left untouched by the transparency pass.

- The character slot portrait windows showed solid blue instead of being see-through;
  they now correctly reveal the page behind them, ready for character previews.
- Gendered equipment art was crossing factions - Aresden hero armor showed the Elvine
  colors on female characters. Male-only and female-only items now correctly pull
  their own art, verified automatically by color analysis (Aresden reads red, Elvine
  reads blue, on both bodies).
- Every bow had its firing animation in the wrong action slot (it played on the
  regular attack instead of the bow attack); all six bows are corrected and verified
  on screen.
- The Aresden hero cape's package had swapped identities with its upgraded variant
  (naming was decided by chance); package naming is now deterministic - the base item
  always owns the plain name.
- A full review checklist now covers all 94 item packages: forty-nine are flagged for
  manual review (uncertain pair matches and late-era items whose ground and inventory
  pictures come from an older mismatched sheet - a hero cape's icon currently resolves
  to a bowl), and forty-five are verified clean.
- Male-only and female-only versions of the same garment have their own ground and
  inventory pictures, and the character viewer now shows each body its own item's
  pictures (the female hauberk previously displayed the male icons) - matching exactly
  how the original served each item's images.
- Two missing wearable models recovered, found by comparing against the developer's
  hand-made reference set: the classic Falchion sword (its art existed in the
  original files but the fork's loading code dropped the line that used it,
  silently making Falchions wear Scimitar art) and the Santa costume (a full-body
  outfit type the item processing didn't recognize). Both render correctly on all
  twelve actions and both bodies - 96 item models, full parity with the reference.
- The "missing" equipment-panel images for wands, capes, helms and hats were found in
  the original game's own art files (our earlier conversion came from an older
  edition that lacked three sheets): the game now reads those original files directly,
  every equipment overlay in the game resolves, and a hero cap visibly sits on the
  panel portrait's head. A full three-way audit (pixel-tracing all atlas images to
  their sources, checking every item's pictures resolve, and cross-checking the
  shipped item map) passes with zero problems.
- The black alignment mannequin baked into the original cape art is now removed
  cleanly - the gray figure is detected and cleared while the cape fabric, in any
  faction color, stays untouched.
- The same black figure hid in eight more wearable models (the axes, the pickaxe,
  a wand and one leather armor sheet), baked in solid black over a different
  backing color so the normal transparency pass spared it. A scan of all 96 models
  found every affected sheet; the figure is now cleared surgically on just those
  sheets, so the black outlines of clean weapon art elsewhere stay intact.
- Three equipment-panel images (a magic wand, the golden axe variant, and the tunic)
  showed near-black boxes where 1999 players saw transparency. The root cause was a
  genuine discovery: the original game ran in 16-bit color, where its almost-black
  backing pixels rounded down to pure black and vanished with the transparency key -
  our full-color pipeline preserved the difference. The atlas transparency pass now
  applies the same rounding the 1999 display did, making it faithful by definition.
- Automated screenshots are now fully dependable: capture runs advance game time by
  exactly one tick per frame, so they can never again come out mid-fade or depend on
  how busy the machine is (an entire review batch had come out nearly black).
- The long "waiting for response" pause when logging in is gone. The server was
  re-running its deliberately slow password check on every single request, made
  many times worse by development builds running that check without optimization.
  The check now runs at full speed in every build flavor, and once an account's
  password has been proven once, later requests verify instantly for as long as
  the server runs (a changed password immediately forgets the old proof - verified
  by being refused with the old password right after a change). Logging in during
  development dropped from about three and a half seconds to about a tenth of a
  second, and follow-up actions answer in a few milliseconds.
- With responses now arriving nearly instantly, one could land while the login page
  was still fading in - and the switch to character selection was silently ignored,
  leaving the player stuck. A screen may now navigate away while still fading in,
  with the brightness flowing smoothly into the next transition.

**Added**
- The entity system: a shared foundation where every creature in the game - starting
  with the player - lives as one object owning its action, facing, appearance and
  animation timing. The exact same logic runs inside the client and the server, so
  what a player sees and what the server rules on can never drift apart. The twelve
  character actions drive animation directly through timing measured from the
  original game.
- Character creation, end to end: the original creation page with its name field,
  appearance steppers (body, skin, hair style and color, underwear color), the
  six stats fed by the original's seventy-point pool, and a live preview character
  walking and turning in the porthole exactly as it will look in game. Creating
  contacts the server, which re-checks every rule, stores the character, and
  returns the updated roster - duplicate names, full accounts and bad credentials
  each get their own clear message.
- All development and automated-testing capabilities (screen jumping, frame-limited
  runs, screenshots, test automation, the character viewer screen, the server's
  timed-run switch) are now compiled out of release builds entirely - verified by
  inspecting the release executables, which contain no trace of them. Debug builds
  keep everything, enabled automatically.
- All artificial connection delays are removed: every connection step now advances
  the instant the real event happens - socket established, answer received - so
  the only waits a player ever feels are genuine network and server time. A server
  that stays silent still times out into a clear message after five seconds, a
  limit every server conversation shares from one place.
- Connecting to the server no longer causes a brief hitch: connection setup now
  happens in the background while the screen keeps animating smoothly, with any
  message queued during the handshake delivered the instant it completes - and a
  failed connection surfaces just as cleanly as before.
- A full sanity sweep of the character lifecycle verified everything end to end:
  the appearance matrix across both bodies and every color family, the four-slot
  limit (a fifth character is refused), name uniqueness across the whole world,
  deletion, and creating again afterward. The sweep caught a real defect: while
  automated test windows ran, live keystrokes could leak into the name field -
  one test character arrived as "Dashaoverl" because the developer was typing the
  word "overlay" at that moment. Automated runs now keep the field inactive.
- Character names reject anything but letters and digits at the keyboard itself,
  so invalid characters (unicode included) never even reach the server - which
  still re-checks everything anyway. The creation overlay is also properly titled
  "Character Creation".
- Character deletion and password change complete the character selection screen.
  Deleting asks for confirmation on the original's stone query panel - the
  character's name, the question, and the classic Yes/No buttons - then the server
  verifies the request, removes the character (and by design everything a character
  will ever own: the database cascades the deletion through all dependent records),
  and the slots refresh. Changing the password opens the original's large stone
  dialog with its form - account name and three masked fields - and the new
  password takes effect immediately, verified by logging in with it (and being
  refused with the old one).
- The character creation screen gained the original's three class preset buttons -
  Warrior, Magician and Master - each filling the stat pool with the original's
  exact distribution at one click.
- Logging in now truly signs in: the server checks the account name and password
  against the protected stored passwords and returns the account's characters; a
  wrong password says so plainly. The character selection screen then shows each
  character walking in place inside its slot's oval window, turning to show every
  side, in full in-game appearance - with name and level on the slot's engraved
  label lines, exactly as the original arranged them.
- An item review tool for hand-verifying every item's pictures: a local web page
  whose main panel is a faithful replica of the in-game character viewer - the
  twelve animated action cells at the game's exact frame rate with full layer
  compositing and live appearance colors, the panel portrait wearing the item at
  its true position, and the ground and inventory pictures beneath - driven by the
  same keys as the game (body, skin, hair, underwear, rotation). A searchable list
  covers all 568 items, with stepping and click-to-pick selectors to correct any
  wrong picture, per-item verified checkmarks with progress tracking, and saving
  that both updates the game's item map immediately and records every hand
  correction durably so regenerating the art never loses them. Everything renders
  from the game's own asset files. The item's worn-art package itself is also
  reassignable from a dropdown of all 94 packages, with the animated characters
  switching outfits instantly to preview the choice.
- A safety backup system: every file is now backed up before being changed and kept
  until the change is verified working, with one-command restore if something goes
  wrong.
- This changelog: plain-language notes of everything changed since the last commit.
- The first version of the asset compiler: a tool that cuts images out of the original
  game's art files and repacks them into new, cleanly organized packages.
- The first two new-generation art packages: one holds the full-screen pages (main
  menu, login, and loading), the other holds the interactive pieces (menu buttons,
  login panels and buttons, the loading progress bar, and all mouse cursors).
- Every repacked image records exactly which original file it came from, so accuracy
  against the original game can always be re-checked later.

**Changed**
- Git is now writer-protected: the assistant can only read project history; all
  commits and pushes are made by the developer.
- The package reading and writing code moved into the shared foundation so the game
  itself will be able to load these new packages directly.
- Removed unused login-screen pieces from the new packages: one obsolete panel and
  three buttons that will not be used (one of which was malformed in the original).
- Removed a redundant character-selection decoration from the packages - it is already
  part of the page background.
- Art packages are now packed tightly: images sit edge to edge with a single pixel of
  spacing, shrinking several sheets by a third or more, and the login screen's pieces
  merged into one sheet since they are only ever used together.
- The underwear and hair art packages, restructured like the bodies (one sheet per
  action, one direction per row). Underwear ships as a single brightness mask per
  model - the original's eight color variants are reproduced exactly by live tinting,
  cutting that art by 85 percent. Hair keeps its eight real styles, also converted to
  brightness masks with a sixteen-color live palette - skin, underwear and hair now
  all share one uniform dynamic coloring system, and new colors for any of them are
  a data change, not new art.
- The item art atlases, all in one package: every ground-item image on one sheet,
  every inventory image on another, and every equipment-panel overlay on a third
  (male first, then female) - replacing dozens of scattered pieces with three
  ordered, readable sheets in a single file.
- Every wearable item in the game now has its own properly-named art package - all 94
  of them, from longsword and excaliber to wizardcap and towershield - generated
  automatically from the original game's item table and art-loading code. Each package
  combines the male and female art (twelve action sheets per body), with actions an
  item type never uses marked by a clear "unused" placeholder, following the layout
  rules from the developer's pak editor. Items that share art with different colors
  (LongSword and LongSword+1, for example) correctly share one package, with the color
  recorded as data.
- The character viewer can now equip real items: any item package renders on all
  twelve animated characters, its equipment image sits at its true position on the
  panel portrait (weapon at the hand, shield at the arm, cape at the back - the
  original's exact placements), and its ground and inventory pictures show beneath -
  the first items drawn by the game itself rather than by inspection tools. A batch
  capture tool photographs every item on both bodies, including frame-by-frame
  animation captures, in controlled batches.
- A complete item visual map covering all 568 original items, shipped with the game's
  assets: ask for any item by number and it resolves every view at once - the image
  shown on the ground, in the inventory, on the equipment panel (per body), and the
  full in-game character art with its color. One number, every picture.
- The equipment panel's character portrait (the paper doll shown in the inventory)
  repacked under the same live-color system: one body portrait instead of three baked
  skins, one underwear mask instead of eight baked colors, and the eight hair styles
  as recolorable masks - the same appearance settings drive the world character and
  the panel portrait identically.
- A character viewer test screen for development: twelve animated characters - one per
  action - on a soft gray background, with live controls to change underwear color,
  hair style, hair color, skin tone and body, and to rotate everyone through all eight
  facing directions. The equipment-panel portrait stands at the right side wearing the
  same settings, proving the world character and panel doll always match. The first
  proof of characters drawn from the new art packages with every appearance choice
  applied live.
- The first character art packages: the male and female player bodies, reorganized
  from the original's 96 scattered pieces into 12 clean action sheets - standing,
  walking and attacking each in peace and combat stances (the peace attack is the
  polite bow), plus running, the bow attack, the spell charge-up, picking up, being
  hit and dying - each holding all eight facing directions with every direction on
  its own row of the sheet, so the art is easy to read and edit. Skin tone becomes a live color setting applied while
  drawing - one body package serves every skin tone, where the original shipped three
  copies each, nearly halving the character art size.
- Art packages no longer ship with sidecar description files; the build recipes remain
  the permanent record of where every image came from.

**Added (rendering)**
- The game can now draw text on screen, using the same Tahoma font (regular and bold)
  the original game used; the font files ship with the game's assets.
- The game can save a screenshot of what it is showing - the first building block of
  automated visual testing.
- Building the game now automatically mirrors the contents of the assets folder into
  the debug working directory (which matches how an installed copy of the game will be
  laid out), so debugging always sees the latest assets.
- A sprite management system: game art loads from the new packages into fast indexed
  collections, and a missing image can never crash the game - it draws nothing and
  reports itself in the log exactly once.
- The game now displays its first real screen: the original loading page, with the
  authentic "Loading Data" reveal animating exactly as the 1999 client did.
- The game now paces itself to the monitor's refresh rate instead of running
  unthrottled.
- A splash screen: the Helbreath logo fades in quickly over black, holds, and fades
  out slightly slower before the loading screen appears. The logo image is cropped
  from its source, never stretched.
- Every screen now fades in and out quickly as standard, with specific screens (like
  the splash) allowed their own custom timing.
- Each game screen is now its own self-contained component with a managed lifecycle,
  making future screens (menu, login, character select) quicker and safer to add.
- Screen changes are now guarded: only one transition can run at a time (extra
  requests are ignored and logged), with a deliberate override reserved for special
  cases like forced disconnects.
- The main menu is now real: after the splash and loading screens, the original menu
  appears with its three working buttons (Log In, New Account, Exit) - the mouse
  highlights them exactly as in 1999, arrow keys and Enter work, clicking Exit quits
  the game cleanly.
- The game now draws its own classic mouse cursor (the system cursor is hidden inside
  the window), and mouse and keyboard input flow through the whole engine. The cursor
  only appears on interactive screens - the splash and loading screens stay clean.
- The account creation screen: new background art with a gold-bordered panel holding
  Username, Password, Confirm Password and Email fields plus the original Create,
  Clear and Cancel buttons (with hover states). Cancel and Escape return to the menu.
- A full text box system: typing, caret, click-to-position, selection by mouse drag or
  Shift+arrows, Home/End, copy/cut/paste with the system clipboard, select-all,
  backspace/delete, password masking, and text that scrolls inside the box instead of
  overflowing. Only one box is ever active at a time; Tab moves between them.
- All on-screen text now comes from a single translatable language file rather than
  being written into the code.
- The exit screen: choosing Exit shows the original farewell page with its "thank you"
  message fading in, then the game closes by itself after a moment - or instantly on
  any key or click, exactly like 1999.
- All button graphics now live in a single shared atlas, keeping every button in one
  place for both the artists and the game.
- The login screen: the original page with its dialog plate fading in, working account
  and password fields, and the classic Connect / Cancel buttons that light up under
  the mouse. Enter connects, Escape cancels back to the menu. The old server-selection
  step is gone for good - logging in goes straight to the login screen.
- Logging in now walks the connection on screen: Connecting, Waiting for response, and
  Connected each appear on the stone panel before the character selection screen opens.
  A server that cannot be reached or drops mid-way shows a clear message instead.
- The character selection screen is here (interface first, characters later): the
  original page with its four character slots - click to select - and the five classic
  buttons (Start, Create New Character, Delete Character, Change Password, Log Out)
  lighting up under the mouse. Back and Escape return to the menu, exactly like 1999.
- The server data foundation: three databases (player accounts and characters, game
  content, and live world state) with crash-safe storage that makes character saves
  all-or-nothing - the save-timing exploits that plagued classic servers become
  impossible by design. Database structure upgrades itself automatically on startup.
- Both servers now configure themselves: on first run each writes its own settings
  file (addresses, ports, database locations, limits) ready to edit, with support for
  comments.
- The asset compiler can now take loose image files (with optional cropping) as
  sources, not just original game packages.
- Account creation works for real, end to end: the login server is live, and creating
  an account from the in-game screen contacts it, stores the account safely, and shows
  the outcome on screen. Duplicate names, invalid details, server errors and an
  unreachable server each get their own clear message - all verified automatically
  through the real game flow.
- Passwords are protected with industry-standard one-way hashing (per-account salt
  plus a server secret); the password itself is never stored anywhere, verified down
  to the bytes on disk.
- A new on-screen overlay presents ongoing activity ("Creating account...") and server
  responses above any screen - the standard way all server communication will be shown.
  It wears the original's stone message panel - the riveted parchment box classic
  players will recognize from "Connection Lost!" - with a medieval-font headline and
  bright, easy-to-read text. Long messages wrap into neatly centered lines that always
  stay inside the panel's frame.
- Text everywhere important now carries the original's pixel-perfect drop shadow,
  recreated exactly from the 1999 code: the classic three-pass dark shadow under
  normal text, and the sprite font's warm engraved underlay - with the original's
  measured colors (the deep red headline is the authentic "Connection Lost!" red).
  All interface colors now live in one audited palette file that records which values
  are measured from the original and which are this remake's own choices.
- The original's hand-drawn fonts are back: all three sprite font sets (the medieval
  calligraphic font, the small serif font, and the outlined in-game text font) are
  repacked into one font package, cleaned to support any text color, with the original
  letter spacing preserved. Screen titles now use the medieval font, starting with
  Create Account.
- Both servers now live in a single server folder - login server and world server
  side by side, each with its own settings file, with all game data stored inside
  that folder. The game server is now named the world server.

Summary: the complete pre-game client - splash, loading, menu, login, character
creation and selection, account creation and exit screens, all faithful to the
original and screenshot-verified - plus the asset pipeline that feeds it, the
shared entity system, the development guard rails, the server-side data
foundation, and a login flow that now answers at real-world speed with no
artificial waits. (2026-06-12)
