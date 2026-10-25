## Death frame spikes

### Client

**Fixed**

- HB-0748: a dying creature no longer stalls the frame.
  - The cause: a corpse pressed grass with its whole body from its FIRST death frame, so every death frame of every new creature type and direction built a press shape on the main thread. `grass_bake::press_shape_of` built it by brute force (every padded cell against every edge pixel), at up to 232 ms per shape in Release (demon; cyclops 108 ms, orc 35 ms). One large death made frames of 100-215 ms.
  - A corpse now presses with its whole body only once its dying one-shot has finished (`action_finished()`, user ruling); until then it presses with its feet.
  - `press_shape_of` is an exact two-pass distance transform (column pass with the asymmetric front/behind row scale, then a lower envelope per row) with the brute force's tie-break. The strength field matches the old one to 2.8e-17 over 9.9M cells; push differs on 0.022% of cells, at exact-distance ties only. Worst shape 1.63 ms in Release (19x-207x faster), built once per creature type and direction; no worker thread (recorded in `grass_bake.h`).
  - Measured in game (Debug, a cyclops killed by Blizzard): worst render frame 215 ms -> 14.6 ms, p99 14.9 -> 10.9 ms.

**Added**

- Under `DEF_CLAUDE_TESTING`: `press_shape_of_reference` (the old brute force), the frame marks `press_shapes_built` and `press_shape_us`, and the bridge command `press_bench`, which times every creature's death-pose press old vs new over 8 directions and switches the live path old/new for A/B tests.

### Project

**Added**

- `hb_press_bench` in the agent MCP server, `hb_driver` and the `hb_flow.py press-bench` CLI, with its README row (not batchable: a whole-registry bench outruns the 180 s batch budget). The playbook's tool count is 43.

Summary: Large creatures no longer stall the frame when they die; the corpse's grass press waits for the death animation and is built about 100x faster. (2026-10-24)
