## Smooth movement across tile steps

### Server (login/world)

**Fixed**
- `entity::start_move` carries the previous slide's overshoot into a chained step through `slide_to(..., chain_overshoot)`, bounded by the new `m_last_advance_seconds`. Run steps (304 ms, previously rounded to 316.7 ms) and walk steps (544 ms, previously 550 ms) no longer freeze for 6-13 ms at each tile seam. A step from rest, a lunge or a glide starts at 0 as before. This is shared code, so the client and the server's entity copies both use it, and the hb_schema hash changes (HB-0728).

**Added**
- Self-test "chained slide:" checks in `self_test_death_action_lock`:
  - a step from rest starts at zero;
  - two chained run steps take the nominal 2 x 304 ms, not 2 tick-rounded steps;
  - a step after a rest starts at zero.
- The world self-test passes 3162/3162.

Summary: Shared entity movement carries the step overshoot across tile seams, removing a periodic camera stall. (2026-10-22)
