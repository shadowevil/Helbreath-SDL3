"use strict";
// The chunk bake worker, served as /sim_worker.js (the name sim.js starts): the grass painter's own worker, unchanged
// (it loads grass_core.js and answers sim.js's jobs), with GrassCore.bakeChunk wrapped so blades are buried under the
// snow (snow_core.js). The snow values ride in job.opts.snow, so a level change is a new bake key.
importScripts("grass_sim_worker.js");
importScripts("snow_core.js");
SnowCore.patchBake(GrassCore);
