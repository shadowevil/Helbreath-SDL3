"use strict";
// A chunk bake worker (HB-0826): sim.js posts one job at a time (GrassCore.bakeChunk's job), the worker fetches the object
// frames it has not seen, bakes, and transfers the chunk back. Frames are kept until the page loads a map again (job.gen
// changes), so reloaded art is fetched fresh.
importScripts("grass_core.js");
let frames = {};   // display id -> RGBA px, null = no art
let framesGen = null;
const NOT_FOUND = 404;
// a frame's RGBA px; null only when the server has no art for it. Any other failure throws: the bake fails, the page retries
// it, and nothing is cached, so the next try fetches again.
async function loadFrame(d) {
	const res = await fetch("/api/frame/" + d + ".png");
	if (res.status === NOT_FOUND) return null;
	if (!res.ok) throw new Error("frame " + d + ": HTTP " + res.status);
	// unpremultiplied and unconverted: the stamp reads alpha, as the page's canvas read of the same PNG does
	const bmp = await createImageBitmap(await res.blob(), { premultiplyAlpha: "none", colorSpaceConversion: "none" });
	const c = new OffscreenCanvas(bmp.width, bmp.height), g = c.getContext("2d", { willReadFrequently: true });
	g.drawImage(bmp, 0, 0);
	return g.getImageData(0, 0, bmp.width, bmp.height).data;
}
onmessage = async (e) => {
	const job = e.data;
	try {
		if (job.gen !== framesGen) { frames = {}; framesGen = job.gen; }
		const want = [...new Set(job.area.objects.map(o => o.d))].filter(d => !(d in frames));
		const got = await Promise.all(want.map(loadFrame));
		want.forEach((d, i) => { frames[d] = got[i]; });
		const out = GrassCore.bakeChunk(job, frames);
		postMessage({ id: job.id, out }, GrassCore.chunkBuffers(out));
	} catch (err) {
		postMessage({ id: job.id, error: String(err && err.stack || err) });
	}
};
