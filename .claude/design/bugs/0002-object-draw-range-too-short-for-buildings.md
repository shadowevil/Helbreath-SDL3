# 0002 - buildings pop in late: the object draw range is about 3 tiles too short

> **Status (2026-10-29, HB-0773 sweep): UNKNOWN - the object draw range was not re-measured in this sweep; no ticket names it.**

Logged 2026-09-04, called by the user while nudging building placements in Elvine. Not being fixed
now - it is a visual annoyance, not a correctness fault, and the placement work came first.

## What happens

A building whose ANCHOR tile is off the top or left of the visible range is not drawn at all, even
though most of its art would be on screen. Walking toward one, the whole building appears at once
rather than sliding in from the edge.

## Why the buildings specifically

Everything the object plane held before this change was roughly tile-sized, so a draw range that
gathered the visible tiles plus a small margin was enough: an object whose anchor was off screen had
no pixels on screen either. The rebuilt buildings broke that assumption. They are single sprites
around 470-670 px on a side - roughly 15 to 21 tiles - drawn from a CENTRED pivot, so up to half the
art extends up and left of the anchor tile. An anchor 3 tiles outside the range can still owe the
screen several hundred pixels of roof.

## What should happen

The object gather range extends by 3 tiles (the user's number) so an anchor just outside the visible
area is still considered for drawing. The right general fix is to derive the margin from the largest
object extent in the archive rather than from a constant - the map workshop already does exactly
that for its chunk composer, and measured left 530 / top 662 / right 604 / bottom 544 for the
current object set - but 3 tiles is what was asked for and it covers what is being seen.

## Where it is

Not yet located. It is client-side draw code, in the object pass of the in-game renderer; the range
is whatever bounds the loop that walks tiles gathering objects to draw. Nobody has opened the file
yet, so no line is quoted here rather than a guessed one.

## Reproducing it

1. Stand south-east of any rebuilt town building (display ids 1014-1030) in Aresden or Elvine.
2. Walk north-west toward it.
3. The building appears in one step instead of scrolling in from the screen edge.

## Not known

- Whether the same range governs tree and shadow gathering, and so whether widening it costs a
  measurable amount per frame. It should be measured in Debug AND Release before and after.
- Whether 3 tiles is enough in every case, or only for the cases seen so far. A 21-tile-wide sprite
  drawn from a centred pivot can in principle need ~10 tiles of margin; 3 covers what has been
  observed, not what is possible.
- Whether the bottom and right edges have the mirrored problem. Only the top-left was reported.
