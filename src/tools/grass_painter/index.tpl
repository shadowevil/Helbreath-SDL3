<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Grass Painter</title>
<link id="style" rel="stylesheet" href="style.css">
</head>
<body>
<header>
	<div class="bar">
		<h1>Grass painter</h1>
		<span class="sub">HB-0741 - grass masks and a blade simulation; nothing here touches the client</span>
		<span id="banner" class="banner" hidden></span>
		<span id="notice" class="banner" hidden></span>
		<span id="status" class="status">loading...</span>
	</div>
</header>
<main>
	<aside id="queue-panel">
		<div class="panel-head"><h2>Tiles</h2><button id="btn-queue" class="fold" title="Collapse the tile list (L)" aria-expanded="true">&laquo;</button></div>
		<form id="add-form"><input id="add-id" type="number" min="1" placeholder="tile id"><button type="submit" title="Select this tile and jump to its best placement">Go</button></form>
		<input id="list-filter" type="search" placeholder="filter open groups by id" title="Show only the rows whose tile id starts with this">
		<p class="list-legend" title="Unpainted tiles at or past 75% grow their auto-mask; greyed rows are below the bar and grow nothing until painted. A painted tile always uses its painting.">% = classifier confidence; greyed = below 75%, never auto-masked</p>
		<ul id="queue"></ul>
	</aside>
	<div id="split-left" class="splitter v" role="separator" aria-orientation="vertical" tabindex="0" title="Drag to resize the tile list; arrow keys nudge; double-click resets"></div>

	<section id="editor-panel">
		<div class="vp-tools">
			<div class="bar">
				<button id="btn-save" class="primary" title="Ctrl+S">Save all</button>
				<button id="btn-discard" title="Throw away every unsaved change">Discard all</button>
				<span class="sep"></span>
				<div class="seg" id="mode-seg" title="Tile: paint one tile id. Area: paint every tile in view at once.">
					<button data-v="tile" aria-pressed="false" title="T">Tile</button>
					<button data-v="area" aria-pressed="true" title="A">Area</button>
					<button data-v="objects" aria-pressed="false" title="Objects mode: hover an object for its footprint, click to select it and set its Displace weight. Nothing is painted in this mode.">Objects</button>
				</div>
				<select id="occurrence" title="Which map spot of this tile to show"></select>
				<span class="sep"></span>
				<select id="map" title="Go to a map spot: the whole map opens, and the grass is baked round the view as you pan"></select>
				<input id="go-x" type="number" min="0" value="38" title="tile x (the view's centre)"><input id="go-y" type="number" min="0" value="84" title="tile y (the view's centre)">
				<button id="btn-go">Go</button>
			</div>
			<div class="bar">
				<div class="seg classes" id="class-seg" title="What the left button paints; the right button paints the other one.">
					<button data-v="grass" aria-pressed="true" title="1">1 Grass</button>
					<button data-v="bare" aria-pressed="false" title="2">2 Bare</button>
					<button data-v="dense" aria-pressed="false" title="3: paint the Dense layer on top of grass (the high-density pass grows only there); the right button erases Dense and keeps the grass">3 Dense</button>
				</div>
				<div class="seg" id="tool-seg">
					<button data-v="brush" aria-pressed="true" title="B">Brush</button>
					<button data-v="wand" aria-pressed="false" title="W">Wand</button>
					<button data-v="snap" aria-pressed="false" title="S: a brush that keeps to the art's edge. Painting Grass takes only the pixels that look like the grass around them; painting Bare only the ones that do not. The Wand slider sets how alike counts.">Snap</button>
				</div>
				<div class="seg" id="shape-seg">
					<button data-v="square" aria-pressed="true" title="Q">Square</button>
					<button data-v="circle" aria-pressed="false" title="E">Circle</button>
				</div>
				<label class="slider">Size <input id="size" type="range" min="1" max="32" value="3"><span id="size-out">3 px</span></label>
				<label class="slider" title="How alike two colours must be, for the wand and the snap brush">Wand <input id="tolerance" type="range" min="2" max="80" value="18"><span id="tolerance-out">18</span></label>
				<label class="slider">Overlay <input id="overlay" type="range" min="0" max="100" value="45"><span id="overlay-out">45%</span></label>
				<label class="check" title="Only tiles in the open tile list can be painted"><input id="queued-only" type="checkbox"> Listed only</label>
				<label class="check" title="O: draw the placed objects over the ground, for context (they hide the ground they stand on)"><input id="objects" type="checkbox"> Show objects</label>
				<button id="btn-fit" title="F">Fit</button>
			</div>
			<div class="bar props">
				<strong id="tile-title" class="tile-title">-</strong>
				<button id="btn-suggest" title="Replace this tile's mask with the classifier's mask (at any confidence)">Suggest</button>
				<button id="btn-all">All grass</button>
				<button id="btn-clear">All bare</button>
				<button id="btn-invert">Invert</button>
				<button id="btn-revert" title="Back to what is saved">Revert tile</button>
				<button id="btn-remove" title="Delete the saved painting; the tile goes back to its auto-mask (nothing below 75%)">Remove painting</button>
				<span class="sep"></span>
				<button id="btn-reviewed" class="toggle" aria-pressed="false" title="Y: mark this tile reviewed - it leaves the review queue (kept in grass_reviewed.json, never in painted_grass.json)">Reviewed</button>
				<span id="tile-note" class="note"></span>
			</div>
		</div>
		<div id="editor-box"><canvas id="editor"></canvas></div>
		<div id="cursor-out" class="readout"></div>
		<div id="keys" class="keys collapsed" aria-label="Hotkeys">
			<button id="keys-head" class="keys-head" title="Show or hide every hotkey (?)" aria-expanded="false"><span>Hotkeys</span><span id="key-last" class="key-last"></span><kbd>?</kbd></button>
			<ul id="keys-list"></ul>
		</div>
	</section>
	<div id="split-right" class="splitter v" role="separator" aria-orientation="vertical" tabindex="0" title="Drag to resize the paint workspace and the simulation panel; arrow keys nudge; double-click resets"></div>

	<section id="side-panel">
		<div id="game-panel">
			<div class="bar game-bar">
				<strong>Game view</strong>
				<span id="baking" class="baking" hidden title="Grass chunks round the view still baking; the ones already baked keep drawing"></span>
				<label class="check strong" title="G: compare with and without blades"><input id="blades" type="checkbox" checked> Blades</label>
				<label class="check" title="View option, not part of the look (remembered in this browser). Standard = a 2 px tapered blade at world resolution. High = the client High-quality blade, drawn at output resolution with the High blades values below.">Quality preview <select id="quality"><option value="standard">Standard</option><option value="high">High</option></select></label>
				<label class="check" title="High only: the output resolution the blades are drawn at (world px scaled by sx, sy). Letterboxed keeps sx = sy.">Output <select id="out-scale"><option value="2.4,1.8">1920x1080 wide (2.4 x 1.8)</option><option value="3.2,2.4">2560x1440 wide (3.2 x 2.4)</option><option value="1.8,1.8">1080p letterboxed (1.8 x 1.8)</option><option value="2.4,2.4">1440p letterboxed (2.4 x 2.4)</option><option value="1,1">World (1 x 1)</option><option value="custom">Custom...</option></select></label>
				<span id="out-custom" hidden><label class="check">sx <input id="out-sx" type="number" min="1" max="4" step="0.05" value="2.4" style="width:56px"></label><label class="check">sy <input id="out-sy" type="number" min="1" max="4" step="0.05" value="1.8" style="width:56px"></label></span>
				<label class="check" title="A simple night darken (the client's moon fill at 0.8)"><input id="night" type="checkbox"> Night</label>
				<label class="check"><input id="animate" type="checkbox" checked> Wind</label>
				<label class="check" title="Grass pushed aside by objects with a Displace weight (off = compare without)"><input id="disp" type="checkbox" checked> Displacement</label>
				<label class="check" title="Update the game view a few times a second while a stroke is still down (slower painting). Off = it updates when the stroke ends."><input id="live-sim" type="checkbox"> Live while painting</label>
				<label class="check" title="Show what the editor shows (capped at 640 x 640 px around its centre); off = the whole grass window (32 x 32 tiles)"><input id="follow" type="checkbox" checked> Follow</label>
				<button id="btn-capture" title="Save the game view at 3x (nearest neighbour) to build/screenshots/grass_view_<time>.png">Capture</button>
			</div>
			<div class="bar game-bar small">
				<span class="muted">Debug</span>
				<label class="check" title="green = painted or unsaved, yellow = suggestion, blue = Dense"><input id="ov-mask" type="checkbox"> mask</label>
				<label class="check" title="one red pixel per blade root"><input id="ov-roots" type="checkbox"> roots</label>
				<label class="check" title="each occluder pixel tinted by its depth row; labels = the client's column rows"><input id="ov-depth" type="checkbox"> depth rows</label>
				<label class="check" title="tiles under a placed object's footprint: no roots"><input id="ov-footprint" type="checkbox"> footprints</label>
			</div>
			<div id="game-box"><canvas id="game"></canvas></div>
			<div id="game-out" class="readout small"></div>
		</div>
		<div id="split-side" class="splitter h" role="separator" aria-orientation="horizontal" tabindex="0" title="Drag to resize the game view and the controls; arrow keys nudge; double-click resets"></div>
		<div id="props-panel">
			<div class="block">
				<div class="panel-head"><h2>Look</h2><button id="btn-save-look" title="Save these values into the selected preset of the shared look file (bin/client/dev/grass_look.local.json); with no such file, into painted_grass.json">Save look</button></div>
				<div class="row"><label title="Load a set of look values; tweak from there, Save look to keep them">Preset <select id="preset"><option value="">(choose)</option></select></label></div>
				<div class="row" id="preset-new-row"><label title="Name for a new preset in the shared look file">New <input id="preset-name" type="text" maxlength="48" placeholder="preset name"></label> <button id="btn-save-new" title="Add these values as a new preset (it becomes the active one)">Save as new</button></div>
				<div class="small" id="look-file-note"></div>
				<div id="look-global"></div>
				<div class="row pass-row">
					<div class="seg" id="pass-seg" title="Pick the grass pass to edit; every pass draws together"></div>
					<label class="check" title="Draw this pass"><input id="pass-on" type="checkbox" checked> on</label>
					<label class="check" title="Draw only this pass (the others stay as they are)"><input id="pass-solo" type="checkbox"> solo</label>
				</div>
				<div class="row">
					<label title="Where this pass grows">Grows on <select id="pass-mask">
						<option value="grass">every grass pixel</option>
						<option value="dense">painted Dense only</option>
					</select></label>
					<label class="check" title="Use this pass's patchiness field; off = the whole area it grows on, evenly"><input id="pass-noise" type="checkbox" checked> patchiness noise</label>
				</div>
				<div class="row">
					<label class="check" title="Grow in rounded mounds: blades tallest at a mound's centre, shorter toward its rim (the Clump sliders below)"><input id="pass-clumps" type="checkbox"> clumps (domes)</label>
					<label class="check" title="Painted Dense beats the bald spots and forces a mound on (a lush patch)"><input id="pass-dense-bald" type="checkbox" checked> Dense overrides bald</label>
				</div>
				<div class="row">
					<label title="How bald spots are placed: a map-wide noise sheet, or patches that grow from a seed through connected grass only and stop where the grass breaks (cliff edges, paths, objects)">Bald spots <select id="pass-bald-mode">
						<option value="noise">noise sheet</option>
						<option value="connected">grow through connected grass</option>
					</select></label>
				</div>
				<div id="look-pass"></div>
				<div class="row"><strong>High blades</strong><span class="muted small">look.high - used by the High quality preview and the client</span></div>
				<div id="look-high"></div>
				<div class="row"><strong>Variation</strong><span class="muted small">every pass; saved with the look</span><button id="btn-variation-reset" title="Every swing back to 0: the saved look exactly">Reset</button></div>
				<div id="look-variation"></div>
				<div class="row">
					<label>Colour <select id="colour">
						<option value="stretch" selected>stretch source pixels up</option>
						<option value="root">root pixel colour</option>
					</select></label>
				</div>
				<div class="row">
					<label>Decals <select id="decals" title="How ground decals (object category 4) take part">
						<option value="object" selected>sort + occlude (client rule)</option>
						<option value="ground">flat ground (never occlude)</option>
					</select></label>
					<label class="check" title="No roots where a decal covers the ground (a path stone, a puddle)"><input id="decal-roots" type="checkbox" checked> no roots under decals</label>
					<label class="check" title="No roots where an object's art covers the ground (steps, porches). Tree canopies are exempt: grass grows under them and the depth test hides it. Off = only the footprint tiles are bare."><input id="art-roots" type="checkbox" checked> no roots under object art</label>
				</div>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Object displacement</h2></div>
				<p class="muted small">How strongly each object in view pushes grass aside (0 none, 1 full; HB-0745). Saved as you set it. Everything starts at 0 (off); an edited row shows a dot and can be reset.</p>
				<div id="obj-panel" class="obj-panel"></div>
				<div id="displace-list"></div>
			</div>
			<div class="block">
				<div class="panel-head"><h2>Measured</h2></div>
				<pre id="perf"></pre>
			</div>
		</div>
	</section>
</main>
<script src="grass_core.js"></script>
<script src="sim.js"></script>
<script src="app.js"></script>
</body>
</html>
