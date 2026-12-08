<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Snow Painter</title>
<link id="style" rel="stylesheet" href="style.css">
</head>
<body>
<header>
	<div class="bar">
		<h1>Snow painter</h1>
		<span class="sub">HB-0905 - snow caps per object art and the snow look on real maps; nothing here touches the client</span>
		<span id="banner" class="banner" hidden></span>
		<span id="status" class="status">loading...</span>
	</div>
</header>
<main>
	<aside id="list-panel">
		<div class="panel-head"><h2>Objects</h2><button id="btn-list" class="fold" title="Collapse the object list (L)" aria-expanded="true">&laquo;</button></div>
		<form id="cap-go-form"><input id="cap-go-id" type="number" min="1" placeholder="display id"><button type="submit" title="Open this display id in the cap editor (any art, placed on this map or not)">Go</button></form>
		<input id="list-filter" type="search" placeholder="filter by id or kind" title="Show only the rows whose id starts with this, or whose kind contains it">
		<p class="list-legend">Placed on this map, largest first. Alt+click an object in the game view to open it.</p>
		<ul id="cap-list"></ul>
	</aside>
	<div id="split-left" class="splitter v" role="separator" aria-orientation="vertical" tabindex="0" title="Drag to resize the object list; arrow keys nudge; double-click resets"></div>

	<section id="editor-panel">
		<div class="vp-tools">
			<div class="bar">
				<button id="btn-cap-save" class="primary" title="Ctrl+S: write this cap (and its bank shade) to painted_snow_caps.json">Save cap</button>
				<button id="btn-cap-revert" title="Back to what is saved">Revert</button>
				<button id="btn-cap-clear" title="Delete this display id's saved cap">Remove saved</button>
				<span class="sep"></span>
				<button id="btn-cap-undo" title="Ctrl+Z">Undo</button>
				<button id="btn-cap-redo" title="Ctrl+Y">Redo</button>
				<button id="btn-cap-suggest" title="Replace the mask with one suggested from the art: roofs told from walls (windows and doors left out), canopy tops on trees, tops and ledges on props; ridges gather snow first, eaves later, spires late">Suggest</button>
				<button id="btn-cap-suggest-simple" title="The first, simple suggest: every column's top surface and upward-facing ledges, walls included">Suggest (simple)</button>
				<span class="sep"></span>
				<button id="btn-cap-fit" title="F: the whole art in view">Fit</button>
				<button id="btn-cap-one" title="1: one art px per screen px">1:1</button>
				<span id="cap-zoom-out" class="muted zoom-out"></span>
				<span class="sep"></span>
				<button id="btn-wide" class="toggle" aria-pressed="false" title="M: the editor takes the full width (the game view pauses)">Full width</button>
			</div>
			<div class="bar">
				<div class="seg" id="cap-tool-seg">
					<button data-v="brush" aria-pressed="true" title="B">Brush</button>
					<button data-v="wand" aria-pressed="false" title="W: fill the touching px of a similar colour (Shift: every such px in the art). The Wand slider sets how alike counts.">Wand</button>
					<button data-v="snap" aria-pressed="false" title="S: a brush that keeps to the art's edge, taking only px like the one the stroke started on">Snap</button>
					<button data-v="pick" aria-pressed="false" title="R: click a roof plane; it grows on the blurred colour and texture, so noisy tiles fill as one plane, and gets ridge-to-eave values. Shift+click adds planes. The Wand slider widens (higher) or narrows (lower) it; Erase clears the planes">Roof pick</button>
				</div>
				<div class="seg" id="cap-shape-seg">
					<button data-v="square" aria-pressed="false" title="Q">Square</button>
					<button data-v="circle" aria-pressed="true" title="E">Circle</button>
				</div>
				<label class="slider">Size <input id="cap-brush" type="range" min="1" max="64" value="8"><span id="cap-brush-out">8 px</span></label>
				<label class="slider" title="0 = a hard edge; 100% = the brush fades across its whole radius (the inner ring is the hard core)">Softness <input id="cap-soft" type="range" min="0" max="100" value="0"><span id="cap-soft-out">0%</span></label>
				<label class="slider" title="How far one stroke moves a px toward the brush value (repeat strokes to build up)">Strength <input id="cap-strength" type="range" min="5" max="100" value="100"><span id="cap-strength-out">100%</span></label>
				<label class="slider" title="How alike two colours must be, for the wand and the snap brush">Wand <input id="cap-tolerance" type="range" min="2" max="80" value="18"><span id="cap-tolerance-out">18</span></label>
				<span class="sep"></span>
				<label class="slider" title="The depth a painted px gathers snow from: early = the first dusting, late = deep snow only">Value: early <input id="cap-value" type="range" min="0.02" max="1" step="0.01" value="0.3"> late <span id="cap-value-out">0.30</span></label>
				<label class="check" title="X: the brush removes the cap"><input id="cap-erase" type="checkbox"> Erase</label>
			</div>
			<div class="bar props">
				<strong id="cap-title" class="tile-title">-</strong>
				<span id="cap-state" class="badge">-</span>
				<span class="inst" title="Where this art stands on the map: the game view centres on one placement and outlines it">
					<button id="btn-inst-prev" title="The previous placement on this map">&lsaquo;</button><span id="cap-inst-out" class="muted">-</span><button id="btn-inst-next" title="The next placement on this map">&rsaquo;</button>
				</span>
				<label class="check" title="The game view shows the part of the placed object the editor shows, at the editor's zoom (nearest neighbour). Off: it stays at its own scale"><input id="cap-follow-view" type="checkbox" checked> Follow editor</label>
				<div class="seg" id="cap-view-seg" title="V cycles: Rendered = the object with its snow as the scene draws it; Values = the painted values (red early .. blue late) over the art; Art = the bare art">
					<button data-v="rendered" aria-pressed="true">Rendered</button>
					<button data-v="values" aria-pressed="false">Values</button>
					<button data-v="art" aria-pressed="false">Art</button>
				</div>
				<label class="slider" title="The values view's opacity">Overlay <input id="cap-overlay-alpha" type="range" min="10" max="100" value="60"><span id="cap-overlay-alpha-out">60%</span></label>
			</div>
			<div class="bar props">
				<label class="slider" title="The depth the preview shows (scrub to watch the cap grow)">Preview depth <input id="cap-depth" type="range" min="0" max="1" step="0.01" value="0.65" class="wide-range"><span id="cap-depth-out">0.65</span></label>
				<button class="depth-quick" data-d="0.3" title="A dusting (Nov)">0.30</button>
				<button class="depth-quick" data-d="0.65" title="The winter hold level">0.65</button>
				<button class="depth-quick" data-d="1" title="The deepest snow">1.0</button>
				<label class="check" title="Preview at the map's snow depth instead"><input id="cap-follow" type="checkbox"> follow the level</label>
				<label class="slider" title="How dark the drift bank against this object's base shades (saved with the cap)">Bank shade <input id="cap-bank" type="range" min="0" max="1" step="0.01" value="0.2"><span id="cap-bank-out">0.20</span></label>
				<span id="cap-note" class="note"></span>
			</div>
		</div>
		<div id="editor-box"><canvas id="cap-canvas"></canvas></div>
		<div id="cap-out" class="readout"></div>
		<div id="keys" class="keys collapsed" aria-label="Hotkeys">
			<button id="keys-head" class="keys-head" title="Show or hide every hotkey (?)" aria-expanded="false"><span>Hotkeys</span><span id="key-last" class="key-last"></span><kbd>?</kbd></button>
			<ul id="keys-list"></ul>
		</div>
	</section>
	<div id="split-right" class="splitter v" role="separator" aria-orientation="vertical" tabindex="0" title="Drag to resize the editor and the game view; arrow keys nudge; double-click resets"></div>

	<section id="side-panel">
		<div id="game-panel">
			<div class="bar game-bar">
				<strong>Game view</strong>
				<label class="check"><input id="blades" type="checkbox" checked> blades</label>
				<label class="check"><input id="wanderers" type="checkbox" checked> wanderers</label>
				<span id="game-out" class="readout inline"></span>
			</div>
			<div id="game-box"><canvas id="game" width="720" height="520"></canvas></div>
		</div>
		<div id="split-side" class="splitter h" role="separator" aria-orientation="horizontal" tabindex="0" title="Drag to resize the game view and the controls; arrow keys nudge; double-click resets"></div>
		<div id="props-panel">
			<div class="block">
				<div class="panel-head"><h2>Map</h2></div>
				<div class="row"><label>Map <select id="map"></select></label></div>
				<form id="go-form" class="row"><label>Tile <input id="go-x" type="number" min="0"> , <input id="go-y" type="number" min="0"></label><button type="submit" title="Put the steerable body on this tile">Go</button></form>
				<div class="row"><label>Player <select id="player-look"></select></label>
					<label class="check" title="Run instead of walk (the client run animation)"><input id="run-mode" type="checkbox"> run</label></div>
				<div class="row"><label class="check" title="The client grass look has no bald spots; this previews some so their lighter snow shows"><input id="bald-on" type="checkbox"> bald spots (grass look preview)</label>
					<label><input id="bald" type="range" min="0" max="0.8" step="0.01" value="0.3"><span id="bald-out"></span></label></div>
				<p class="hint">Steer with WASD / arrows (pointer off the editor), or click to walk. Alt+click an object to edit its cap. Shift+click moves the stand-in shaft.</p>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Season clock</h2></div>
				<div class="row"><label>Date <input id="date" type="range" min="0" max="364" step="1"><span id="date-out"></span></label></div>
				<div class="row"><label title="The map's one snow state: it only grows while snow falls">Snow depth <input id="depth" type="range" min="0" max="1" step="0.01"><span id="depth-out"></span></label></div>
				<div class="row"><button id="btn-bare" type="button" title="No snow on the ground">Reset to bare</button>
					<button id="btn-sim" type="button" title="1 Oct to 31 Mar with random storms, at the chosen speed (at least 1 day / s)">Simulate season</button>
					<label class="check"><input id="snowfall" type="checkbox" checked> show snowfall</label></div>
				<div class="row"><label class="check"><input id="snowing" type="checkbox"> snowing</label>
					<label>Precipitation <input id="precip" type="range" min="0" max="1" step="0.01" value="1"><span id="precip-out"></span></label></div>
				<div class="row"><label class="check"><input id="run" type="checkbox"> run the clock</label>
					<label>Speed <select id="speed">
						<option value="600">10 min / s</option>
						<option value="3600" selected>1 h / s</option>
						<option value="21600">6 h / s</option>
						<option value="86400">1 day / s</option>
						<option value="345600">4 days / s</option>
					</select></label></div>
				<p id="level-out" class="readout block-readout"></p>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Light</h2></div>
				<div class="row"><label class="check"><input id="moon" type="checkbox"> moon (night)</label>
					<label class="check"><input id="shaft" type="checkbox" checked> stand-in shaft</label></div>
				<div class="row"><label>Light from (deg) <input id="theta" type="range" min="0" max="360" step="1" value="225"><span id="theta-out"></span></label></div>
				<div class="row"><label>Shaft width (px) <input id="shaft-w" type="range" min="16" max="320" step="4" value="96"><span id="shaft-w-out"></span></label></div>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Snow intensity <span class="tag">client setting</span></h2></div>
				<div class="row"><label>Intensity <input id="intensity" type="range" min="0" max="1" step="0.01" value="1"><span id="intensity-out"></span></label></div>
				<p id="intensity-tier" class="readout block-readout"></p>
				<p id="cost" class="readout block-readout" title="Measured in this browser tab on the CPU side; not a game measurement"></p>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Look presets</h2></div>
				<div class="row"><label>Preset <select id="preset"></select></label></div>
				<div class="row"><button id="btn-save-look" title="Overwrite the selected preset in bin/client/dev/snow_look.local.json">Save look</button>
					<input id="preset-name" type="text" maxlength="48" placeholder="new preset name"><button id="btn-add-look" title="Add a named preset (it becomes active)">Save as new</button>
					<button id="btn-defaults" title="Load the built-in starting values (snow.md sect. 3) as unsaved edits">Defaults</button></div>
				<p id="look-note" class="hint"></p>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Server values</h2></div>
				<div id="look-server" class="look"></div>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Client look</h2></div>
				<div id="look-client" class="look"></div>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Capture</h2></div>
				<div class="row"><input id="capture-name" type="text" maxlength="48" value="view"><button id="btn-capture" title="Save the game view (and the cap editor's art) as build/screenshots/snow_painter_NAME.png">Capture</button></div>
			</div>
		</div>
	</section>
</main>
<script src="grass_core.js"></script>
<script src="snow_core.js"></script>
<script src="sim.js"></script>
<script src="snow_layer.js"></script>
<script src="caps.js"></script>
<script src="sprites.js"></script>
<script src="snowfall.js"></script>
<script src="app.js"></script>
</body>
</html>
