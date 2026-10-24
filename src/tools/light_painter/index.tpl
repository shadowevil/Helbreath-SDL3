<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Light Painter</title>
<link rel="stylesheet" href="style.css">
</head>
<body>
<header>
	<div class="bar">
		<h1>Light painter</h1>
		<span id="banner" class="banner" hidden></span>
		<span id="status" class="status">loading...</span>
	</div>
</header>
<main>
	<aside id="queue-panel">
		<div class="panel-head"><h2>Fixtures</h2></div>
		<form id="add-form"><input id="add-id" type="number" min="1" placeholder="object display id"><button type="submit">Add</button></form>
		<input id="search" type="search" placeholder="search id, label, category..." autocomplete="off">
		<div id="queue-scroll"><ul id="queue"></ul><ul id="browse"></ul></div>
	</aside>

	<section id="editor-panel">
		<div class="vp-tools">
			<div class="bar">
				<button id="btn-save" class="primary" title="Ctrl+S: save the drafts to painted_lights.json">Save all</button>
				<button id="btn-revert-all" title="Discard every draft and go back to the game's light_emitters.json (undoable)">Revert all</button>
				<button id="btn-undo" title="Ctrl+Z">Undo</button><button id="btn-redo" title="Ctrl+Y or Ctrl+Shift+Z">Redo</button>
				<button id="btn-preview-export" title="Merge into the archive's light_emitters.json and show the result; writes nothing">Preview export</button>
				<button id="btn-export" title="Save, then write the merged light_emitters.json to build/light_painter/">Export</button>
				<button id="btn-check" title="Export, then copy to bin/client/dev/light_emitters.json (the live-reload path)">Check in client</button>
				<span class="sep"></span>
				<select id="occurrence" title="Which placement of this fixture to show"></select>
				<label class="slider">Area <select id="radius">
					<option value="6">13 x 13</option><option value="9" selected>19 x 19</option><option value="12">25 x 25</option><option value="17">35 x 35</option>
				</select></label>
				<button id="btn-pick" aria-pressed="false" title="Click the map to open the object (topmost sprite first) or the tile under the cursor. Alt+click does it once; a click on the game view always picks.">Pick</button>
				<button id="btn-fit" title="F">Fit</button>
			</div>
		</div>
		<canvas id="editor"></canvas>
		<div id="hint" class="hint"></div>
	</section>

	<section id="side-panel">
		<div id="game-panel">
			<div class="game-bar bar">
				<strong>Game view</strong>
				<label class="slider" title="0 = noon, 1 = midnight. Lamps are lit at 0.35 and above, as in the client."> Night <input id="night" type="range" min="0" max="1" step="0.01" value="1"><span id="night-out">1.00</span></label>
				<label class="check" title="Flame flicker and sway, with the client's formula"><input id="animate" type="checkbox" checked> Flicker + sway</label>
				<label class="check" id="play-wrap" title="Play an animated object's frames; each frame uses its own light"><input id="play" type="checkbox"> Play frames</label>
			</div>
			<div id="game-box"><canvas id="game"></canvas></div>
		</div>
		<div id="splitter" role="separator" aria-orientation="horizontal" title="Drag to resize the game view; double-click to reset" tabindex="0"></div>
		<div id="props-panel">
			<details class="differs">
				<summary>How this preview differs from the client</summary>
				<ul id="differs"></ul>
			</details>
			<div id="controls"></div>
			<pre id="log"></pre>
		</div>
	</section>
</main>
<script src="preview.js"></script>
<script src="app.js"></script>
</body>
</html>
