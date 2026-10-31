## Grass meets the ground

### Client

**Changed**
- Click-to-move (HB-0807): a click on an unwalkable tile now walks onto a teleport when that teleport is within 3 tiles (`teleport_snap_radius`), strictly nearer the click than any walkable ground and any other teleport cluster, and its cluster touches the player's ground without crossing another teleport; a nearest teleport past the radius refuses, and the snap is skipped under Illusion. Otherwise the click stops short as before (HB-0765). Rule: `teleport_snap_goal` in `path_planner.cpp` (seven new self-test checks on their own 23x12 map), called through `in_game_screen::teleport_snap_aim` from `plan_move`; the journal's `path_planned` event gains `teleport_snap`, `aim_x`, `aim_y`. No packet or server change.
- HB-0810: `teleport_smoke` doubles the mote spawn rate (`hover_spawn_multiplier`) for the teleport cluster under the pointer, and the teleport hand cursor (frame 6) also shows on ground a click would snap onto a teleport. A cached hover (`update_teleport_hover`, keyed by pointer tile, player tile and the Illusion flag, invalidated by path-region and tile changes and reset on map change) reuses `teleport_snap_aim`, which now takes the click tile. Every other cursor still wins over it.
