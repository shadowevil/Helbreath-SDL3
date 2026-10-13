## GM pick-up fix

### Server
- In GM mode, picking up a ground item skips the faction check, as equipping does; shop purchases still apply it (HB-0496).

### Client
- The pick-up sound plays only when the server confirms the item entered the bag, so a refused pick-up is silent (HB-0496).

### Project
- Branch `dev-15-gm-pickup`: server 0.4.1-alpha (client 0.5.1-alpha and sql 0.3.0-alpha unchanged).

Summary: GMs can pick up any faction's items, and refused pick-ups are silent. (2026-10-13)
