#pragma once

#include "shared/game/animation_table.h"
#include "shared/game/appearance.h"
#include "shared/game/item.h"
#include "shared/game/object_footprint.h"
#include "shared/game/spell_magnitude.h"
#include "shared/game/statistics.h"
#include "shared/net/machine_profile.h"
#include "shared/net/message.h"
#include "shared/util/claude_testing.h" // DEF_CLAUDE_TESTING: the debug_status_request harness

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hb::shared::net
{

	// Protocol principles (.claude/design/decisions.md): server authoritative; numeric ids then fixed, ordered,
	// little-endian fields; fixed zero-padded strings only where needed; static content rides the cache.

	enum class message_id : std::uint16_t
	{
		account_create_request = 0x0010,
		account_create_response = 0x0011,
		login_request = 0x0020,
		login_response = 0x0021,
		character_create_request = 0x0030,
		character_create_response = 0x0031,
		change_password_request = 0x0040,
		change_password_response = 0x0041,
		delete_character_request = 0x0050,
		delete_character_response = 0x0051,
		enter_game_request = 0x0060,
		enter_game_response = 0x0061,
		world_enter_request = 0x0070,
		world_enter_response = 0x0071,
		// in-world gameplay (client <-> world server)
		move_request = 0x0080,  // client: I am stepping from one tile to an adjacent one
		move_confirm = 0x0081,  // server: that step is accepted (matched by sequence)
		move_reject = 0x0082,   // server: rejected - here is your authoritative tile to snap back to
		// entity streaming: the server tells a client about other entities inside its interest area
		entity_appeared = 0x0083, // a nearby entity entered view (or you just arrived near it)
		entity_moved = 0x0084,    // a known nearby entity stepped to an adjacent tile
		entity_vanished = 0x0085, // a known entity left your interest area (or disconnected)
		entity_stopped = 0x008B,  // a known entity's authoritative movement ended (leave the walk animation)
		creature_spawn_region = 0x008C, // DEBUG: a creature spawn's home tile + spawn rectangle (tint overlay)
		// static map-object streaming: the server tells a client about objects inside its interest area
		object_appeared = 0x0086, // a static map object entered the client's interest area
		object_vanished = 0x0087, // a known map object left the interest area (objects never move)
		// teleportation: the server warps a player to another map/tile, and streams teleport-tile
		// LOCATIONS into the interest area (server-authoritative; the client only renders/marks them)
		world_warp = 0x0088,            // server: you have been moved to this map + tile (load it, reset)
		teleport_tile_appeared = 0x0089, // a teleport tile entered the client's interest area
		teleport_tile_vanished = 0x008A, // a known teleport tile left the interest area (they never move)
		// combat (client <-> world server)
		attack_request = 0x0090, // client: I am attacking this target (server validates range/cooldown/damage)
		attack_event = 0x0091,   // server: <attacker> swung at <target> for <damage> (drives anim + numbers)
		entity_hp = 0x0092,      // server: this entity's current/max HP changed (the player's bar; creatures later)
		entity_experience = 0x0093, // server: the player's level/experience changed (drives the exp bar + level-ups)
		vitals_update = 0x0094,  // server: the player's stamina + hunger changed (running spends SP, eating restores
		                         // hunger); sent only to the owning client (these pools are private)
		// ground items: streamed into the interest area as a per-tile stack; only the top item is drawn and picked up.
		ground_item_appeared = 0x00A0, // a ground item entered the client's interest area
		ground_item_vanished = 0x00A1, // a known ground item was picked up, despawned, or left the interest area
		pickup_request = 0x00A2,       // client: I am picking up the top item on my tile (server validates owner/range/cap)
		inventory_update = 0x00A3,     // server: the character's full owned-item snapshot (at entry + on any change)
		inventory_move_request = 0x00A4, // client: I dragged an owned item to a new panel position (persist it)
		equip_request = 0x00A5,          // client: equip this owned item to its slot (server resolves the slot + conflicts)
		unequip_request = 0x00A6,        // client: take this equipped item off, back to the bag
		entity_equipment_updated = 0x00A7, // server: a visible player's worn equipment changed (broadcast to observers)
		drop_item_request = 0x00A8,      // client: drop this owned item onto my tile (server validates the per-tile cap)
		item_durability_update = 0x00AB, // server: owned items whose durability changed this tick (row_id + value, coalesced)
		action_notice = 0x00A9,          // server: a brief action-rejection reason for the player (notice_code)
		use_item_request = 0x00AA,       // client: use this owned consumable (server runs its effect, consumes a unit)
		// clock sync: the client asks the world server for its time so the Settings System tab can show it
		server_time_request = 0x00B0,  // client: what is your clock?
		server_time_response = 0x00B1, // server: my current unix time (seconds)
		// death / revive: a killed player stays down (dying animation, immovable) until they choose to revive
		revive_request = 0x00B2,       // client: revive me at my faction-home town spawn (honored only while dead)
		// stat allocation: the client stages point spends locally and submits the whole batch; the server
		// validates against the unspent pool + caps, recomputes vitals, persists, and re-sends the truth.
		allocate_stats_request = 0x00B3, // client: apply this batch of per-stat point spends (from the unspent pool)
		stats_updated = 0x00B4,          // server: authoritative stats + unspent points + recomputed vitals (allocate/level-up)
		// 0x00B5 IS PERMANENTLY DEAD (was recall_request, retired 2026-09-15 - spells.md 4.50 item 6): a stale
		// client's 0x00B5 must land as unknown and be dropped, so the id is never reused.
		entity_status_changed = 0x00B6,  // server: a visible entity's identity or combat stance changed
		stance_change_request = 0x00B7,  // client: I drew or sheathed my weapon (peace/combat pose)
		facing_change_request = 0x00B8,  // client: I turned in place to face this direction
		entity_facing_changed = 0x00B9,  // server: a visible entity turned in place (no step)
		// spells (.claude/design/plans/partial/spells.md 4.32, the frozen wire contract; ids shifted past live messages).
		// 0x00BA IS PERMANENTLY DEAD (was spell_cast_request, retired 2026-09-06): never reuse it.
		spell_cast_begin = 0x00BB,      // server: <caster> started a wind-up (drives the rune circle, cast_ms)
		spell_cast_resolved = 0x00BC,   // server: the cast landed - here is its whole beat schedule
		spell_hit = 0x00BD,             // server: <spell> struck <target> for <amount> (flinch + number)
		spell_learned = 0x00BE,         // server: you acquired a spell (never revokes - spells.md 4.17)
		entity_status_effects = 0x00BF, // server: a visible entity's COMPLETE current status set
		// THE CAST IS TWO STEPS (spells.md 4.32, amended 2026-09-06): arm on select, release on aim. Ids moved off
		// the live cache handshake (0x00C0 / 0x00C1); field layouts are as frozen.
		spell_arm_request = 0x00C3,     // client: I selected this spell - start winding it up (no aim yet)
		spell_release_request = 0x00C4, // client: fire the wound-up spell at this target / tile
		// the cancel (spells.md 4.35): an armed cast ends only when the player moves, cancels or casts. A "these ids
		// are free" note is a dated measurement - re-check the enum before trusting one.
		spell_cancel_request = 0x00C5,  // client: drop whatever I have armed (right-click / any local abandon)
		spell_cast_cancelled = 0x00C6,  // server: <caster>'s armed cast ended without firing - retract the circle
		// persistent ground fields (.claude/design/plans/completed/ground_fields.md 8): streamed per CELL like ground items,
		// so an observer arriving late still sees them.
		ground_field_appeared = 0x00C7, // server: a field cell is burning here - on placement AND on stream-in
		ground_field_vanished = 0x00C8, // server: a known field cell is gone (expired / removed / left the AOI)
		// client cache (.claude/design/plans/partial/cache-system.md): hash-validated once per loading phase; the
		// server may also push a fresh copy when the data is edited.
		cache_sync_request = 0x00C0,  // client: here are the hashes I hold for these resources - what changed?
		cache_sync_response = 0x00C1, // server: per resource, UNCHANGED or the new hash + canonical bytes
		cache_update = 0x00C2,        // server push: this resource changed - here is the new hash + bytes
		cache_update_batch = 0x00C9,  // server push: several resources changed in one sweep (HB-0477)
		cache_ledger_request = 0x00CA, // client: which resources do you serve, and under what hash? (HB-0796)
		cache_ledger = 0x00CB,         // server: every resource id + content hash it serves for the locale (HB-0796)
		// the server-owned sky (.claude/design/decisions/shadows.md): the world clock and each map's weather
		world_clock = 0x00D0, // server: the global day-night time (pushed on entry and every few seconds)
		map_weather = 0x00D1, // server: a map's cloud/precipitation levels (on entry, warp, and change)
		// NPC dialogue (.claude/design/decisions/npc-dialogue.md): id-only messages; the talk tree and its text
		// ride the content cache.
		npc_interact_request = 0x00E0, // client: I clicked this interactable NPC (server validates + rolls a greeting)
		npc_interact_open = 0x00E1,    // server: interaction open - show the offering menu with this rolled greeting
		npc_offering_request = 0x00E2, // client: I picked this offering button (talk -> enter the talk tree)
		npc_talk_state = 0x00E3,       // server: the conversation now stands at this talk node (entry and every branch)
		npc_choice_request = 0x00E4,   // client: I picked this choice inside the current node
		npc_leave_request = 0x00E5,    // client: I pressed Leave / Escape - end the conversation
		npc_interact_end = 0x00E6,     // server: the conversation is over (leave, close action, or force-end)
		// shops (.claude/design/plans/completed/shop-dialog.md): ids and prices only; item data comes from the
		// cache, and item + gold moves ride inventory_update.
		shop_open_request = 0x00E7,    // client: I picked a Shop offering on this NPC - open its shop
		shop_open = 0x00E8,            // server: the shop is open - capabilities + buyable stock + the buy-back pool
		shop_buy_request = 0x00E9,     // client: buy N of this shop ware
		shop_sell_request = 0x00EA,    // client: sell this owned bag item (row_id)
		shop_buyback_request = 0x00EB, // client: buy this buy-back pool row back
		shop_repair_request = 0x00EC,  // client: repair one owned item (row_id), or everything damaged (a flag)
		shop_state = 0x00ED,           // server: the buy-back pool changed (after a sell / buy-back) - the new list
		chat_send_request = 0x00EE,    // client: I said this, on this channel
		chat_message = 0x00EF,         // server: someone said this - to everyone entitled to hear it, sender included
		chat_rejected = 0x00F0,        // server: your line was refused, and why
		debug_kill_request = 0x00F1,   // client: kill me (DEF_CLAUDE_TESTING on BOTH sides; see the struct)
		// resurrection consent + the scan answer (.claude/design/plans/partial/spells.md 4.50 item 8 and 4.60; frozen with
		// the client 2026-09-08).
		resurrect_offer = 0x00F2,  // server -> the DEAD player ALONE: <caster> offers to raise you; answer within
		resurrect_answer = 0x00F3, // client: my answer to the standing offer (yes / no)
		spell_scan_result = 0x00F4, // server -> the CASTER ALONE: this entity's hp and mp, as raw numbers
		// the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 7): a learn answers with
		// spell_learned and the gold debit rides inventory_update.
		spell_shop_open_request = 0x00F5, // client: I picked a Spell Shop offering on this NPC - open its list
		spell_shop_open = 0x00F6,         // server: the spell shop is open - its spells and their prices
		spell_learn_request = 0x00F7,     // client: learn this spell from the open spell shop
		// the world's rules the client mirrors (HB-0311): after world_enter_response, and after a config reload
		// that changes any of them. Id MEASURED free on 2026-10-03.
		world_rules = 0x00F8,
		// click-to-use game objects (HB-0326): id-only messages; which types are clickable rides the
		// gameobject_interactions cache. Ids MEASURED free on 2026-10-03.
		object_interact_request = 0x00F9,     // client: I clicked this streamed object (server validates range + rules)
		object_dialog_open = 0x00FA,          // server: that object's window is open - show this dialog kind
		object_dialog_close_request = 0x00FB, // client: I closed the object's window (Close button / Escape)
		object_dialog_end = 0x00FC,           // server: the object's window is over (closed, out of range, gone, ...)
		// a bow shot's arrival (HB-0375): the damage lands as the arrow does, not on the click. Id MEASURED free on
		// 2026-10-06.
		ranged_impact = 0x00FD, // server: <attacker>'s arrow struck <target> for <damage> (the number + a kill)
		// script text (HB-0395; layouts at the structs). Ids MEASURED free on 2026-10-07. 0x00FF is the last
		// client-facing id below the inter-server block; client-facing ids resume at 0x0200 (entity_motion_bundle).
		entity_subtitle_changed = 0x00FE, // server: one of a visible creature's script subtitle lines changed
		script_text = 0x00FF,             // server: a script's notice (to you alone) or announcement (to everyone)
		// internal login <-> world channel: the WHOLE 0x0100 block is inter-server, and both servers refuse it on
		// a client-facing socket (is_interserver_message below).
		preload_request = 0x0100,
		preload_response = 0x0101,
		preload_cancel = 0x0102,
		// the login server asks whether a character is in the world before deleting it
		character_presence_request = 0x0103,
		character_presence_response = 0x0104,
		// the link's hb_schema identity check (P4, 2026-09-29). Ids MEASURED free on 2026-09-29: 0x0100-0x0104
		// the only ones in this block, and no raw 0x01xx id in client/, server/ or loginserver/.
		interserver_hello = 0x0105,
		interserver_hello_response = 0x0106,
		// --- client-facing again from 0x0200, past the inter-server block ---
		// HB-0399: entity motion, bundled (server -> client). Every remote step, stop and turn rides in it; the old
		// entity_moved / entity_stopped / entity_facing_changed are no longer sent. Layout, all little-endian:
		//   u16 id = 0x0200, u8 count (1..max_motion_bundle_entries = 128), then `count` entries in order:
		//   u8 op, u32 object_id, and for a STEP only: i16 x, i16 y (the destination tile).
		//   op bits 0-1 kind (0 step, 1 stop, 2 turn, 3 reserved), bit 2 running (steps), bits 3-5 direction 0-7
		//   (steps and turns; 0 for a stop), bits 6-7 zero. Entry sizes: step 9, stop 5, turn 5.
		// Apply the entries in order, each exactly as the old message it replaces. Deserialize refuses count 0, count
		// over 128, a reserved kind, bits 6-7 set, and any short or trailing byte.
		// Ordering contract: the server closes an open bundle before queuing ANY other message to that client, and
		// at every send, so the stream order is exactly the order the server produced; only move_confirm,
		// move_reject and server_time_response may overtake an open bundle (they name no other entity).
		entity_motion_bundle = 0x0200,
		// DEBUG aid (HB-0409 test harness): put a status on me or a creature in view. Client -> server, past the
		// inter-server block. DEF_CLAUDE_TESTING only, id and struct both: a release build carries none of it.
#ifdef DEF_CLAUDE_TESTING
		debug_status_request = 0x0201,
#endif
		// HB-0478 chat commands (layouts at the structs). Ids MEASURED free on 2026-10-12.
		chat_command_request = 0x0202, // client: run this command id with these raw arguments
		chat_command_result = 0x0203,  // server -> the CALLER ONLY: how it went (a notice code + raw arguments)
		// HB-0479 GM mode. Id MEASURED free on 2026-10-12.
		entity_gm_mode_changed = 0x0204, // server: a visible player (or you) turned GM mode on or off
		// HB-0489 masteries (layout at the struct). Id MEASURED free on 2026-10-12.
		character_masteries = 0x0205, // server -> the OWNER ONLY: every mastery the character holds, complete
		shop_sell_offers = 0x0206,    // server -> the OWNER ONLY: the open shop's exact offer for every bag item
		// HB-0593 a command argument's dropdown (layouts at the structs). Ids MEASURED free on 2026-10-15.
		chat_value_query = 0x0207,   // client: list the values for this command parameter (a held_item_ref)
		chat_value_options = 0x0208, // server -> the CALLER ONLY: those values
		// HB-0597 dyes (layout at the struct). Id MEASURED free on 2026-10-15.
		use_item_on_item_request = 0x0209, // client: use this owned tool item on that owned target item
		// HB-0562 whispers (layouts at the structs). Ids MEASURED free on 2026-10-15.
		whisper_send_request = 0x020A,   // client: say this privately to the named character
		whisper_message = 0x020B,        // server: a whisper to you, or the echo of one you sent
		whisper_undelivered = 0x020C,    // server -> the SENDER ONLY: your whisper reached nobody, and why
		whisper_presence_query = 0x020D, // client: which of these names are online
		whisper_presence = 0x020E,       // server -> the CALLER ONLY: the online flag per asked name
		// HB-0563 friends and ignores (layouts at the structs). Ids MEASURED free on 2026-10-16.
		social_list = 0x020F,           // server -> the OWNER ONLY: both lists and the owner's visibility, complete
		social_add_request = 0x0210,    // client: add this name to my friends or ignores
		social_remove_request = 0x0211, // client: remove this name from my friends or ignores
		social_result = 0x0212,         // server -> the CALLER ONLY: how an add, remove or visibility change went
		friend_presence = 0x0213,       // server -> one viewer: listed friends whose shown presence changed, bundled
		social_visibility_set = 0x0214, // client: who may see this field (level, map) of mine
		// HB-0605 mail (layouts at the structs). Ids MEASURED free on 2026-10-16.
		mail_inbox_request = 0x0215,  // client: send me my inbox (the mailbox dialog opened, or a refresh)
		mail_inbox = 0x0216,          // server -> the OWNER ONLY: the inbox list, oldest first, at most 100 letters
		mail_open_request = 0x0217,   // client: open this letter (marks it read)
		mail_letter = 0x0218,         // server -> the OWNER ONLY: one letter's body and attachments
		mail_take_request = 0x0219,   // client: take this attachment (or the gold) into my bag
		mail_delete_request = 0x021A, // client: delete this letter (with attachments: it is returned to its sender)
		mail_send_request = 0x021B,   // client: send this letter
		mail_result = 0x021C,         // server -> the CALLER ONLY: how a send, take, delete or open went
		mail_unread = 0x021D,         // server -> the OWNER ONLY: the unread count, at entry and on every change
		// HB-0637 melee resolutions, bundled (layout at swing_resolutions). Id MEASURED free on 2026-10-18.
		swing_resolutions = 0x021E, // server -> observers: how pending melee swings ended (landed/evaded/missed/cancelled)
		// HB-0629 the path choice (layouts at the structs). Ids MEASURED free on 2026-10-18.
		path_choice_request = 0x021F, // client: I choose this path at the open path NPC
		path_choice_result = 0x0220,  // server -> the CALLER ONLY: how the choice went, and the spells it granted
		// HB-0643 (layout at the struct). Id MEASURED free on 2026-10-19.
		spell_grants = 0x0221, // server -> the OWNER ONLY: the complete set of spells worn items grant
		// HB-0645 professions (layouts at the structs). Ids MEASURED free on 2026-10-19.
		profession_skills = 0x0222,          // server -> the OWNER ONLY: every learned profession, complete
		profession_learn_request = 0x0223,   // client: teach me this profession (at the open trainer NPC)
		profession_learn_result = 0x0224,    // server -> the CALLER ONLY: how the learn went
		profession_unlearn_request = 0x0225, // client: forget this profession (its skill is lost)
		profession_unlearn_result = 0x0226,  // server -> the CALLER ONLY: how the unlearn went
		// HB-0660 placeable objects and HB-0661 cooking (layouts at the structs). Ids MEASURED free on 2026-10-19.
		place_gameobject_request = 0x0227,   // client: place my item's object on this tile
		placed_object_lifetimes = 0x0228,    // server -> viewers: remaining life of placed objects, bundled
		cook_request = 0x0229,               // client: cook this recipe N times at the open station
		cook_cancel_request = 0x022A,        // client: stop cooking at this station
		cook_progress = 0x022B,              // server -> the CALLER ONLY: where the cooking stands
		despawn_placed_object_request = 0x022C, // client: my placed object goes (it lingers its 5 s tail)
		gm_teleport_request = 0x022D,           // client: GM click-teleport to this tile on my map (HB-0678)
		gm_teleport_visual = 0x022E,            // server -> observers: a GM stepped from one tile to another (HB-0678)
		// HB-0715 fishing (layouts at the structs). Ids MEASURED free on 2026-10-22; declared outside the Debug-only
		// block below so Debug and Release carry the same ids.
		fishing_cast_request = 0x0230,   // client: cast my rod at this water point
		fishing_strike_request = 0x0231, // client: strike now, aimed at this bobber event
		fishing_cancel_request = 0x0232, // client: reel in my line
		fishing_state = 0x0233,          // server -> the OWNER ONLY: what the line is doing
		fishing_bobbers = 0x0234,        // server -> viewers: other players' bobbers that changed, bundled
		// HB-0732 (layout at the struct). Id MEASURED free on 2026-10-23.
		spell_forgotten = 0x0235, // server -> the OWNER ONLY: a GM /forgetspell took this spell from the book
		// HB-0751 (layout at the struct). Id MEASURED free on 2026-10-27.
		holiday_changed = 0x0236, // server -> every in-world session: the active holiday changed
		// HB-0767 (layout at the struct). Id MEASURED free on 2026-10-28.
		jail_status = 0x0239, // server -> the JAILED PLAYER ALONE: seconds left on the jail lock, or the release countdown (phase byte)
		// HB-0770 (layout at the struct). Id MEASURED free on 2026-10-28.
		combat_stats = 0x023A, // server -> the OWNER ONLY: hit ratio, dodge, defense per location, absorb, block, crit
		// HB-0794 (layouts at the structs). Ids MEASURED free on 2026-10-30.
		statistics_request = 0x023B,  // client: my Statistics tab opened (subscribe 1) or closed (0)
		statistics_snapshot = 0x023C, // server -> the OWNER ONLY: the session's and the lifetime statistics
		// HB-0815 herbalism (layouts at the structs). Ids MEASURED free on 2026-10-31.
		herb_gather_cancel_request = 0x023D, // client: stop my gather (a new world click)
		herb_gather_state = 0x023E,          // server -> the OWNER ONLY: started / gathered / ruined / cancelled
		herb_gather_motions = 0x023F,        // server -> viewers: other players' held pick-up motion, bundled
		// HB-0834 alchemy (layouts at the structs). Ids MEASURED free on 2026-11-02.
		alchemy_open = 0x0240,         // server -> the OWNER ONLY: the bowl use passed its gates; open the dialog
		known_recipes = 0x0241,        // server -> the OWNER ONLY: the complete private recipe book of one profession
		brew_probe_request = 0x0242,   // client: which recipe, if any, do these ingredient types make?
		brew_probe_result = 0x0243,    // server -> the CALLER ONLY: known / maybe / nothing
		brew_request = 0x0244,         // client: brew these slot contents `count` times
		brew_cancel_request = 0x0245,  // client: stop the brew in hand
		brew_progress = 0x0246,        // server -> the CALLER ONLY: started / brewed / ruined / finished / cancelled
		// HB-0857 special abilities (layouts at the structs). Ids MEASURED free on 2026-11-04.
		special_ability_request = 0x0247, // client: switch on my worn item's special ability
		special_ability_state = 0x0248,   // server -> the OWNER ONLY: the worn ability's phase and time left
		// HB-0896 warehouse (layouts at the structs). Ids MEASURED free on 2026-11-08.
		warehouse_open_request = 0x0249,   // client: open the warehouse behind this offering of the NPC I talk to
		warehouse_open = 0x024A,           // server -> the OWNER ONLY: both tabs and their stage tables; open the dialog
		warehouse_store_request = 0x024B,  // client: move this bag item (or part of its stack) into a tab
		warehouse_take_request = 0x024C,   // client: move this warehouse row (or part of it) into the bag
		warehouse_expand_request = 0x024D, // client: buy the next stage of a tab
		warehouse_tab_update = 0x024E,     // server -> the OWNER ONLY: one tab's fresh snapshot after a change
		warehouse_closed = 0x024F,         // server -> the OWNER ONLY: the interaction ended; close the dialog
		// HB-0900 (layout at the struct). Id MEASURED free on 2026-11-08.
		session_ended = 0x0250, // server -> the OWNER ONLY, just before the close: why the world ended this session
		// HB-0844 chat item links (layouts at the structs). Ids MEASURED free on 2026-11-09.
		chat_item_lookup_request = 0x0251, // client: show me the linked copy with this uiid, as it is now
		chat_item_lookup_result = 0x0252,  // server -> the CALLER ONLY: that copy's state, or why not
#ifdef DEF_CLAUDE_TESTING
		// Debug-only id. Every id is explicit, so Release keeps every other id unchanged. Compiled on both sides in
		// Debug builds only.
		agent_flags = 0x022F, // client: this session is an MCP-driven testing agent (HB-0723)
		// HB-0753 teleport override tool (layouts at the structs). Ids MEASURED free on 2026-10-27.
		debug_teleport_query = 0x0237, // client: send me my map's teleport rows and the map list
		debug_teleport_table = 0x0238, // server -> the CALLER ONLY: those rows and maps
#endif
	};

	// The inter-server block: [0x0100, 0x0200). Every id in it travels ONLY on the login <-> world link.
	inline constexpr std::uint16_t interserver_message_id_first = 0x0100;
	inline constexpr std::uint16_t interserver_message_id_end = 0x0200;

	// True for an id in the inter-server block. A client-facing dispatcher refuses such a message outright
	// (logged, never handled), whatever the id's own handler would have done with it.
	[[nodiscard]] constexpr bool is_interserver_message(message_id id)
	{
		const auto raw = static_cast<std::uint16_t>(id);
		return raw >= interserver_message_id_first && raw < interserver_message_id_end;
	}

	// fixed wire widths (also the gameplay caps; the client's textboxes match)
	inline constexpr std::size_t account_name_size = 10;
	inline constexpr std::size_t account_password_size = 10;
	inline constexpr std::size_t account_email_size = 50;
	inline constexpr std::size_t character_name_size = 10;
	// minimum lengths (validated server-side; the client pre-checks with the same values)
	inline constexpr std::size_t account_name_min_size = 3;
	inline constexpr std::size_t account_password_min_size = 4;
	inline constexpr std::size_t character_slot_count = 4;
	inline constexpr std::size_t character_stat_count = 7; // str, vit, dex, int, mag, spi, agi
	// creation: every stat starts at the base floor plus a fixed pool of creation points, validated alike by
	// client and login; the per-level limits are server config streamed by world_rules.
	inline constexpr int character_stat_base = 10;         // floor + starting value of every stat
	inline constexpr int character_creation_points = 10;   // points distributed across stats at creation
	inline constexpr int character_creation_stat_points_max = 4; // most creation points one stat may take (HB-0644)
	inline constexpr int character_creation_stat_max =     // most one stat may hold at creation
		character_stat_base + character_creation_stat_points_max;
	inline constexpr int character_stat_creation_sum =     // total of all stats a valid new character has
		static_cast<int>(character_stat_count) * character_stat_base + character_creation_points;
	// single-use enter-game ticket (lowercase hex, 16 bytes -> 32 chars) binding the world preload to the
	// client's later world connection.
	inline constexpr std::size_t ticket_hex_size = 32;
	// world-server address handed back to the client on a successful enter-game (an IP or
	// host name); fixed-size zero-padded like every other wire string.
	inline constexpr std::size_t host_name_size = 64;
	// map internal name on the wire (lowercase [a-z0-9_], <= 31 chars; matches the .map header).
	inline constexpr std::size_t map_name_size = 32;
	// the inter-server hello's schema identity: SHA-256 of the built hb_schema library as lowercase hex
	// (build/generated/<Configuration>/hb_schema/hb_schema_hash.h).
	inline constexpr std::size_t schema_library_hash_size = 64;

	// One chat message in VISIBLE characters (HB-0481): six lines in the say bubble
	// (.claude/design/plans/completed/chat_system.md). Formatting markers and escapes do not count
	// (game::rich_text::visible_length under typed_syntax); emoji travel as their ASCII ":shortcode:" and count as it.
	inline constexpr std::size_t chat_text_size = 192;
	// The hard byte limit on a chat line's raw text, markers included: twice the visible cap.
	inline constexpr std::size_t chat_wire_text_size = 384;
	// HB-0840: one copy's affix on the wire (item_affixes_contracts.md F.4): u16 affix_id, 0 = none. Affixes are
	// fixed: the affixes cache row names its effect, whose item effects row holds the values; stores and chances
	// never travel.
	struct item_affix_block
	{
		std::uint16_t affix_id = 0;

		[[nodiscard]] bool operator==(const item_affix_block&) const = default;
	};
	inline constexpr std::size_t item_affix_block_wire_size = sizeof(std::uint16_t);
	// inventory_update (HB-0282): u16 id + u16 slot_limit + u16 slots_used + u16 count, then 41 bytes per row: the 31
	// before HB-0840, then the affix block, the i32 unit_value and (HB-0898) the u32 uiid
	inline constexpr std::size_t inventory_update_header_size = 8;
	inline constexpr std::size_t inventory_item_pre_affix_wire_size = 31;
	inline constexpr std::size_t inventory_item_wire_size =
		inventory_item_pre_affix_wire_size + item_affix_block_wire_size + sizeof(std::int32_t) + sizeof(std::uint32_t);
	static_assert(inventory_item_wire_size == 41, "inventory_item is 41 bytes on the wire (HB-0898)");
	// The hard bound: the rows one frame carries. A larger snapshot is refused, never clamped.
	inline constexpr std::size_t max_inventory_items =
		(max_payload_size - inventory_update_header_size) / inventory_item_wire_size;
	static_assert(inventory_update_header_size + max_inventory_items * inventory_item_wire_size <= max_payload_size,
	              "an inventory snapshot at its bound must fit one frame");
	// item_durability_update (HB-0335): u16 id + u16 count, then 10 bytes per entry (u64 row_id, u16 current_durability)
	inline constexpr std::size_t item_durability_update_header_size = 4;
	inline constexpr std::size_t item_durability_entry_wire_size = 10;
	// The hard bound: the entries one frame carries. A larger count is refused, never clamped.
	inline constexpr std::size_t max_item_durability_entries =
		(max_payload_size - item_durability_update_header_size) / item_durability_entry_wire_size;
	static_assert(item_durability_update_header_size + max_item_durability_entries * item_durability_entry_wire_size <=
	                  max_payload_size,
	              "a durability update at its bound must fit one frame");
	// The highest draw layer a row carries (u16 on the wire).
	inline constexpr int inventory_pos_z_max = 0xFFFF;

	// every payload leads with its u16 message id
	inline constexpr std::size_t message_id_size = sizeof(std::uint16_t);

	// Sequential little-endian payload writer: the message id goes first, fields follow
	// in declaration order.
	class payload_writer
	{
	public:
		explicit payload_writer(message_id id);
		// framing-free byte accumulator (NO leading message id) for building cache resource blobs and other
		// sub-payloads; pair it with take_bytes(). The message-id constructor stays the normal message path.
		payload_writer() = default;

		void write_u8(std::uint8_t value);
		void write_u16(std::uint16_t value);
		void write_u32(std::uint32_t value);
		void write_i32(std::int32_t value);
		void write_u64(std::uint64_t value);

		// zero-padded fixed field; over-length input is truncated (caps match gameplay)
		void write_fixed_string(std::string_view text, std::size_t field_size);

		// variable-length string: a u16 byte length then the bytes, no terminator; over-0xffff input is truncated.
		void write_string(std::string_view text);

		// opaque byte blob: a u32 byte length then the bytes. Carries a whole cache resource's canonical bytes
		// inside a message; over-length input is truncated to max_cache_blob_size.
		void write_blob(std::span<const std::uint8_t> bytes);

		[[nodiscard]] message take(delivery_class delivery = delivery_class::reliable_ordered);
		// the accumulated bytes as-is (the framing-free path: build a blob, then hash/ship it)
		[[nodiscard]] std::vector<std::uint8_t> take_bytes();

	private:
		std::vector<std::uint8_t> m_bytes;
	};

	// Sequential reader; any out-of-bounds read marks the payload bad and zero-fills.
	class payload_reader
	{
	public:
		explicit payload_reader(std::span<const std::uint8_t> payload);

		[[nodiscard]] std::uint8_t read_u8();
		[[nodiscard]] std::uint16_t read_u16();
		[[nodiscard]] std::uint32_t read_u32();
		[[nodiscard]] std::int32_t read_i32();
		[[nodiscard]] std::uint64_t read_u64();
		[[nodiscard]] std::string read_fixed_string(std::size_t field_size);
		// reads a u16 length then that many bytes; a length past the payload end marks the reader invalid.
		[[nodiscard]] std::string read_string();
		// reads a u32 length then that many bytes (the write_blob pairing); a length past the payload end or
		// over max_cache_blob_size marks the reader invalid.
		[[nodiscard]] std::vector<std::uint8_t> read_blob();

		[[nodiscard]] bool is_valid() const
		{
			return m_valid;
		}

		// bytes not yet read (0 once a read ran past the end)
		[[nodiscard]] std::size_t remaining() const
		{
			return m_position < m_payload.size() ? m_payload.size() - m_position : 0;
		}

	private:
		std::span<const std::uint8_t> m_payload;
		std::size_t m_position = 0;
		bool m_valid = true;
	};

	// Peeks the leading message id of a received payload (nullopt = too short).
	[[nodiscard]] std::optional<message_id> peek_message_id(const message& received);

	//============================================================================
	// build gate (HB-0573)
	//============================================================================

	// Contract v2: the release seed never crosses the wire. A token proves the sender holds it with a truncated
	// HMAC-SHA256 over (domain tag, Build ID, clock window, the id of the request it rides on).

	// 128 bits: far past guessing within one 60 s window, and half the wire cost of the full digest
	inline constexpr std::size_t build_proof_bytes = 16;
	using build_proof = std::array<std::uint8_t, build_proof_bytes>;

	// Who built this client and its proof: the Build ID as (high << 16) | low, the clock window the proof is for, and
	// the proof. 24 bytes LE, appended LAST on the seven login-server / world-entry requests and both hellos.
	struct client_build_token
	{
		std::uint32_t build_id = 0;
		std::uint32_t window = 0;
		build_proof proof{};

		[[nodiscard]] bool operator==(const client_build_token&) const = default;
	};
	inline constexpr std::size_t client_build_token_size = 24; // u32 + u32 + 16 proof bytes on the wire

	// A proof is good for one minute: long enough for one request round trip, short enough that a captured one dies
	inline constexpr std::int64_t build_proof_window_seconds = 60;
	// One window either side absorbs a request straddling a minute edge and a small clock difference
	inline constexpr std::int64_t build_proof_window_tolerance = 1;
	// Separates this HMAC from any other use of the same key; bump the digit if the message layout ever changes
	inline constexpr std::string_view build_proof_domain_tag = "HB-BUILD-PROOF-1";

	// Release builds enforce the gate; Debug (DEF_CLAUDE_TESTING) admits everyone.
#ifdef DEF_CLAUDE_TESTING
	inline constexpr bool build_gate_enforced = false;
#else
	inline constexpr bool build_gate_enforced = true;
#endif

	// What a token is made with and checked against: a Build ID and the release seed (0 in Debug).
	struct build_identity
	{
		std::uint32_t build_id = 0;
		std::uint64_t seed = 0;
	};

	// This binary's own identity, one way for the client, the servers and the probes.
	[[nodiscard]] build_identity local_build_identity();

	// unix_seconds / build_proof_window_seconds, from the local clock.
	[[nodiscard]] std::uint32_t current_build_window();

	// The first build_proof_bytes of HMAC-SHA256(key = seed LE, domain tag || build_id LE || window LE || id LE).
	[[nodiscard]] build_proof compute_build_proof(std::uint64_t seed, std::uint32_t build_id, std::uint32_t window,
	                                              message_id request);

	[[nodiscard]] client_build_token make_build_token(const build_identity& identity, std::uint32_t window,
	                                                  message_id request);

	// The client's helper: this binary's token for `request`, at the local window plus `window_offset` (the
	// session's server_window - local window, learned from a clock_skew reply; 0 until then).
	[[nodiscard]] client_build_token make_build_token(message_id request, std::int32_t window_offset = 0);

	// Which check a token failed. absent / build_differs / proof_differs answer build_mismatch, window_skew answers
	// clock_skew.
	enum class build_check_result : std::uint8_t
	{
		admitted,
		absent,
		build_differs,
		window_skew,
		proof_differs,
	};

	struct build_check
	{
		build_check_result result = build_check_result::admitted;
		std::int64_t window_delta = 0; // their window - ours; 0 when no token was read

		[[nodiscard]] bool admitted() const { return result == build_check_result::admitted; }
		[[nodiscard]] bool clock_skew() const { return result == build_check_result::window_skew; }
	};

	// The gate, in its fixed order: absent or another Build ID, then the window, then a constant-time proof compare
	// for THEIR window and `request`. Admits everything when not enforced.
	[[nodiscard]] build_check check_build_token(const std::optional<client_build_token>& theirs, message_id request,
	                                            const build_identity& ours, std::uint32_t our_window, bool enforced);

	// For the warning log: which check failed, the window delta, and THEIR Build ID only when it differs - never a
	// seed or a proof.
	[[nodiscard]] std::string describe_build_refusal(const std::optional<client_build_token>& theirs,
	                                                 const build_check& check);

	// HB-0573: refusal warnings are the one log line an unauthenticated peer can force, so they are capped: this many
	// per interval, the rest counted and reported once by the first refusal of the next interval.
	inline constexpr std::uint32_t refusal_log_max_per_interval = 5;
	inline constexpr double refusal_log_interval_seconds = 60.0;

	class refusal_log_limiter
	{
	public:
		struct verdict
		{
			bool log = false;                // write this refusal's own line
			std::uint32_t suppressed = 0;    // refusals dropped since the last report (nonzero only with log)
		};

		[[nodiscard]] verdict note(double now_seconds)
		{
			verdict result;
			if (!m_started || now_seconds - m_interval_start >= refusal_log_interval_seconds)
			{
				m_started = true;
				m_interval_start = now_seconds;
				m_logged = 0;
				result.suppressed = m_suppressed;
				m_suppressed = 0;
			}
			if (m_logged < refusal_log_max_per_interval)
			{
				++m_logged;
				result.log = true;
				return result;
			}
			++m_suppressed;
			return result;
		}

	private:
		bool m_started = false;
		double m_interval_start = 0.0;
		std::uint32_t m_logged = 0;
		std::uint32_t m_suppressed = 0;
	};

	//============================================================================
	// account creation (the first protocol slice)
	//============================================================================

	struct account_create_request
	{
		static constexpr message_id id = message_id::account_create_request;

		std::string name;     // <= account_name_size
		std::string password; // <= account_password_size (hashed server-side, never stored)
		std::string email;    // <= account_email_size
		std::optional<client_build_token> build; // HB-0573: appended last; empty from a legacy client

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<account_create_request> deserialize(const message& received);
	};

	enum class account_create_result : std::uint8_t
	{
		ok = 0,
		name_taken = 1,
		invalid_input = 2,
		server_error = 3,
		build_mismatch = 4, // HB-0573: the client's build is not admitted
		clock_skew = 5, // HB-0573 v2: the token's window is too far from ours; the reply carries ours
	};

	struct account_create_response
	{
		static constexpr message_id id = message_id::account_create_response;

		account_create_result result = account_create_result::server_error;
		// HB-0573 v2: our clock window, on the wire (trailing) only with clock_skew; 0 otherwise
		std::uint32_t server_window = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<account_create_response> deserialize(const message& received);
	};

	//============================================================================
	// login and the character list
	//============================================================================

	// One worn equipment piece, enough to draw the overlay - VISUAL only (no row_id, position or text). Rides on
	// entity_appeared / entity_equipment_updated and on character_summary.
	struct worn_item
	{
		std::uint16_t display_id = 0;
		std::uint8_t equip_position = 0; // hb::shared::game::equip_position (1..12; 0 = none)
		std::uint16_t color_id = 0;      // HB-0475: items.color_id, the piece's tint (appearance_colors usage item); 0 = none
	};
	// upper bound on the worn pieces carried in one message - one per equip_position slot, with headroom. The
	// count rides the wire as a u8; both the writer and reader clamp to this.
	inline constexpr std::size_t max_worn_items = 16;

	// one character as the select screen needs it, dressed, with the RAW internal name of its map
	struct character_summary
	{
		std::string name; // <= character_name_size
		hb::shared::game::appearance look{};
		std::uint16_t level = 1;
		std::vector<worn_item> worn;   // equipped pieces, for the dressed slot-doll
		std::string map_name;          // raw internal map id the character last stood on (e.g. "aresdencity")
	};

	// A character-creation archetype preset from the archetype_presets cache resource; the name is INTERNAL and
	// localized client-side as 'archetype.<name>.name'.
	struct archetype_preset
	{
		std::string name; // internal name (e.g. "warrior"); localized client-side via the loc_archetype cache
		std::array<std::uint16_t, character_stat_count> stats{}; // str, vit, dex, int, mag, spi, agi
	};
	// upper bound on the presets carried in one cache blob (well above the five authored today); the count
	// rides as a u8 and both sides clamp to it.
	inline constexpr std::size_t max_archetype_presets = 32;

	struct login_request
	{
		static constexpr message_id id = message_id::login_request;

		std::string name;     // <= account_name_size
		std::string password; // <= account_password_size
		std::optional<client_build_token> build; // HB-0573
		// HB-0886: the machine fingerprint block (machine_profile.h), after the build token and only with one. A
		// short, unknown-version or malformed block reads as absent; the rest of the request still reads.
		std::optional<machine_profile> profile;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<login_request> deserialize(const message& received);
	};

	enum class login_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		server_error = 2,
		build_mismatch = 3, // HB-0573
		clock_skew = 4, // HB-0573 v2: the token's window is too far from ours; the reply carries ours
		account_suspended = 5, // HB-0886: a temporary ban; the reply carries its end
		account_banned = 6,    // HB-0886: a permanent or machine ban (they read alike)
		machine_profile_missing = 7, // HB-0886: no readable fingerprint, or too few strong parts (Release)
	};

	// The trailing field after the character list is chosen BY RESULT (HB-0886): clock_skew -> u32 server_window,
	// ok -> u64 ledger_id, account_suspended -> i64 suspended_until, anything else -> nothing.
	struct login_response
	{
		static constexpr message_id id = message_id::login_response;

		login_result result = login_result::server_error;
		// HB-0573 v2: our clock window, on the wire (trailing) only with clock_skew; 0 otherwise
		std::uint32_t server_window = 0;
		// HB-0886: this login's connection ledger row, only with ok; the client returns it on enter_game_request
		std::uint64_t ledger_id = 0;
		// HB-0886: the temporary ban's end, Unix seconds UTC, only with account_suspended
		std::int64_t suspended_until = 0;
		std::vector<character_summary> characters; // <= character_slot_count

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<login_response> deserialize(const message& received);
	};

	//============================================================================
	// character creation
	//============================================================================

	// the client sends optimistically and assumes success; the server validates
	// everything and rejects with a reason when the claim is invalid
	struct character_create_request
	{
		static constexpr message_id id = message_id::character_create_request;

		std::string account;  // <= account_name_size (re-authenticated per request)
		std::string password; // <= account_password_size
		std::string name;     // <= character_name_size
		hb::shared::game::appearance look{};
		std::array<std::uint8_t, character_stat_count> stats{}; // str, vit, dex, int, mag, spi, agi
		std::optional<client_build_token> build; // HB-0573: appended last

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_create_request> deserialize(const message& received);
	};

	enum class character_create_result : std::uint8_t
	{
		ok = 0,
		name_taken = 1,
		invalid_input = 2,
		account_full = 3,
		bad_credentials = 4,
		server_error = 5,
		build_mismatch = 6, // HB-0573
		clock_skew = 7, // HB-0573 v2: the token's window is too far from ours; the reply carries ours
	};

	struct character_create_response
	{
		static constexpr message_id id = message_id::character_create_response;

		character_create_result result = character_create_result::server_error;
		// HB-0573 v2: our clock window, on the wire (trailing) only with clock_skew; 0 otherwise
		std::uint32_t server_window = 0;
		std::vector<character_summary> characters; // the refreshed list on success

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_create_response> deserialize(const message& received);
	};

	//============================================================================
	// password change
	//============================================================================

	struct change_password_request
	{
		static constexpr message_id id = message_id::change_password_request;

		std::string account;      // <= account_name_size
		std::string old_password; // <= account_password_size
		std::string new_password; // <= account_password_size
		std::optional<client_build_token> build; // HB-0573: appended last

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<change_password_request> deserialize(const message& received);
	};

	enum class change_password_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		invalid_input = 2,
		server_error = 3,
		build_mismatch = 4, // HB-0573
		clock_skew = 5, // HB-0573 v2: the token's window is too far from ours; the reply carries ours
	};

	struct change_password_response
	{
		static constexpr message_id id = message_id::change_password_response;

		change_password_result result = change_password_result::server_error;
		// HB-0573 v2: our clock window, on the wire (trailing) only with clock_skew; 0 otherwise
		std::uint32_t server_window = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<change_password_response> deserialize(const message& received);
	};

	//============================================================================
	// character deletion (cascades through everything the character owns)
	//============================================================================

	struct delete_character_request
	{
		static constexpr message_id id = message_id::delete_character_request;

		std::string account;  // <= account_name_size
		std::string password; // <= account_password_size
		std::string name;     // <= character_name_size
		std::optional<client_build_token> build; // HB-0573: appended last

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<delete_character_request> deserialize(const message& received);
	};

	enum class delete_character_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		not_found = 2,
		server_error = 3,
		build_mismatch = 4, // HB-0573
		clock_skew = 5, // HB-0573 v2: the token's window is too far from ours; the reply carries ours
	};

	struct delete_character_response
	{
		static constexpr message_id id = message_id::delete_character_response;

		delete_character_result result = delete_character_result::server_error;
		// HB-0573 v2: our clock window, on the wire (trailing) only with clock_skew; 0 otherwise
		std::uint32_t server_window = 0;
		std::vector<character_summary> characters; // the refreshed list

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<delete_character_response> deserialize(const message& received);
	};

	//============================================================================
	// enter game (client asks the login server to hand it to the world)
	//============================================================================

	struct enter_game_request
	{
		static constexpr message_id id = message_id::enter_game_request;

		std::string account;   // <= account_name_size (re-authenticated)
		std::string password;  // <= account_password_size
		std::string character; // <= character_name_size (must be owned by the account)
		std::optional<client_build_token> build; // HB-0573
		// HB-0886: the ledger_id the login reply carried, after the build token and only with one
		std::optional<std::uint64_t> ledger_id;
		// HB-0900: u8 after ledger_id (only with one; absent = false): log out this account's character in the world
		// first. Any value but 0 / 1 refuses the request.
		bool force_logout = false;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<enter_game_request> deserialize(const message& received);
	};

	// enter_game_request.force_logout on the wire (HB-0900): the only two values a reader accepts.
	inline constexpr std::uint8_t enter_force_logout_off = 0;
	inline constexpr std::uint8_t enter_force_logout_on = 1;

	enum class enter_game_result : std::uint8_t
	{
		ok = 0,
		bad_credentials = 1,
		not_owner = 2,        // the account does not own a character by that name
		position_invalid = 3, // the world rejected the stored spawn position
		world_full = 4,
		// HB-0900: a character of this account is in the world (a reservation does not count); the reply names it
		already_in_game = 5,
		world_unavailable = 6, // the world server did not answer in time
		server_error = 7,
		build_mismatch = 8, // HB-0573
		clock_skew = 9, // HB-0573 v2: the token's window is too far from ours; the reply carries ours
		account_suspended = 10, // HB-0886: a temporary ban; the reply carries its end
		account_banned = 11,    // HB-0886: a permanent or machine ban (they read alike)
	};

	// On ok the client leaves the login server and presents ticket at world_host:world_port; on failure the
	// host/port/ticket fields are unused. The trailing field is chosen BY RESULT (HB-0886): clock_skew -> u32
	// server_window, account_suspended -> i64 suspended_until, already_in_game -> fixed in_use_character (HB-0900),
	// anything else -> nothing.
	struct enter_game_response
	{
		static constexpr message_id id = message_id::enter_game_response;

		enter_game_result result = enter_game_result::server_error;
		// HB-0573 v2: our clock window, on the wire (trailing) only with clock_skew; 0 otherwise
		std::uint32_t server_window = 0;
		// HB-0886: the temporary ban's end, Unix seconds UTC, only with account_suspended
		std::int64_t suspended_until = 0;
		// HB-0900: the account's character in the world, RAW as stored, only with already_in_game
		std::string in_use_character; // <= character_name_size
		std::string world_host; // <= host_name_size
		std::uint16_t world_port = 0;
		std::string ticket;     // ticket_hex_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<enter_game_response> deserialize(const message& received);
	};

	//============================================================================
	// world entry (client connects to the world server and claims its ticket)
	//============================================================================

	struct world_enter_request
	{
		static constexpr message_id id = message_id::world_enter_request;

		std::string character; // <= character_name_size (must match the reserved entry)
		std::string ticket;    // ticket_hex_size (single-use, from the enter-game response)
		std::optional<client_build_token> build; // HB-0573: appended last

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_enter_request> deserialize(const message& received);
	};

	enum class world_enter_result : std::uint8_t
	{
		ok = 0,
		bad_ticket = 1,   // no matching reservation (wrong/expired/already-claimed ticket)
		server_error = 2,
		build_mismatch = 3, // HB-0573
		clock_skew = 4, // HB-0573 v2: the token's window is too far from ours; the reply carries ours
	};

	// The world-entry blob: the spawned character's server-assigned object id, where it is, and
	// what it looks like - enough for the client to render and place it.
	struct world_enter_response
	{
		static constexpr message_id id = message_id::world_enter_response;

		world_enter_result result = world_enter_result::server_error;
		// HB-0573 v2: our clock window, on the wire (trailing) only with clock_skew; 0 otherwise
		std::uint32_t server_window = 0;
		std::uint32_t object_id = 0;
		std::string map_name; // <= map_name_size
		std::int32_t x = 0;
		std::int32_t y = 0;
		std::uint8_t direction = 0;
		hb::shared::game::appearance look{};
		std::string name; // <= character_name_size
		std::uint16_t level = 1;
		// experience into the current level and what the next one requires (0 at the cap); the client draws the bar
		// as experience / experience_next.
		std::uint64_t experience = 0;
		std::uint64_t experience_next = 0;
		// the player's seven primary stats in canonical order (str, vit, dex, int, mag, spi, agi). The client
		// displays these on the Character sheet; it never derives vitals from them (the server owns that math).
		std::array<std::uint16_t, character_stat_count> stats{};
		// points earned but not yet spent (level-ups grant them; a fresh character has 0). The Level-Up
		// allocate dialog spends from this pool and submits a batch; the server re-sends the reconciled total.
		std::uint16_t unspent_stat_points = 0;
		// the spawned character's vital pools (current + max) and hunger. current == max on entry (no combat
		// yet); the client draws these as the bottom-left bars and updates them as combat/regen messages arrive.
		std::int32_t hp = 0;
		std::int32_t max_hp = 0;
		std::int32_t mp = 0;
		std::int32_t max_mp = 0;
		std::int32_t sp = 0;
		std::int32_t max_sp = 0;
		std::int32_t hunger = 0;
		std::int32_t max_hunger = 0;
		// the rules (swing, reach, caps, sheet maths) follow in world_rules, right after this response
		// the player's own identity (team + PvP state). The client uses these to compute the relationship to
		// other entities (cursor/nameplate). Default traveler/civilian/innocent until factions are assignable.
		std::uint8_t faction = 0;       // hb::shared::game::faction (0 = traveler)
		std::uint8_t engagement = 0;    // hb::shared::game::engagement (0 = civilian)
		std::int32_t criminal_count = 0; // > 0 = flagged (red)
		std::uint8_t damage_allowed = 1; // 0 = this whole map is a no-combat safe zone (client suppresses the
		                                 // attack cursor; the server is the authority that no-ops the damage)
		// APPENDED (HB-0424): critical strikes held now and the most the level allows (floor(level / 10)).
		std::uint8_t critical_strikes = 0;
		std::uint8_t max_critical_strikes = 0;
		// APPENDED (HB-0629, then HB-0633), optional on read: an older server leaves both 0. The character's
		// archetype, then its stable database id (the client keys per-character bookkeeping by it; 0 = unknown).
		std::uint8_t archetype_id = 0;
		std::uint32_t character_id = 0;
		// APPENDED (HB-0751), the LAST field (after server_window), optional on read: hb::shared::game::holiday active
		// now; the client re-skins the indoor floors. An older server leaves it 0 (none).
		std::uint8_t holiday = 0;
		// APPENDED (HB-0752), the LAST field, optional on read: the map whose .map file holds this map's tiles (maps that
		// share one layout). Fixed map_name_size; empty = the map's own file (same as map_name).
		std::string layout_name; // <= map_name_size
		// APPENDED (HB-0757), the LAST field, after layout_name, optional on read (absent = 0): the map's OWN hb_world id (never
		// the layout's), the key of its rows in the map_tile_flags cache.
		std::uint32_t map_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_enter_response> deserialize(const message& received);
	};

	// Server -> the jailed player ALONE (HB-0767): the jail lock's remaining time, whole seconds rounded up so a live
	// sentence never reads 0. Sent when the lock starts, at world entry with a restored lock, again when a prisoner
	// found off the jail map is returned to it, as {5, releasing} when the sentence ends, and as {0, 0} (hide) once the
	// player is warped home. The client counts down from the last value and draws it over its
	// own head; every message resyncs. Body: u32 remaining_seconds, u8 phase. phase 0 = locked (remaining_seconds is the
	// sentence left; {0, 0} hides the label), 1 = releasing (the sentence is over; the server warps the player to their
	// home town when remaining_seconds, the 5 s countdown, runs out).
	struct jail_status
	{
		static constexpr message_id id = message_id::jail_status;

		static constexpr std::uint8_t phase_locked = 0;
		static constexpr std::uint8_t phase_releasing = 1;

		std::uint32_t remaining_seconds = 0;
		std::uint8_t phase = phase_locked;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<jail_status> deserialize(const message& received);
	};

	// Server -> the OWNER ONLY (HB-0770): the character's physical combat totals, as the server resolves a blow with
	// them; the character window shows them and computes none. Sent after world entry and whenever one moves (equip,
	// unequip, a break, a weapon or shield mastery step, stat allocation, a level, a status on or off, a config reload),
	// at most once per tick. Layout (24 bytes, little-endian): u16 hit_ratio, u16 dodge, u16 x5 defense (body, legs,
	// arms, head, shield: game::hit_location order), u8 physical_absorb_pct, u8 block_chance_pct, u16 critical_flat,
	// u16 critical_damage_pct, u16 defense_average, u8 defense_roll_min_pct, u8 defense_flat_cap_pct. Deserialize refuses any short or trailing byte.
	struct combat_stats
	{
		static constexpr message_id id = message_id::combat_stats;

		std::uint16_t hit_ratio = 0; // a basic swing with the worn weapon (no dash or critical bonus)
		std::uint16_t dodge = 0;     // facing the attacker (halved from behind)
		// the flat cut when each location is struck: base + the shield share, defense effects applied
		std::array<std::uint16_t, hb::shared::game::hit_location_count> defense{};
		std::uint8_t physical_absorb_pct = 0;  // item + status, capped
		std::uint8_t block_chance_pct = 0;     // at the current Shield mastery, bonuses applied, capped; 0 = no shield
		std::uint16_t critical_flat = 0;       // max(flat_min, level / flat_level_divisor)
		std::uint16_t critical_damage_pct = 0; // worn critical_damage_bonus total
		// The flat cut is rolled: defense[] is the top of the roll, defense_average the expected cut per landed hit
		// (location-weighted mean of the roll's midpoints, damage cap ignored), the pcts the live settings.
		std::uint16_t defense_average = 0;
		std::uint8_t defense_roll_min_pct = 0; // the roll's floor as a % of the cut
		std::uint8_t defense_flat_cap_pct = 0; // the most of a blow's damage the flat cut may take

		[[nodiscard]] bool operator==(const combat_stats&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<combat_stats> deserialize(const message& received);
	};

	// HB-0794: the player statistics on the wire. Ids are hb::shared::game::statistic / statistic_table; zero values
	// are never sent. A block: u8 stat_count, {u8 id, u64 value}..., u8 table_count, {u8 table_id, u16 row_count,
	// {u32 key, u64 value}...}... (little-endian). A table keeps its highest-valued rows past the row cap.
	inline constexpr std::size_t max_statistics_stats_per_block = 64;
	inline constexpr std::size_t max_statistics_tables_per_block = 9;
	inline constexpr std::size_t max_statistics_rows_per_table = 200;
	inline constexpr std::size_t statistics_count_wire_size = 1;        // the u8 stat_count and table_count
	inline constexpr std::size_t statistics_stat_wire_size = 9;         // u8 id + u64 value
	inline constexpr std::size_t statistics_table_header_wire_size = 3; // u8 table_id + u16 row_count
	inline constexpr std::size_t statistics_row_wire_size = 12;         // u32 key + u64 value
	inline constexpr std::size_t statistics_blocks_per_snapshot = 2;    // the session, then the lifetime
	inline constexpr std::size_t statistics_block_max_wire_size =
		statistics_count_wire_size + max_statistics_stats_per_block * statistics_stat_wire_size +
		statistics_count_wire_size +
		max_statistics_tables_per_block *
			(statistics_table_header_wire_size + max_statistics_rows_per_table * statistics_row_wire_size);
	static_assert(message_id_size + statistics_blocks_per_snapshot * statistics_block_max_wire_size <= max_payload_size,
	              "a statistics snapshot of two full blocks must fit one frame");
	static_assert(max_statistics_stats_per_block <= std::numeric_limits<std::uint8_t>::max() &&
	                  max_statistics_tables_per_block <= std::numeric_limits<std::uint8_t>::max() &&
	                  max_statistics_rows_per_table <= std::numeric_limits<std::uint16_t>::max(),
	              "the caps must fit the block's u8 and u16 counts");
	static_assert(hb::shared::game::statistic_slots - 1 <= max_statistics_stats_per_block &&
	                  hb::shared::game::statistic_table_slots - 1 <= max_statistics_tables_per_block,
	              "every statistic id and table id must fit a block's caps");

	struct statistics_stat_entry
	{
		std::uint8_t id = 0; // hb::shared::game::statistic
		std::uint64_t value = 0;

		[[nodiscard]] bool operator==(const statistics_stat_entry&) const = default;
	};

	struct statistics_row
	{
		std::uint32_t key = 0; // what the table's key names (a creature, item, spell or map id)
		std::uint64_t value = 0;

		[[nodiscard]] bool operator==(const statistics_row&) const = default;
	};

	struct statistics_table_entry
	{
		std::uint8_t table_id = 0; // hb::shared::game::statistic_table
		std::vector<statistics_row> rows;

		[[nodiscard]] bool operator==(const statistics_table_entry&) const = default;
	};

	struct statistics_block
	{
		std::vector<statistics_stat_entry> stats;
		std::vector<statistics_table_entry> tables;

		[[nodiscard]] bool operator==(const statistics_block&) const = default;
	};

	// Client -> server (HB-0794): the Statistics tab opened (subscribe 1: send now, then pushes while it stays open) or
	// closed (0). Layout: u8 subscribe. The server refuses any other value.
	struct statistics_request
	{
		static constexpr message_id id = message_id::statistics_request;

		static constexpr std::uint8_t unsubscribe_value = 0;
		static constexpr std::uint8_t subscribe_value = 1;

		std::uint8_t subscribe = subscribe_value;

		[[nodiscard]] bool operator==(const statistics_request&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<statistics_request> deserialize(const message& received);
	};

	// Server -> the OWNER ONLY (HB-0794): the current session's statistics, then the lifetime's, as they stand now
	// (written plus not yet written). Layout: block session, block lifetime (statistics_block above); the session block
	// is empty when no session is open. Deserialize refuses a count over a cap, a short body and trailing bytes.
	struct statistics_snapshot
	{
		static constexpr message_id id = message_id::statistics_snapshot;

		statistics_block session;
		statistics_block lifetime;

		[[nodiscard]] bool operator==(const statistics_snapshot&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<statistics_snapshot> deserialize(const message& received);
	};

	// Server -> every in-world session (HB-0751): the active holiday changed (date rollover or the GM /holiday). Layout:
	// u8 holiday (hb::shared::game::holiday; 0 = none). Deserialize refuses a short body and trailing bytes.
	struct holiday_changed
	{
		static constexpr message_id id = message_id::holiday_changed;

		std::uint8_t holiday = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<holiday_changed> deserialize(const message& received);
	};

	// Server -> client: the world's rules the client mirrors (HB-0311), always a full snapshot. Sent right after a
	// successful world_enter_response and again after every config reload that changes one of them. Fractions
	// travel as per-mille (1000 = 1.0); the server prices shops with the same per-mille values it sends.
	// stat_total_max is not a setting: min(7 x 10 + 10 + points_per_level x (max_level - 1), 7 x stat_cap_per).
	struct world_rules
	{
		static constexpr message_id id = message_id::world_rules;

		std::int32_t stat_cap_per = 0;                  // the most one stat may hold
		std::int32_t stat_total_max = 0;                // the most the seven stats can sum to (derived, see below)
		std::int32_t attack_swing_ms = 0;               // one melee swing, and the least time between two
		std::int32_t crit_attack_range = 0;             // a critical's reach in tiles (Chebyshev); a basic hit reaches 1
		std::int32_t hand_damage_floor = 0;             // the least a bare-hand blow deals, HP
		std::int32_t hand_str_per_damage_side = 0;      // bare hands roll one die of full STR / this sides
		std::int32_t str_damage_ppm_per_point = 0;      // melee damage per STR point, parts per million (2000 = +0.2%)
		// (HB-0770: defense_k / defense_cap_per_mille removed; combat_stats carries the defensive totals)
		std::int32_t shop_repair_rate_per_mille = 0;    // a full repair costs the sell price times this, 500 = 0.5
		// a bow shot's farthest reach in tiles (Euclidean), inside the shared attack circle (game/attack_reach.h)
		std::int32_t ranged_max_range_tiles = 0;
		// HB-0568: 1 = no spell's INT requirement gates learning or casting (combat.spells.ignore_int_requirement)
		std::uint8_t spell_int_requirement_ignored = 0;
		// APPENDED (HB-0775): bow bonus at the AGI cap, 1000 = +100% (combat.agi_damage_bonus_max), and how much
		// slower a melee swing is at its equip minimum, whole percent (combat.full_swing.slowest_pct)
		std::int32_t agi_damage_bonus_per_mille = 0;
		std::uint8_t full_swing_slowest_pct = 0;
		// APPENDED (HB-0840): the shortest full swing or shot Agile's haste reaches (combat.attack_swing_floor_ms)
		std::uint16_t attack_swing_floor_ms = 0;
		// APPENDED (HB-0840 G.5): a weapon poison's tick interval (combat.weapon_poison_tick_ms); 0 = an older server
		std::uint32_t weapon_poison_tick_ms = 0;

		[[nodiscard]] bool operator==(const world_rules&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_rules> deserialize(const message& received);
	};

	//============================================================================
	// in-world movement (client <-> world server)
	//============================================================================

	// The client predicts each one-tile step; the server checks origin, adjacency, standability and pace, then
	// confirms or rejects. sequence matches the answer to its step.
	struct move_request
	{
		static constexpr message_id id = message_id::move_request;

		std::uint16_t sequence = 0; // client step counter
		std::int16_t from_x = 0;    // tile the step starts on (server checks it matches its record)
		std::int16_t from_y = 0;
		std::int16_t to_x = 0;      // destination tile (must be an adjacent, standable tile)
		std::int16_t to_y = 0;
		std::uint8_t direction = 0; // facing for the step (0-7)
		std::uint8_t running = 0;   // 0 = walk, 1 = run (sets the speed the server times against)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<move_request> deserialize(const message& received);
	};

	// The step identified by sequence was accepted; the client's prediction stands and it can retire that
	// in-flight step. (Position is implied - the client already moved there.)
	struct move_confirm
	{
		static constexpr message_id id = message_id::move_confirm;

		std::uint16_t sequence = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<move_confirm> deserialize(const message& received);
	};

	// WHY a step was refused. ONLY blocked_entity and blocked_terrain authorize a client re-path; every other
	// value is an authority correction the client accepts, unspecified included.
	enum class move_reject_reason : std::uint8_t
	{
		unspecified = 0,     // not classified - treat as an authority correction
		blocked_entity = 1,  // another entity holds the destination tile (the tile race) - re-path around it
		blocked_terrain = 2, // the destination is not walkable - re-path
		bad_origin = 3,      // the claimed origin disagreed with ours - accept and re-plan from the snap
		too_fast = 4,        // the step arrived before the movement cooldown elapsed - accept, do not re-path
		immobile = 5,        // this state forbids movement at all (dead, teleport pending)
		out_of_range = 6,    // the destination is not adjacent to the origin, or is off-map
		staggered = 7,       // a hit's flinch is still playing - accept, do not re-path; unlike immobile it
		                     // expires on its own, so a client may retry
		bad_facing = 8,      // the claimed facing does not match the claimed step - a MALFORMED request, not a
		                     // world state. Never a re-path (there is nothing to route around); the client
		                     // adopts the authoritative facing carried in the reject.
		map_unavailable = 9, // the session names a map this server does not hold - a server-side state fault.
		                     // Never a re-path: a retry would fail identically.
		action_recovery = 10, // a swing or cast recovery hold is still running - accept, do not re-path; it
		                      // expires on its own, so a client may retry after the hold
	};

	// The step identified by sequence was refused (bad origin, blocked/occupied destination, too fast).
	// The client snaps to the authoritative tile/facing carried here and re-plans from there.
	struct move_reject
	{
		static constexpr message_id id = message_id::move_reject;

		std::uint16_t sequence = 0;
		std::int16_t x = 0;         // authoritative tile to snap back to
		std::int16_t y = 0;
		std::uint8_t direction = 0; // authoritative facing
		move_reject_reason reason = move_reject_reason::unspecified; // whether the client may re-path

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<move_reject> deserialize(const message& received);
	};

	// Clock sync + latency probe: the server echoes client_token so the client can match the reply and time the
	// round trip. Stateless.
	struct server_time_request
	{
		static constexpr message_id id = message_id::server_time_request;

		std::uint32_t client_token = 0; // opaque; echoed back to match the reply + measure the round-trip

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<server_time_request> deserialize(const message& received);
	};

	struct server_time_response
	{
		static constexpr message_id id = message_id::server_time_response;

		std::uint64_t unix_seconds = 0; // server clock, seconds since the unix epoch (UTC)
		std::uint32_t client_token = 0; // the request's token, echoed verbatim (round-trip measurement)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<server_time_response> deserialize(const message& received);
	};

	// Server -> client: day-night t (0 = midnight, 32768 ~ noon, in 1/65535 steps) and each phase's real length.
	// A periodic RESYNC: the client advances t locally at the phase rate (shared/game/day_cycle.h); 0 = wait.
	struct world_clock
	{
		static constexpr message_id id = message_id::world_clock;

		std::uint16_t time_scaled = 0;   // t in 1/65535 steps
		std::uint16_t day_seconds = 0;   // real seconds the DAY phase takes end to end
		std::uint16_t night_seconds = 0; // real seconds the NIGHT phase takes end to end

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_clock> deserialize(const message& received);
	};

	// Server -> client: a map's sky levels, 0..255 each (the server sim slides them gradually - the
	// client renders them directly). map_name lets the client drop a stale push racing a warp.
	struct map_weather
	{
		static constexpr message_id id = message_id::map_weather;

		std::string map_name;
		std::uint8_t clouds = 0;  // 0 = clear .. 255 = dense cover
		std::uint8_t weather = 0; // 0 = dry .. 255 = thunderstorm
		// HB-0905: appended; absent from an older server (both stay 0)
		std::uint8_t snow_depth = 0; // 0 = bare .. 255 = the deepest (the server's 0..1 depth x 255, rounded)
		std::uint8_t snow_falls = 0; // 1 = precipitation falls as snow this season, 0 = rain

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<map_weather> deserialize(const message& received);
	};

	// Client -> server: the dead player asks to be revived at their faction-home town spawn. No payload - the
	// server knows which session sent it and ignores the request unless that session is actually dead.
	struct revive_request
	{
		static constexpr message_id id = message_id::revive_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<revive_request> deserialize(const message& received);
	};

	// The Level-Up dialog submits one batch of signed per-stat spends; the server applies it all-or-nothing
	// (negatives rejected today) and answers with stats_updated.
	struct allocate_stats_request
	{
		static constexpr message_id id = message_id::allocate_stats_request;

		std::array<std::int16_t, character_stat_count> deltas{}; // per-stat point spends, canonical order

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<allocate_stats_request> deserialize(const message& received);
	};

	// The authoritative progression state after a level-up or an allocate attempt; the client replaces its copy
	// wholesale. A bigger max does not top up the current pools.
	struct stats_updated
	{
		static constexpr message_id id = message_id::stats_updated;

		std::array<std::uint16_t, character_stat_count> stats{}; // canonical order (str, vit, dex, int, mag, spi, agi)
		std::uint16_t unspent_stat_points = 0;
		std::int32_t hp = 0;
		std::int32_t max_hp = 0;
		std::int32_t mp = 0;
		std::int32_t max_mp = 0;
		std::int32_t sp = 0;
		std::int32_t max_sp = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<stats_updated> deserialize(const message& received);
	};

	//============================================================================
	// NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md)
	//============================================================================
	// ids only: the tree and its localized text reach the client through the content cache

	// Client -> server: open an interaction with this NPC (sent when the player clicks an interactable NPC
	// and is within npc_interaction_range_tiles; the server re-validates everything).
	struct npc_interact_request
	{
		static constexpr message_id id = message_id::npc_interact_request;

		std::uint32_t npc_ucid = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_interact_request> deserialize(const message& received);
	};

	// Server -> client: the interaction is open - show the offering menu with this server-rolled greeting.
	struct npc_interact_open
	{
		static constexpr message_id id = message_id::npc_interact_open;

		std::uint32_t npc_ucid = 0;
		std::uint32_t greeting_id = 0; // npc_greetings.id (the client resolves its text via the cache)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_interact_open> deserialize(const message& received);
	};

	// Client -> server: the player picked one of the NPC's offering buttons.
	struct npc_offering_request
	{
		static constexpr message_id id = message_id::npc_offering_request;

		std::uint32_t npc_ucid = 0;
		std::uint32_t offering_id = 0; // npc_offerings.id (must belong to this NPC)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_offering_request> deserialize(const message& received);
	};

	// Server -> client: the conversation now stands at this talk node (on entering the talk tree and on
	// every accepted branch).
	struct npc_talk_state
	{
		static constexpr message_id id = message_id::npc_talk_state;

		std::uint32_t npc_ucid = 0;
		std::uint32_t node_id = 0; // npc_talk_nodes.id

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_talk_state> deserialize(const message& received);
	};

	// Client -> server: the player picked a choice inside the current talk node.
	struct npc_choice_request
	{
		static constexpr message_id id = message_id::npc_choice_request;

		std::uint32_t npc_ucid = 0;
		std::uint32_t choice_id = 0; // npc_talk_choices.id (must belong to the current node)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_choice_request> deserialize(const message& received);
	};

	// Client -> server: the player pressed Leave (or Escape) - end the conversation.
	struct npc_leave_request
	{
		static constexpr message_id id = message_id::npc_leave_request;

		std::uint32_t npc_ucid = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_leave_request> deserialize(const message& received);
	};

	// Server -> client: the conversation is over (an acknowledged leave, a close-action choice, or a server
	// force-end: the player moved out of range, entered combat, warped, or the NPC died).
	struct npc_interact_end
	{
		static constexpr message_id id = message_id::npc_interact_end;

		std::uint32_t npc_ucid = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<npc_interact_end> deserialize(const message& received);
	};

	//============================================================================
	// shops (.claude/design/plans/completed/shop-dialog.md)
	//============================================================================
	// A shop opens inside the NPC interaction, so its range and auto-end rules apply; ids and prices only, and
	// only the buy-back pool has its own refresh (shop_state).

	// upper bound on the buyable wares one shop_open carries (a u16 count; both sides clamp to it)
	inline constexpr std::size_t max_shop_stock = 64;
	// upper bound on the buy-back rows carried (a u8 count); the world config's shop.buyback_pool_max tops out here
	// (HB-0537), so the pool always fits.
	inline constexpr std::size_t max_shop_sold = 16;

	// one buyable ware of an open shop: which item, and the authoritative unit price the server will charge
	// (its shop_item_costs rows, HB-0521; a listing with none is never loaded).
	// upper bound on the non-gold costs one listing carries (a u8 count; HB-0506)
	inline constexpr std::size_t max_shop_costs = 4;

	// one non-gold part of a listing's price: amount x a currency item (hb_world shop_item_costs, HB-0506)
	struct shop_cost_row
	{
		std::uint32_t currency_item_id = 0;
		std::uint32_t amount = 0;
	};

	// buy_price is the listing's GOLD part (0 = no gold); costs are the other currencies, each per unit.
	struct shop_stock_row
	{
		std::uint32_t item_id = 0;
		std::int32_t buy_price = 0;
		std::vector<shop_cost_row> costs; // <= max_shop_costs
	};

	// one buy-back pool row: the durable id the client hands back, what was sold and what the shop paid; newest first
	struct shop_sold_row
	{
		std::uint64_t buyback_id = 0;
		std::uint32_t item_id = 0;
		std::uint32_t quantity = 1;
		std::int32_t sale_value = 0;
		item_affix_block affix{}; // APPENDED (HB-0840): the sold copy's affix, so a buy-back row names and tips it
		std::uint32_t uiid = 0;   // APPENDED (HB-0898): the sold copy's item_provenance.uiid; 0 = a stack
	};
	// One shop_sold_row on the wire: u64 buyback_id, u32 item_id, u32 quantity, i32 sale_value, the affix block, u32 uiid.
	inline constexpr std::size_t shop_sold_row_wire_size =
		sizeof(std::uint64_t) + 3 * sizeof(std::uint32_t) + item_affix_block_wire_size + sizeof(std::uint32_t);
	static_assert(shop_sold_row_wire_size == 26, "shop_sold_row is 26 bytes on the wire (HB-0898)");

	// Client -> server: open the shop behind this NPC's Shop offering; separate from npc_offering_request so the
	// talk path stays talk-only.
	struct shop_open_request
	{
		static constexpr message_id id = message_id::shop_open_request;

		std::uint32_t npc_ucid = 0;
		std::uint32_t offering_id = 0; // npc_offerings.id (kind = shop; its shop_id names the shop)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_open_request> deserialize(const message& received);
	};

	// Server -> client: the shop is open - its capability flags (which tabs to show), the buyable stock,
	// and the character's current buy-back pool.
	struct shop_open
	{
		static constexpr message_id id = message_id::shop_open;

		std::uint32_t npc_ucid = 0;
		std::uint32_t shop_id = 0;
		std::uint8_t can_buy = 0;
		std::uint8_t can_sell = 0;
		std::uint8_t can_repair = 0;
		std::vector<shop_stock_row> stock; // <= max_shop_stock, in the shop's authored order
		std::vector<shop_sold_row> sold;   // <= max_shop_sold, newest first

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_open> deserialize(const message& received);
	};

	// Client -> server: buy `quantity` of a ware from the open shop. Carries the item id (not a list index)
	// so a concurrent stock edit can never buy the wrong item.
	struct shop_buy_request
	{
		static constexpr message_id id = message_id::shop_buy_request;

		std::uint32_t npc_ucid = 0;
		std::uint32_t item_id = 0;
		std::uint32_t quantity = 1;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_buy_request> deserialize(const message& received);
	};

	// Client -> server: sell some (or all) of one owned bag item to the open shop.
	struct shop_sell_request
	{
		static constexpr message_id id = message_id::shop_sell_request;

		std::uint32_t npc_ucid = 0;
		std::uint64_t row_id = 0;     // hb_player player_items.id of the item to sell
		std::uint32_t quantity = 0; // how many of the stack to sell; 0 (or over the stack) = the whole stack

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_sell_request> deserialize(const message& received);
	};

	// Client -> server: buy a buy-back pool row back (at the shared marked-up price).
	struct shop_buyback_request
	{
		static constexpr message_id id = message_id::shop_buyback_request;

		std::uint32_t npc_ucid = 0;
		std::uint64_t buyback_id = 0; // hb_gamedata buyback_history.id (from shop_open / shop_state)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_buyback_request> deserialize(const message& received);
	};

	// Client -> server: repair one owned item (row_id), or - with repair_all set - every damaged item the
	// character owns (row_id ignored). Only a can_repair shop honours this.
	struct shop_repair_request
	{
		static constexpr message_id id = message_id::shop_repair_request;

		std::uint32_t npc_ucid = 0;
		std::uint64_t row_id = 0;      // the item to repair (0 with repair_all)
		std::uint8_t repair_all = 0; // 1 = repair everything damaged, charge the summed cost

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_repair_request> deserialize(const message& received);
	};

	// Server -> client: the buy-back pool changed (a sell tracked a row, a buy-back consumed one) - here is
	// the new list. Gold + item changes ride the inventory_update that accompanies it.
	struct shop_state
	{
		static constexpr message_id id = message_id::shop_state;

		std::uint32_t npc_ucid = 0;
		std::vector<shop_sold_row> sold; // <= max_shop_sold, newest first

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_state> deserialize(const message& received);
	};

	// shop_sell_offers (HB-0588): u16 id + u32 npc_ucid + u16 count, then 13 bytes per row (u64 row_id, i32 unit_offer,
	// u8 sellable)
	inline constexpr std::size_t shop_sell_offers_header_size = 8;
	inline constexpr std::size_t shop_sell_offer_wire_size = 13;
	// One row per bag item, so the bag's own frame bound caps the list.
	inline constexpr std::size_t max_shop_sell_offers = max_inventory_items;
	static_assert(shop_sell_offers_header_size + max_shop_sell_offers * shop_sell_offer_wire_size <= max_payload_size,
	              "a full bag's sell offers must fit one frame");

	// One bag item's offer at the open shop: the exact gold paid PER UNIT after tax (a sale of N pays unit_offer x N).
	struct shop_sell_offer_row
	{
		std::uint64_t row_id = 0;
		std::int32_t unit_offer = 0; // 0 when not sellable
		std::uint8_t sellable = 0;   // 0 = this shop will not buy it (currency, unsellable, broken, or worthless here)

		[[nodiscard]] bool operator==(const shop_sell_offer_row&) const = default;
	};

	// Server -> owner ONLY (HB-0588): the open shop's offer for EVERY bag item, complete - sent after shop_open and
	// after each inventory or durability update while the shop is open. A row_id absent from the list has no offer.
	// Deserialize refuses a count over max_shop_sell_offers (never clamped).
	struct shop_sell_offers
	{
		static constexpr message_id id = message_id::shop_sell_offers;

		std::uint32_t npc_ucid = 0;
		std::vector<shop_sell_offer_row> offers; // <= max_shop_sell_offers

		[[nodiscard]] bool fits() const
		{
			return offers.size() <= max_shop_sell_offers;
		}
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<shop_sell_offers> deserialize(const message& received);
	};
	//============================================================================
	// the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 7; frozen with the client 2026-09-15)
	//============================================================================
	// A spell shop opens inside the NPC interaction like an item shop; ids and prices only. Payload bytes are
	// pinned by world_runtime::self_test_spell_shop_wire.

	// upper bound on the rows one spell_shop_open carries (a u16 count; both sides clamp to it)
	inline constexpr std::size_t max_spell_shop_rows = 128;
	// the price a spell_shop_row carries for a spell that is not for sale (spells.buyable = 0)
	inline constexpr std::int32_t spell_shop_price_not_for_sale = -1;

	// Client -> server: open the spell shop behind this NPC's Spell Shop offering (shaped like shop_open_request)
	struct spell_shop_open_request
	{
		static constexpr message_id id = message_id::spell_shop_open_request;

		std::uint32_t npc_ucid = 0;
		std::uint32_t offering_id = 0; // npc_offerings.id (kind = spell_shop; its spell_shop_id names the spell shop)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_shop_open_request> deserialize(const message& received);
	};

	// one listed spell of an open spell shop: which spell, and the authoritative price the server will charge
	// (spells.learn_cost). -1 = NOT FOR SALE (spells.buyable = 0) - the draw_gold_price convention; 0 = free.
	struct spell_shop_row
	{
		std::uint16_t spell_id = 0;
		std::int32_t price = 0;
	};

	// Server -> client: the spell shop is open - every spell it lists, in the shop's authored sort_order.
	struct spell_shop_open
	{
		static constexpr message_id id = message_id::spell_shop_open;

		std::uint32_t npc_ucid = 0;
		std::uint32_t spell_shop_id = 0;   // hb_world spell_shops.id
		std::vector<spell_shop_row> spells; // <= max_spell_shop_rows, u16 count, 6 bytes each

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_shop_open> deserialize(const message& received);
	};

	// Client -> server: learn this spell (by id, never a list index) from the open spell shop; answered by
	// spell_learned.
	struct spell_learn_request
	{
		static constexpr message_id id = message_id::spell_learn_request;

		std::uint32_t npc_ucid = 0;
		std::uint16_t spell_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_learn_request> deserialize(const message& received);
	};

	//============================================================================
	// chat (.claude/design/plans/completed/chat_system.md)
	//============================================================================

	// Which channel a line belongs to - it decides both who receives it and where it is drawn: faction in the
	// top-left log, say over the speaker's head.
	enum class chat_channel : std::uint8_t
	{
		say = 0,     // everyone who can SEE the speaker, whatever their faction
		faction = 1, // the speaker's faction, plus travelers (who read both and may not send)
		whisper = 2, // HB-0562: one named character; travels only as whisper_* messages, never chat_send_request
	};

	// Client -> server: I said this. The client waits for the broadcast rather than drawing its own line; the
	// leading '!' becomes `channel`, and a traveler's faction line is dropped.
	struct chat_send_request
	{
		static constexpr message_id id = message_id::chat_send_request;

		chat_channel channel = chat_channel::say;
		std::string text; // <= chat_text_size, ASCII; variable-length on the wire, not a padded field

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_send_request> deserialize(const message& received);
	};

	// Why a line was refused. The client mirrors most rules, but a rule on one side only must never fail silently.
	enum class chat_reject : std::uint8_t
	{
		rate_limited = 0,   // the token bucket refused it
		dead = 1,           // the dead speak on neither channel
		no_faction = 2,     // a traveler on the faction channel: they read both and speak on neither
		too_long = 3,       // over chat_text_size
		empty = 4,          // nothing but whitespace
		not_printable = 5,  // a byte outside 0x20-0x7E
		bad_channel = 6,    // a channel value that is neither say nor faction (whisper has its own message)
		command_as_chat = 7, // a line starting with '/': commands travel as chat_command_request, never as chat
	};

	// HB-0478: the wire code of a chat_command_result. The client renders lang.json chatcmd.notice.<code>. A command
	// is NEVER reported as refused: above the caller's role it is unknown_command, byte for byte as a command that
	// does not exist, and a parameter above the role counts as absent. Never renumber a value.
	enum class chat_command_notice : std::uint16_t
	{
		ok = 0,
		unknown_command = 1,
		missing_argument = 2,
		bad_value = 3,
		too_many_arguments = 4,
		rate_limited = 5,
		command_failed = 6,
	};

	// Client -> server: run this command. The client resolved the invoker to its id from the chat_commands cache; an
	// invoker it does not know is answered locally and never sent. Layout: u16 command_id, u16 request_id,
	// u8 arg_count (<= max_arguments), then per argument u8 length + bytes. The whole payload stays within chat_text_size bytes
	// of arguments; deserialize refuses more arguments, or trailing bytes.
	struct chat_command_request
	{
		static constexpr message_id id = message_id::chat_command_request;
		static constexpr std::size_t max_arguments = 8;
		static constexpr std::size_t max_argument_size = 0xFF; // a u8 length

		std::uint16_t command_id = 0;
		std::uint16_t request_id = 0; // client-chosen, echoed in the result
		std::vector<std::string> arguments;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_command_request> deserialize(const message& received);
	};

	// Server -> the CALLER ONLY: the outcome. Layout: u16 command_id, u16 request_id (the request's), u16 code (chat_command_notice), u8 arg_count
	// (<= max_arguments), then per argument u8 length + bytes. Arguments are raw values, never localized; they fill
	// {0}..{3} of the notice template.
	struct chat_command_result
	{
		static constexpr message_id id = message_id::chat_command_result;
		static constexpr std::size_t max_arguments = 5; // a text key + up to four values (HB-0477 /reload partial)
		static constexpr std::size_t max_argument_size = 0xFF;

		std::uint16_t command_id = 0;
		std::uint16_t request_id = 0;
		chat_command_notice code = chat_command_notice::ok;
		std::vector<std::string> arguments;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_command_result> deserialize(const message& received);
	};

	// HB-0593, client -> server: the values a held_item_ref parameter may take - the items the named player holds.
	// Layout: u16 command_id, u8 position, u16 query_id, u8 name length (1..character_name_size) + name bytes;
	// deserialize refuses another length or trailing bytes.
	struct chat_value_query
	{
		static constexpr message_id id = message_id::chat_value_query;

		std::uint16_t command_id = 0;
		std::uint8_t position = 0;   // the held_item_ref parameter's position
		std::uint16_t query_id = 0;  // client-chosen, echoed in chat_value_options
		std::string player_name;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_value_query> deserialize(const message& received);
	};

	// Why a chat_value_options list is empty. denied covers every refusal (no such command, a parameter that is not
	// held_item_ref, a role too low), so a refusal never shows what exists. Never renumber a value.
	enum class chat_value_status : std::uint8_t
	{
		ok = 0,
		player_not_found = 1, // nobody of that name is in the world
		denied = 2,
	};

	// chat_value_entry.flags bits
	inline constexpr std::uint8_t chat_value_flag_worn = 0x01; // at least one row of it is worn

	// One distinct item the player holds: its definition id, the quantity summed over its rows, and flags. HB-0840:
	// rows group by (item_id, affix_id), so an affixed copy lists apart from a plain one.
	struct chat_value_entry
	{
		std::uint32_t item_id = 0;
		std::uint32_t quantity = 0;
		std::uint8_t flags = 0;
		std::uint16_t affix_id = 0; // APPENDED (HB-0840): 0 = no affix

		[[nodiscard]] bool operator==(const chat_value_entry&) const = default;
	};

	// chat_value_options: u16 id + u16 query_id + u8 status + u16 count, then 11 bytes per entry (HB-0840: + u16
	// affix_id)
	inline constexpr std::size_t chat_value_options_header_size = 7;
	inline constexpr std::size_t chat_value_entry_wire_size = 11;
	// One entry per distinct item held, so the inventory's own bound caps the list.
	inline constexpr std::size_t max_chat_value_entries = max_inventory_items;
	static_assert(chat_value_options_header_size + max_chat_value_entries * chat_value_entry_wire_size <=
	                  max_payload_size,
	              "a full inventory's value list must fit one frame");

	// HB-0593, server -> the CALLER ONLY: the answer to a chat_value_query. Layout: u16 query_id, u8 status
	// (chat_value_status), u16 count (<= max_chat_value_entries), then count x {u32 item_id, u32 quantity, u8 flags}.
	// Deserialize refuses a count over the bound or trailing bytes.
	struct chat_value_options
	{
		static constexpr message_id id = message_id::chat_value_options;

		std::uint16_t query_id = 0;
		chat_value_status status = chat_value_status::ok;
		std::vector<chat_value_entry> entries; // <= max_chat_value_entries

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_value_options> deserialize(const message& received);
	};

	// Server -> the SPEAKER ONLY: the line you just sent was not delivered, and this is why. Never
	// broadcast - nobody else needs to know, and a refusal is not content.
	struct chat_rejected
	{
		static constexpr message_id id = message_id::chat_rejected;

		chat_reject reason = chat_reject::rate_limited;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_rejected> deserialize(const message& received);
	};

	// --- whispers (HB-0562) ---

	// Client -> server: say this to one named character. Layout: fixed character_name_size target, then the text as a
	// u16-length string under the chat caps (chat_text_size visible, chat_wire_text_size bytes), checked by the server.
	struct whisper_send_request
	{
		static constexpr message_id id = message_id::whisper_send_request;

		std::string target_name; // <= character_name_size
		std::string text;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<whisper_send_request> deserialize(const message& received);
	};

	// whisper_message.direction
	enum class whisper_direction : std::uint8_t
	{
		received = 0, // someone whispered you; the correspondent is the sender
		sent = 1,     // the echo of your own whisper; the correspondent is the recipient
	};

	// Server -> client: delivered to the recipient (received) and echoed to the sender (sent). Layout: u8 direction,
	// fixed character_name_size correspondent, u8 correspondent side, u8 correspondent gm, u16-length text.
	struct whisper_message
	{
		static constexpr message_id id = message_id::whisper_message;

		whisper_direction direction = whisper_direction::received;
		std::string correspondent_name;      // RAW, never localized
		std::uint8_t correspondent_side = 0; // hb::shared::game::faction as a plain value
		std::uint8_t correspondent_gm = 0;   // gm_mode_none / gm_mode_gm / gm_mode_bot when the line was sent
		std::string text;                    // shortcodes unresolved

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<whisper_message> deserialize(const message& received);
	};

	// Why a whisper reached nobody. An ignoring recipient reads as not_online, so ignoring is never revealed.
	// Never renumber a value.
	enum class whisper_undelivered_reason : std::uint8_t
	{
		not_online = 0,
		no_such_character = 1,
		to_self = 2,
	};

	// Server -> the SENDER ONLY. Layout: fixed character_name_size target (as the sender wrote it), u8 reason.
	struct whisper_undelivered
	{
		static constexpr message_id id = message_id::whisper_undelivered;

		std::string target_name;
		whisper_undelivered_reason reason = whisper_undelivered_reason::not_online;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<whisper_undelivered> deserialize(const message& received);
	};

	// The most names one presence query may ask about (a u8 count on the wire).
	inline constexpr std::size_t max_whisper_presence_names = 32;

	// Client -> server: are these characters online? Layout: u8 count (<= max_whisper_presence_names), then count
	// fixed character_name_size names. Deserialize refuses a larger count or trailing bytes.
	struct whisper_presence_query
	{
		static constexpr message_id id = message_id::whisper_presence_query;

		std::vector<std::string> names;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<whisper_presence_query> deserialize(const message& received);
	};

	struct whisper_presence_entry
	{
		std::string name;
		std::uint8_t online = 0; // 0 or 1; an ignoring character reads 0

		[[nodiscard]] bool operator==(const whisper_presence_entry&) const = default;
	};

	// Server -> the CALLER ONLY. Layout: u8 count (<= max_whisper_presence_names), then per entry the fixed
	// character_name_size name and a u8 online flag. Deserialize refuses a larger count or trailing bytes.
	struct whisper_presence
	{
		static constexpr message_id id = message_id::whisper_presence;

		std::vector<whisper_presence_entry> entries;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<whisper_presence> deserialize(const message& received);
	};

	// --- chat item links (HB-0844; the token is shared/game/chat_item_link.h) ---

	// Client -> server: the hovered link's copy. Layout: u32 uiid (6 bytes with the id); trailing bytes are refused.
	struct chat_item_lookup_request
	{
		static constexpr message_id id = message_id::chat_item_lookup_request;

		std::uint32_t uiid = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_item_lookup_request> deserialize(const message& received);
	};

	// How a lookup went. Never renumber a value.
	enum class chat_item_lookup_status : std::uint8_t
	{
		ok = 0,           // the owner holds the copy (bag or worn): live state online, the stored row offline
		gone = 1,         // the owner no longer holds it (sold, destroyed, dropped, traded, stored), online or not
		unavailable = 2,  // the copy is held by an item verdict, or the offline owner's row could not be read
		not_seen = 3,     // the asker was never delivered that link (or it fell out of their record)
		rate_limited = 4, // over the lookup rate; ask again shortly
	};

	// Server -> the CALLER ONLY. Layout: u32 uiid (the request's), u8 status, u32 item_id, u16 affix_id, u16 color_id,
	// u16 current_durability, u16 max_durability, i32 unit_value, u8 is_soulbound: 24 bytes with the id. Every item
	// field is 0 unless status is ok; they mean what the same inventory_item fields mean.
	struct chat_item_lookup_result
	{
		static constexpr message_id id = message_id::chat_item_lookup_result;

		std::uint32_t uiid = 0;
		chat_item_lookup_status status = chat_item_lookup_status::not_seen;
		std::uint32_t item_id = 0;
		std::uint16_t affix_id = 0;
		std::uint16_t color_id = 0;
		std::uint16_t current_durability = 0;
		std::uint16_t max_durability = 0;
		std::int32_t unit_value = 0;
		std::uint8_t is_soulbound = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_item_lookup_result> deserialize(const message& received);
	};
	inline constexpr std::size_t chat_item_lookup_request_wire_size = message_id_size + sizeof(std::uint32_t);
	// id, uiid, status, item_id, affix_id, color_id, current_durability, max_durability, unit_value, is_soulbound
	inline constexpr std::size_t chat_item_lookup_result_wire_size =
		message_id_size + sizeof(std::uint32_t) + sizeof(std::uint8_t) + sizeof(std::uint32_t) + sizeof(std::uint16_t) +
		sizeof(std::uint16_t) + sizeof(std::uint16_t) + sizeof(std::uint16_t) + sizeof(std::int32_t) +
		sizeof(std::uint8_t);

	// --- friends and ignores (HB-0563) ---

	// The most entries each list may hold; the server refuses an add past it (list_full).
	inline constexpr std::size_t max_social_friends = 50;
	inline constexpr std::size_t max_social_ignores = 50;
	// A withheld level travels as 0 (no character is level 0) and a withheld or offline map as an empty name.
	inline constexpr std::uint16_t social_hidden_level = 0;

	// Which list a request or result is about. Never renumber a value.
	enum class social_kind : std::uint8_t
	{
		friends = 0,
		ignores = 1,
	};

	// What a social_result answers. Never renumber a value.
	enum class social_operation : std::uint8_t
	{
		add = 0,
		remove = 1,
		set_visibility = 2,
	};

	// Why a social request went the way it did. Never renumber a value.
	enum class social_reason : std::uint8_t
	{
		ok = 0,
		no_such_character = 1,
		already_listed = 2,
		not_listed = 3,
		list_full = 4,
		self = 5,          // a character cannot list itself
		other_faction = 6, // friends are same-faction only
		traveler = 7,      // a traveler has no friends list
		bad_value = 8,     // a visibility field or value outside its enum
		try_again = 9,     // the server could not check the name just now; nothing changed
	};

	// Who may see one field of a character's presence. Stored in hb_player.characters (level_visibility,
	// map_visibility) with the same values. Never renumber a value.
	enum class social_visibility : std::uint8_t
	{
		hidden = 0,       // nobody
		added = 1,        // only characters on MY friends list (the default)
		anyone = 2,       // every same-faction character who lists me
	};
	inline constexpr social_visibility social_visibility_default = social_visibility::added;

	// The presence fields a character can withhold, each with its own social_visibility. Never renumber a value.
	enum class social_visibility_field : std::uint8_t
	{
		level = 0,
		map = 1,
	};
	inline constexpr std::size_t social_visibility_field_count = 2;

	// One friend as a viewer may see them: offline or ignoring reads online 0, hidden level, empty map.
	struct friend_presence_entry
	{
		std::string name;      // <= character_name_size, the friend's own spelling
		std::uint8_t online = 0;
		std::uint16_t level = social_hidden_level;
		std::string map_name;  // <= map_name_size, the RAW internal map name; empty = withheld or offline

		[[nodiscard]] bool operator==(const friend_presence_entry&) const = default;
	};
	// name + online + level + map
	inline constexpr std::size_t friend_presence_entry_wire_size =
		character_name_size + sizeof(std::uint8_t) + sizeof(std::uint16_t) + map_name_size;

	// Server -> the OWNER ONLY, at world entry and after every change to either list or the visibility. Layout:
	// u8 field count (== social_visibility_field_count), that many u8 social_visibility (indexed by
	// social_visibility_field); u8 friend count (<= max_social_friends), per friend a friend_presence_entry (fixed
	// name, u8 online, u16 level, fixed map_name_size map); u8 ignore count (<= max_social_ignores), per ignore a
	// fixed character_name_size name. A traveler's friend count is always 0. Deserialize refuses a wrong field count,
	// a count over its cap, an out-of-range visibility or trailing bytes.
	struct social_list
	{
		static constexpr message_id id = message_id::social_list;

		std::array<social_visibility, social_visibility_field_count> visibility{social_visibility_default,
		                                                                         social_visibility_default};
		std::vector<friend_presence_entry> friends;
		std::vector<std::string> ignores;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<social_list> deserialize(const message& received);
	};

	// Client -> server. Layout: u8 social_kind, fixed character_name_size name. Deserialize refuses an unknown kind or
	// trailing bytes.
	struct social_add_request
	{
		static constexpr message_id id = message_id::social_add_request;

		social_kind kind = social_kind::friends;
		std::string name;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<social_add_request> deserialize(const message& received);
	};

	// Client -> server. Layout as social_add_request.
	struct social_remove_request
	{
		static constexpr message_id id = message_id::social_remove_request;

		social_kind kind = social_kind::friends;
		std::string name;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<social_remove_request> deserialize(const message& received);
	};

	// Server -> the CALLER ONLY. Layout: u8 social_kind, u8 social_operation, u8 social_reason, fixed
	// character_name_size name (as the caller wrote it; empty for set_visibility, whose kind is friends and ignored).
	// An ok add or remove is followed by a fresh social_list. Deserialize refuses an unknown kind or operation or trailing
	// bytes; the reason passes unchecked so a client can fall back on one newer than it knows.
	struct social_result
	{
		static constexpr message_id id = message_id::social_result;

		social_kind kind = social_kind::friends;
		social_operation operation = social_operation::add;
		social_reason reason = social_reason::ok;
		std::string name;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<social_result> deserialize(const message& received);
	};

	// Server -> one viewer, at most once per sim tick: every listed friend whose shown presence changed (entered,
	// left, changed map, levelled, or changed what the viewer may see). Layout: u8 count (1..max_social_friends),
	// then count friend_presence_entry. Deserialize refuses a larger count or trailing bytes.
	struct friend_presence
	{
		static constexpr message_id id = message_id::friend_presence;

		std::vector<friend_presence_entry> entries;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<friend_presence> deserialize(const message& received);
	};

	// Client -> server: who may see one field of my presence. Layout: u8 field, u8 value, both RAW (the server
	// validates them against social_visibility_field and social_visibility and answers bad_value). Deserialize refuses
	// trailing bytes. Any the server's bucket drops earn one social_list at the next sim tick, so the client snaps back.
	struct social_visibility_set
	{
		static constexpr message_id id = message_id::social_visibility_set;

		std::uint8_t field = 0;
		std::uint8_t value = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<social_visibility_set> deserialize(const message& received);
	};

	// DEBUG aid: kill the character I am playing (DEF_CLAUDE_TESTING on both sides; the id stays unconditional).
	// No payload: the server kills through kill_player, so death arrives by the real route.
	struct debug_kill_request
	{
		static constexpr message_id id = message_id::debug_kill_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<debug_kill_request> deserialize(const message& received);
	};

#ifdef DEF_CLAUDE_TESTING
	// DEBUG aid (HB-0409): apply a status to the requester, or to a creature in the requester's view. Only the
	// agent bridge's set_status sends it. The server applies it through its ordinary status path, so the status
	// reaches every observer by the real messages.
	struct debug_status_request
	{
		static constexpr message_id id = message_id::debug_status_request;
		static constexpr std::uint32_t target_self = 0; // target_object_id: the requester's own character

		std::uint16_t status_effect_id = 0; // a hb_world status_effects id
		std::uint32_t duration_ms = 0;      // 0 = until cleared (or death)
		std::uint32_t target_object_id = target_self;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<debug_status_request> deserialize(const message& received);
	};
#endif // DEF_CLAUDE_TESTING

	// Server -> client: someone said this, to everyone entitled to hear it, the speaker included. speaker_id may
	// be unknown to the receiver (no bubble then); speaker_side tags a traveler's two faction channels.
	struct chat_message
	{
		static constexpr message_id id = message_id::chat_message;

		std::uint32_t speaker_id = 0; // entity id, or 0 when the speaker is not a visible entity
		std::string speaker_name;     // <= character_name_size, RAW (server-authored, never localized)
		chat_channel channel = chat_channel::say;
		std::uint8_t speaker_side = 0; // hb::shared::game::faction, as a plain value (0 = traveler)
		std::string text;              // <= chat_text_size, ASCII, shortcodes unresolved
		std::uint8_t speaker_gm = 0;   // APPENDED (HB-0479): gm_mode_none / gm_mode_gm / gm_mode_bot (HB-0723): the speaker's announced mode as the line was sent

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<chat_message> deserialize(const message& received);
	};

	//============================================================================
	// client cache (.claude/design/plans/partial/cache-system.md)
	//============================================================================

	// the only locale today (the client sends it in every cache_sync_request; the server pushes it). enUS is
	// the authoring default; multi-locale is a later slice that keys the loc_* resources per locale.
	inline constexpr std::string_view cache_default_locale = "enUS";
	// a single resource's canonical bytes are length-prefixed by a u32; this bounds one blob well above any
	// real content size (all localized text for a namespace is a few KB) while capping a malformed length.
	inline constexpr std::size_t max_cache_blob_size = 1u << 20; // 1 MiB
	// A cache blob's u16 ROW count caps it at this many rows (distinct from a string's u16 byte cap); clamped on
	// both sides.
	inline constexpr std::size_t max_cache_rows = 0xffff;
	// the most pieces one item set may name (a u8 count on the wire)
	inline constexpr std::size_t max_item_set_pieces = 0xff;

	// Every *_cache_row below links into the world server: widening one is a packet-contract change - append at the
	// row's end, or rewrite and redeploy both exes together (.claude/design/decisions/wire-protocol.md sect. 3).

	// The server-authored static resources the cache delivers. The u16 id is STABLE; whether one is a per-locale
	// localization slice is is_localized_cache_resource's explicit list, never its id range.
	enum class cache_resource : std::uint16_t
	{
		archetype_presets = 1, // structure: creation presets (code + seven stats) - char-select phase
		items = 2,             // structure: the item_effects rows, then the item definitions - world-enter phase
		creatures = 3,         // structure: creature templates (display_id + internal_name) - world-enter phase
		npc_dialogue = 4,      // structure: NPC offerings + greetings + talk tree - world-enter phase
		spells = 5,            // structure: spell definitions (display + gates + tooltip numbers) - world-enter
		status_effects = 6,    // structure: the status catalog (aura art + the numbers a status moves) - world-enter
		object_footprints = 7, // structure: the tiles each object type blocks (HB-0321) - world-enter
		gameobject_interactions = 8, // structure: the click-to-use object types (range + action) - world-enter
		loc_archetype = 10,    // strings: 'archetype.*' names - char-select phase
		loc_item = 11,         // strings: 'item.*' names + descriptions - world-enter phase
		loc_effect = 12,       // strings: 'effect.*' description templates - world-enter phase
		loc_map = 13,          // strings: 'map.*' names - world-enter phase
		loc_creature = 14,     // strings: 'creature.*' names + '.role' titles - world-enter phase
		loc_dialogue = 15,     // strings: 'dialogue.*' bodies + labels - world-enter phase
		loc_spell = 16,        // strings: 'spell.*' names + descriptions - world-enter phase
		loc_status = 17,       // strings: 'status_effect.*' names + descriptions - world-enter phase
		// strings: the script strings table (HB-0395) - world-enter phase. SUPPLIED by the world server from its own
		// table, never read from hb_world; per locale like the loc_* slices. Rows {u16 id, text} by id
		// (serialize_script_strings_blob). An id is assigned once per (script, key) and once per interned raw string
		// for the server process's life and never reused, so an id on screen never changes meaning; ids are NOT
		// stable across a server restart (the hash moves and the client refetches). A key without text in a locale
		// carries the key itself (un-localized shows raw). Pushed as cache_update BEFORE any message naming a new id.
		script_strings = 18,
		// structure: every appearance colour, (usage, id) -> rgb (HB-0442) - char-select AND world-enter phase, served
		// by both servers from the same rows, so one copy validates at both.
		appearance_colors = 9,
		// structure, PER SESSION (HB-0478): the chat commands and parameters at or below the session's role
		// (serialize_chat_commands_blob in shared/game/chat_command_parse.h) - world-enter phase, re-sent on a role
		// change. Answered by the world per session, never from the shared cache.
		chat_commands = 19,
		// strings (HB-0478): 'chatcmd.*' descriptions and parameter names, plus 'role.*' - world-enter phase.
		loc_chat_command = 20,
		// structure (HB-0489): the mastery roster with its rank bonuses (serialize_masteries_blob) - world-enter phase.
		masteries = 21,
		// strings (HB-0489): 'mastery.*' names + descriptions, plus 'mastery_bonus.*' labels - world-enter phase.
		loc_mastery = 22,
		// structure (HB-0544): every animation's timing + the hair style count (serialize_animation_blob) -
		// char-select AND world-enter phase, served by both servers from the same rows. Not /reload-able (restart).
		animation = 23,
		// structure (HB-0629): the archetypes (paths) with their starter items and spells (serialize_archetypes_blob)
		// - world-enter phase. Names: 'archetype.<internal_name>.name' in loc_archetype.
		archetypes = 24,
		// structure (HB-0645): the profession roster (serialize_professions_blob) - world-enter phase.
		professions = 25,
		// strings (HB-0645): 'profession.*' names - world-enter phase.
		loc_profession = 26,
		// structure (HB-0661): the recipes (serialize_recipes_blob) - world-enter phase. A recipe's name is its first
		// output's item name (loc_item).
		recipes = 27,
		// strings (HB-0666): EVERY localization namespace no other loc_* resource claims ('gameobject.*', ...), so a new
		// namespace ships without a new resource - world-enter phase.
		loc_other = 28,
		// structure (HB-0757): the server-owned tile flags per map (serialize_map_tile_flags_blob) - world-enter phase.
		// SUPPLIED by the world server from the flags it applied, never rebuilt from hb_world. Keyed on the map's OWN
		// id, so maps that share a layout flag independently.
		map_tile_flags = 29,
		// structure (HB-0794): every hb_world map, id -> raw internal name (serialize_map_roster_blob) - world-enter
		// phase. The name keys loc_map ('map.<name>.name'), so a client can name a map it only knows by id.
		map_roster = 30,
		// structure (HB-0840): the affix attributes (name, kind, classes, tint), then the affixes (id, name, attribute,
		// version, effect ids) (serialize_affixes_blob) - world-enter phase. Stores, chances and prices stay
		// server-only.
		affixes = 31,
		// strings (HB-0840): 'affix.*' names only (F.9: the tooltip line is the effect's) - world-enter phase.
		loc_affix = 32,
		// NOT a resource: one past the highest id, so max_cache_resources follows the enum. A new resource goes
		// ABOVE this line with the next id; this stays last and unnumbered.
		id_end,
	};
	// The first resource id (0 is never one): every id from here to id_end is a resource.
	inline constexpr std::uint16_t cache_resource_first_id = 1;
	// How many resources one cache handshake or batch may name: every resource there is, once each.
	inline constexpr std::size_t max_cache_resources =
		static_cast<std::size_t>(cache_resource::id_end) - cache_resource_first_id;
	static_assert(max_cache_resources <= std::numeric_limits<std::uint8_t>::max(),
	              "every cache resource must fit the handshake's u8 count");
	// Whether a resource is a per-locale localization slice. An explicit list: the old id bands (structure 1..9,
	// strings 10..19) ran out, so the id alone no longer says.
	[[nodiscard]] constexpr bool is_localized_cache_resource(cache_resource resource)
	{
		switch (resource)
		{
		case cache_resource::loc_archetype:
		case cache_resource::loc_item:
		case cache_resource::loc_effect:
		case cache_resource::loc_map:
		case cache_resource::loc_creature:
		case cache_resource::loc_dialogue:
		case cache_resource::loc_spell:
		case cache_resource::loc_status:
		case cache_resource::script_strings:
		case cache_resource::loc_chat_command:
		case cache_resource::loc_mastery:
		case cache_resource::loc_profession:
		case cache_resource::loc_other:
		case cache_resource::loc_affix:
			return true;
		default:
			return false;
		}
	}

	// One configured item EFFECT as the items cache carries it (hb_world item_effects, HB-0388): what a tooltip quotes
	// and what caster_gear.h sums. Its text is keyed by KIND (game::item_effect_key); use cooldowns stay server-only,
	// except a special ability's (HB-0857).
	struct item_effect_cache_row
	{
		std::uint16_t id = 0;      // hb_world item_effects(id) - what an item's effect slots name
		std::uint8_t kind = 0;     // game::item_effect
		std::uint8_t trigger = 0;  // game::effect_trigger (item_effects.trigger_type)
		std::int32_t value_min = 0; // the {value_min} / {value_max} band; a fixed value has min = max
		std::int32_t value_max = 0;
		// APPENDED (HB-0840 F.9), for the {chance} / {seconds} / {status} placeholders (then 20 bytes a row, was 12)
		std::uint16_t proc_chance = 10000;  // per landed hit, in ten-thousandths (item_effects.proc_chance 1.0 = 10000)
		std::int32_t lifetime_seconds = 0;  // item_effects.lifetime_seconds; 0 = NULL
		std::uint16_t status_effect_id = 0; // item_effects.status_effect_id; 0 = NULL
		// APPENDED (HB-0857 W.3): 26 bytes a row (was 20). An on_equipped_use row's wait after it ends; 0 elsewhere.
		std::uint32_t cooldown_ms = 0;
		std::uint16_t creature_category_id = 0; // item_effects.creature_category_id (kind 41); 0 = NULL
		// APPENDED (HB-0843): 28 bytes a row (was 26). item_effects.unique_group_id, a unique_group_cache_row id; 0 = none
		std::uint16_t unique_group_id = 0;
	};
	// The bytes one item_effect_cache_row takes in the items blob (the cache ledger's figure).
	inline constexpr std::size_t item_effect_cache_row_bytes = 28;

	// One item DEFINITION as the items cache carries it: everything to render an item from its item_id, with the
	// server-authority fields left out. Sorted by id in the blob.
	struct item_cache_row
	{
		std::uint16_t id = 0;             // hb_world items(id) - the key inventory_item/ground_item reference
		std::string item_name;            // internal name (loc_item key + raw fallback)
		std::uint16_t display_id = 0;     // client display catalog id (the icon to draw)
		std::uint16_t equip_position = 0; // equip_position enum
		std::uint16_t material_type = 0;  // material_type enum
		std::uint16_t item_type = 0;      // item_type enum
		std::uint16_t item_sub_type = 0;  // item_sub_type enum
		// the effect slots (items.effect_id1..4): item_effect_cache_row ids, filled from slot 1, 0 = empty
		std::array<std::uint16_t, hb::shared::game::item_effect_slot_count> effect_ids{};
		std::int16_t max_stack = 1;       // 1 = no stacking; N = stack to N; -1 = unlimited
		std::uint16_t damage_min = 0;     // melee damage range for a WEAPON (0 for non-weapons); shown in the tooltip
		std::uint16_t damage_max = 0;     // (the server rolls this range on an attack; the client only displays it)
		// the flat cut of an ARMOR/CLOTHING piece or shield when its hit location is struck (HB-0770; 0 otherwise)
		std::uint16_t defense = 0;
		std::uint8_t sex_restriction = 0; // sex_requirement enum (0 = any); the client blocks a wrong-sex equip too
		// shop economics (HB-0521): the after-tax unit payout at the default buy rate - what a sale pays and what a
		// repair is priced from (0 = worthless) - whether any shop buys it, and full durability (0 = indestructible).
		// A buy price is per listing (shop_open), never per item.
		std::int32_t sell_price = 100;
		std::uint8_t is_sellable = 1;
		std::uint16_t max_durability = 0;
		// HB-0464: on a ranged weapon the item_sub_type of the ammunition it fires; 0 = not a ranged weapon
		std::uint8_t ammo_sub_type = 0;
		// APPENDED (HB-0450): the definition's fixed tint, an appearance_colors id of usage item; 0 = the art untinted.
		std::uint16_t color_id = 0;
		// APPENDED (HB-0463): the game::faction allowed to obtain or wear it; 0 = any faction
		std::uint8_t faction_restriction = 0;
		// APPENDED (HB-0493): items.mastery_id, signed; mastery_not_applicable (-1) = no weapon or shield
		std::int8_t mastery_id = 0;
		// APPENDED (HB-0502): game::item_bind. The two bytes before it are retired by HB-0843 (uniqueness groups) and
		// always written 0; they stay so the row layout does not shift.
		std::uint8_t unique_equipped_limit = 0;
		std::uint8_t is_unique = 0;
		std::uint8_t bind_type = 0;
		// APPENDED (HB-0597): items.is_dyable, 1 = a Dye may recolour a held copy (player_items.color_id)
		std::uint8_t is_dyable = 0;
		// APPENDED (HB-0750), last on the row: items.profession_id, the profession a gathering tool serves (the
		// tooltip names it); 0 = none (NULL)
		std::uint16_t profession_id = 0;
		// APPENDED (HB-0770), last on the row: items.block_chance, a SHIELD's own block % at Shield mastery 0, before
		// mastery and bonuses (0 on every other item)
		std::uint8_t block_chance = 0;
		// APPENDED (HB-0775), last on the row: items.required_level / _str / _dex / _spi / _agi, 0 = none
		// (game::item_requirements; a melee weapon's STR is its full swing). The CHECKs keep each within a u8.
		std::uint8_t required_level = 0;
		std::uint8_t required_str = 0;
		std::uint8_t required_dex = 0;
		std::uint8_t required_spi = 0;
		std::uint8_t required_agi = 0;
		// APPENDED (HB-0775 round 2), last on the row: items.required_vit / _int / _mag, 0 = none
		std::uint8_t required_vit = 0;
		std::uint8_t required_int = 0;
		std::uint8_t required_mag = 0;
		// APPENDED (HB-0840 G.6), last on the row: items.damage_dice, the weapon's 1999 dice count; a
		// weapon_damage_dice_sides effect raises the max by value x damage_dice (game::affixed_damage_range)
		std::uint8_t damage_dice = hb::shared::game::single_damage_die;
		// APPENDED (HB-0858 W.4), last on the row: items.glow, game::item_glow; the owner's own world sprite reads it
		std::uint8_t glow = 0;
		// APPENDED (HB-0843), last on the row: items.unique_group_id, a unique_group_cache_row id; 0 = none
		std::uint16_t unique_group_id = 0;
	};

	// One UNIQUENESS GROUP as the items cache carries it (HB-0843, hb_world unique_groups): a copy reaching it by its
	// type, a type effect, its affix or an affix effect counts once toward max_count. Name key
	// item.unique_group.<internal_name>.name in loc_item.
	struct unique_group_cache_row
	{
		std::uint16_t id = 0;
		std::string internal_name;
		std::uint8_t scope = 0;     // game::unique_scope: 1 owned (bag + worn), 2 equipped (worn)
		std::uint8_t max_count = 1; // 1..255

		[[nodiscard]] bool operator==(const unique_group_cache_row&) const = default;
	};

	// One ITEM SET as the items cache carries it (HB-0465): its pieces and the bonus a full set grants. The name
	// localizes through loc_item key item.set.<set_name>.name.
	struct item_set_cache_row
	{
		std::uint16_t id = 0;              // hb_world item_set_definitions(id)
		std::string set_name;              // internal name (loc key segment + raw fallback)
		std::uint8_t pieces_required = 0;  // worn pieces that complete the set
		std::uint8_t physical_damage_bonus_pct = 0; // complete: melee + bow damage +N% (10 = x1.10)
		std::uint8_t magic_damage_bonus_pct = 0;    // complete: spell damage +N%
		std::uint8_t bonus_kind = 0;       // game::item_set_bonus
		std::vector<std::uint16_t> item_ids; // the member items, sorted; u8 count on the wire
	};

	// One SPELL as the spells cache carries it - nothing a client could lie about (spells.md 4.32, 4.74); sorted
	// by id. TRAP: area_*_tiles is the client's preview; the resolver reads spell_outcomes.radius.
	struct spell_cache_row
	{
		std::uint16_t id = 0;             // hb_world spells(id) - what every gameplay message references
		std::string spell_name;           // internal name (loc_spell key + raw fallback)
		std::string display_id;           // client display catalog key (data/spells.json is STRING-keyed)
		std::uint16_t behaviour = 0;      // spell_behaviour: 0 here means the client cannot render it at all
		std::uint16_t target_kind = 0;    // spell_target: decides the cursor and what a click means
		std::uint16_t area_shape = 0;     // spell_area: decides the ground preview under the cursor
		// damage_element: tints the BOOK ROW only (a hit's number uses spell_hit.element); 0 IS magic. Derived from
		// the declared damage types from legacy world 0112 on (damage.h display_element_of).
		std::uint16_t element = 0;
		std::uint16_t category = 0;       // spell_category: support | offensive | defensive
		std::uint16_t required_int = 0;   // book gating (DISPLAY only - the server enforces it)
		std::uint16_t required_level = 0;
		// the third book gate, DISPLAY only like its siblings: the server's cast gate is the only refusal
		std::uint16_t required_spirit = 0;
		std::int32_t mana_cost = 0;       // book display + the client's own pre-check
		std::int32_t learn_cost = 0;
		std::uint16_t circle = 0;         // the book page it sits on, stored as displayed (0-9)
		std::uint16_t cast_ms = 0;        // the DEFAULT wind-up; a cast's own spell_cast_begin is the truth
		std::uint16_t cooldown_ms = 0;
		std::uint16_t cast_range_tiles = 0; // the client greys the cursor beyond it
		// THE VISIBLE FOOTPRINT in HALF-EXTENTS (3 -> 7 wide): the client derives its visual from these (spells.md
		// 4.33); display geometry only, never spell_outcomes.radius.
		std::uint16_t area_x_tiles = 0;      // the area footprint's half-extents (3 -> 7 wide)
		std::uint16_t area_y_tiles = 0;
		std::uint16_t line_start_tiles = 0;  // how far from the caster the corridor begins
		std::uint16_t line_length_tiles = 0; // how many steps it walks toward the aim
		std::uint16_t line_width_tiles = 0;  // half-extent across the corridor (1 -> 3 wide)
		std::uint16_t tick_count = 0;       // how many resolutions one cast produces (1 = the 1999 instant)
		std::uint16_t tick_interval_ms = 0;
		// the tooltip bands ride as authored inputs, in this order; the client computes them for the viewer's stats with
		// spell_magnitude.h, as the server rolls (.claude/design/decisions/wire-protocol.md sect. 4)
		hb::shared::game::magnitude_band tooltip_magnitude;
		std::uint16_t tooltip_status_ms = 0;
		hb::shared::game::magnitude_band tooltip_status_tick;
		std::uint32_t tooltip_field_duration_ms = 0;
		hb::shared::game::magnitude_band tooltip_field_magnitude;
		std::uint16_t tooltip_field_status_ms = 0;
		hb::shared::game::magnitude_band tooltip_field_status_tick;
		// the item that must be EQUIPPED to cast (spells.required_item_id, HB-0388), an items cache id; 0 = none.
		// DISPLAY only like the stat gates: the server refuses a cast without it (notice_code::item_required).
		std::uint16_t required_item_id = 0;
		// 1 = cast only with free hands or a wand in the weapon hand (spells.requires_wand; caster_gear.h). DISPLAY
		// only: the server refuses with notice_code::hands_not_free.
		std::uint8_t requires_wand = 0;
	};

	// One creature TEMPLATE as the creatures cache carries it: art handle and internal name (keys loc_creature);
	// gameplay stats stay server-only. Sorted by id.
	struct creature_cache_row
	{
		std::uint16_t id = 0;         // hb_world creatures(id) - the template id entity_appeared references
		std::uint16_t display_id = 0; // entity_registry art handle (the sprite to draw)
		std::string internal_name;    // template internal name (loc_creature key + raw fallback)
		std::uint16_t walk_ms = 0;    // HB-0394: one walk step (one tile) in ms; 0 = the shared default walk
	};

	// One creature CATEGORY (HB-0862 W.6), the trailing section of the creatures blob: u16 count, then {u16 id, string
	// internal_name} sorted by id. The name keys 'creature_category.<name>.name' (loc_creature); membership stays
	// server-only. Read with parse_creature_categories_blob.
	struct creature_category_cache_row
	{
		std::uint16_t id = 0;      // hb_world creature_categories(id) - what item_effect_cache_row.creature_category_id names
		std::string internal_name; // creature_categories.internal_name, raw

		[[nodiscard]] bool operator==(const creature_category_cache_row&) const = default;
	};

	// One MAP as the map_roster cache carries it (HB-0794): its id and raw internal name, which keys loc_map. Every
	// row of hb_world maps, sorted by id. Layout: u16 count, then {u32 map_id, string map_name}; a name over
	// map_name_size is refused by the parse (the loader never sends one).
	struct map_roster_cache_row
	{
		std::uint32_t map_id = 0; // hb_world maps(id)
		std::string map_name;     // maps.internal_name, raw; <= map_name_size

		[[nodiscard]] bool operator==(const map_roster_cache_row&) const = default;
	};

	// One STATUS as the status_effects cache carries it (spells.md 4.39): what a client must DISPLAY and no more;
	// the gates (blocks_move / blocks_cast / speed) stay server-only. Sorted by id.
	struct status_effect_cache_row
	{
		std::uint16_t id = 0;      // hb_world status_effects(id) - what entity_status_effects carries
		std::string internal_name; // internal name (loc_status key 'status_effect.<name>.name' + raw fallback)
		std::string display_id;    // client display catalog key for the AURA art ("" = no aura is drawn)
		std::uint8_t positive = 0; // 1 = a boon, 0 = an affliction (tints the icon; never a gameplay decision)
		// display copies of the numbers a player can see: the percent of a landed physical blow absorbed (HB-0770,
		// status_effects.physical_absorb_pct; was the flat defense_bonus) and the percent of a spell stopped (0 none,
		// 100 immune; inverted in legacy world 0078, keyed on `elemental` from 0112)
		std::int32_t physical_absorb_pct = 0;
		std::uint16_t magic_protection_pct = 0;
		std::uint16_t arrow_protection_pct = 0; // the same, for the `arrow` delivery row (HB-0380); wire-appended last
		// the illusion flags ride the VIEWER, not the wire (.claude/design/decisions/wire-protocol.md sect. 5): each
		// mirrors a hb_world status_effects column and fools only its own player; 0 = nobody is deceived
		std::uint8_t disguises_factions = 0; // 1 = every entity the carrier sees reads as the carrier's faction
		std::uint8_t inverts_movement = 0;   // 1 = the carrier's own walk goal is mirrored through them
		// Illusion is a strict superset of Confusion's faction lie (legacy world 0106, spells.md 4.65): display-only, and
		// read by nothing server-side
		std::uint8_t masks_identity = 0; // 1 = every OTHER entity the carrier sees wears the carrier's look,
		                                 //     and no name is drawn over any of them
		// APPENDED (HB-0542), last on the row: the status's visuals, authored on the row instead of bound by name in the
		// client. "" / 0 = none (the plate draws alone; the HP bar is unchanged).
		std::string icon_frame_name;        // frame NAME in the status icon sheet's manifest (data/frames/status_icons_00.json)
		std::string hp_bar_fill_frame_name; // frame NAME of the HP bar fill this status swaps in
		std::uint32_t hp_bar_tint = 0;      // RGBA 0xRRGGBBAA overlay on the HP bar fill; alpha 0 = no overlay
	};

	// One click-to-use object TYPE as the gameobject_interactions cache carries it (HB-0326): what the client needs for
	// the hover cursor and the walk-in. Requirements and cooldowns stay server-only. Sorted by gameobject_id.
	struct gameobject_interaction_cache_row
	{
		std::uint32_t gameobject_id = 0; // hb_world gameobjects(id) - what object_appeared.gameobject_id carries
		std::uint8_t use_range = 0;      // Chebyshev tiles to the object's anchor (1..gameobject_use_range_max)
		std::uint8_t action = 0;         // hb::shared::game::gameobject_action
		// the action's own kind, from which the client derives the hover cursor: for `dialog` the
		// gameobject_dialog_kind (mailbox = 1); for `strike` the professions id the node trains; 0 = no kind
		std::uint8_t action_kind = 0;
		// APPENDED (HB-0645), `strike` only (0 otherwise): the tool the node needs EQUIPPED (items.item_type /
		// item_sub_type) and the least profession skill. Display gates: the server re-checks all of them.
		std::uint8_t required_item_type = 0;
		std::uint8_t required_item_sub_type = 0;
		std::uint16_t required_skill = 0;
		// APPENDED (HB-0660), last on the row: gameobjects.display_id, the type's art id, so the client can draw the
		// placement ghost of a placeable before the object exists. A blob from before it reads 0.
		std::uint16_t display_id = 0;
		// APPENDED (HB-0662), after display_id: gameobjects.color_id, the type's appearance_colors tint (usage
		// `object`); 0 = untinted. A blob from before it reads 0.
		std::uint16_t color_id = 0;
	};

	// One object TYPE's footprint as the object_footprints cache carries it (HB-0321): the tiles a placement of it
	// blocks, as offsets from the placement tile, sorted by (dy, dx). Types with a tile or the no_see_through flag are listed, by id.
	struct object_footprint_cache_row
	{
		std::uint32_t gameobject_id = 0; // hb_world gameobjects(id) - what object_appeared.gameobject_id carries
		std::vector<hb::shared::game::footprint_offset> tiles;
		// APPENDED (HB-0655), last on the row: 1 = the player's see-through fade never applies behind this type. A type
		// with this flag and no tile is listed with an empty tile list.
		std::uint8_t no_see_through = 0;
	};

	// The map_tile_flags cache (HB-0757): per map, the tiles that carry a server-owned flag (game::tile_flag ids =
	// hb_world tile_flag_kinds.id). Maps with no flag are not listed.
	struct map_tile_flag_cache_row
	{
		std::uint16_t x = 0;
		std::uint16_t y = 0;
		std::uint8_t flag_id = 0; // never 0; an id this build does not know is carried through and ignored by readers

		[[nodiscard]] bool operator==(const map_tile_flag_cache_row&) const = default;
	};
	struct map_tile_flags_cache_map
	{
		std::uint32_t map_id = 0; // hb_world maps.id
		std::vector<map_tile_flag_cache_row> rows;

		[[nodiscard]] bool operator==(const map_tile_flags_cache_map&) const = default;
	};
	// Caps, both a u16 count on the wire; the whole blob must also fit max_cache_blob_size. Over any of them the
	// serializer refuses (nullopt) and the parser rejects.
	inline constexpr std::size_t max_map_tile_flag_maps = max_cache_rows;
	inline constexpr std::size_t max_map_tile_flags_per_map = max_cache_rows;
	// Row bytes on the wire: u16 x, u16 y, u8 flag_id.
	inline constexpr std::size_t map_tile_flag_row_size = 2 * sizeof(std::uint16_t) + sizeof(std::uint8_t);

	// The NPC dialogue STRUCTURE as its cache carries it (.claude/design/decisions/npc-dialogue.md); internal names
	// build the 'dialogue.<name>.body/.label' keys, and the text rides loc_dialogue.
	struct npc_offering_row // one top-level button of an NPC's interaction menu
	{
		std::uint32_t id = 0;
		std::uint16_t creature_id = 0; // hb_world creatures(id) - the template the offering belongs to
		std::uint8_t kind = 0;         // offering_kind (1 talk, 2 shop, 3 quest, 4 repair, 5 spell shop)
		// id into the kind's data (0 = none), DERIVED by the cache loader from the one typed key matching `kind`
		std::uint32_t ref_id = 0;
		std::uint16_t sort_order = 0;
	};

	struct npc_greeting_row // one rollable opener (the server picks one id per interaction)
	{
		std::uint32_t id = 0;
		std::uint16_t creature_id = 0;
		std::string internal_name; // keys 'dialogue.<internal_name>.body'
	};

	struct npc_talk_node_row // one conversation node (a talk offering's ref_id names the entry node)
	{
		std::uint32_t id = 0;
		std::string internal_name; // keys 'dialogue.<internal_name>.body'
	};

	struct npc_talk_choice_row // one button inside a node; chains to the next node
	{
		std::uint32_t id = 0;
		std::uint32_t node_id = 0;
		std::string internal_name;    // keys 'dialogue.<internal_name>.label'
		std::uint8_t action = 0;      // talk_action (0 branch, 1 close)
		std::uint32_t next_node_id = 0; // branch target (0 = none)
		std::uint16_t sort_order = 0;
	};

	// the four dialogue tables bundled as one structure resource (loaded + serialized together so the
	// blob - and thus its hash - is a single consistent snapshot of the talk content)
	struct npc_dialogue_cache
	{
		std::vector<npc_offering_row> offerings;
		std::vector<npc_greeting_row> greetings;
		std::vector<npc_talk_node_row> nodes;
		std::vector<npc_talk_choice_row> choices;
	};

	// one localization row as the cache carries it: the dotted key and its text for one locale. A loc_*
	// resource's canonical blob is these rows sorted by key (serialize_localization_blob below).
	struct localization_row
	{
		std::string key;
		std::string text;
	};

	// Canonical cache-blob codecs: the server hashes and ships these exact bytes and the client re-hashes and
	// parses them, so both agree by construction. Callers pre-sort rows for stable bytes.
	[[nodiscard]] std::vector<std::uint8_t> serialize_localization_blob(const std::vector<localization_row>& rows);
	[[nodiscard]] std::vector<localization_row> parse_localization_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_archetype_blob(const std::vector<archetype_preset>& presets);
	[[nodiscard]] std::vector<archetype_preset> parse_archetype_blob(std::span<const std::uint8_t> bytes);
	// The items resource (HB-0388): the item_effects rows, then the items, each u16-count-prefixed and sorted by id -
	// one snapshot, so an item never names an effect its blob lacks.
	struct item_catalog_cache
	{
		std::vector<item_effect_cache_row> effects;
		std::vector<item_cache_row> items;
		std::vector<item_set_cache_row> sets; // APPENDED (HB-0465): third section, sorted by id
		std::vector<unique_group_cache_row> unique_groups; // APPENDED (HB-0843): fourth section, sorted by id
	};
	[[nodiscard]] std::vector<std::uint8_t> serialize_items_blob(const item_catalog_cache& catalog);
	[[nodiscard]] item_catalog_cache parse_items_blob(std::span<const std::uint8_t> bytes);
	// The creatures resource: the templates, then (APPENDED, HB-0862 W.6) the category section.
	[[nodiscard]] std::vector<std::uint8_t> serialize_creatures_blob(
		const std::vector<creature_cache_row>& rows, const std::vector<creature_category_cache_row>& categories);
	[[nodiscard]] std::vector<creature_cache_row> parse_creatures_blob(std::span<const std::uint8_t> bytes);
	// The same blob's category section; empty on a corrupt blob.
	[[nodiscard]] std::vector<creature_category_cache_row> parse_creature_categories_blob(
		std::span<const std::uint8_t> bytes);
	// HB-0794: the map_roster resource. A corrupt blob, or a name over map_name_size, parses as no rows.
	[[nodiscard]] std::vector<std::uint8_t> serialize_map_roster_blob(const std::vector<map_roster_cache_row>& rows);
	[[nodiscard]] std::vector<map_roster_cache_row> parse_map_roster_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_npc_dialogue_blob(const npc_dialogue_cache& data);
	[[nodiscard]] npc_dialogue_cache parse_npc_dialogue_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_spells_blob(const std::vector<spell_cache_row>& rows);
	[[nodiscard]] std::vector<spell_cache_row> parse_spells_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_status_effects_blob(
		const std::vector<status_effect_cache_row>& rows);
	[[nodiscard]] std::vector<status_effect_cache_row> parse_status_effects_blob(std::span<const std::uint8_t> bytes);
	[[nodiscard]] std::vector<std::uint8_t> serialize_gameobject_interactions_blob(
		const std::vector<gameobject_interaction_cache_row>& rows);
	[[nodiscard]] std::vector<gameobject_interaction_cache_row> parse_gameobject_interactions_blob(
		std::span<const std::uint8_t> bytes);
	// u16 type_count, then per type: u32 gameobject_id, u16 tile_count, tile_count x (i8 dx, i8 dy), u8 no_see_through.
	[[nodiscard]] std::vector<std::uint8_t> serialize_object_footprints_blob(
		const std::vector<object_footprint_cache_row>& rows);
	[[nodiscard]] std::vector<object_footprint_cache_row> parse_object_footprints_blob(
		std::span<const std::uint8_t> bytes);

	// u16 map_count, then per map: u32 map_id, u16 row_count, row_count x (u16 x, u16 y, u8 flag_id). Callers sort maps by
	// id and rows by (y, x, flag_id) for stable bytes. nullopt = over a cap above or a zero flag_id.
	[[nodiscard]] std::optional<std::vector<std::uint8_t>> serialize_map_tile_flags_blob(
		const std::vector<map_tile_flags_cache_map>& maps);
	// nullopt = a short body, trailing bytes, a count over a cap, or a zero flag_id (the client keeps no flags then).
	[[nodiscard]] std::optional<std::vector<map_tile_flags_cache_map>> parse_map_tile_flags_blob(
		std::span<const std::uint8_t> bytes);

	// One appearance colour as the appearance_colors cache carries it (HB-0442, HB-0569); 10 bytes on the wire.
	struct appearance_color_cache_row
	{
		std::uint8_t usage = 0; // game::appearance_usage
		std::uint16_t id = 0;   // hb_world appearance_colors.id, never 0 (0 = the default, untinted)
		std::uint8_t blend_mode = 0; // game::tint_blend
		std::int16_t red = 0;   // blend_mode luminance: 0..255; add: a signed offset, -255..255
		std::int16_t green = 0;
		std::int16_t blue = 0;

		[[nodiscard]] bool operator==(const appearance_color_cache_row&) const = default;
	};
	// u16 row_count, then row_count x {u8 usage, u16 id, u8 blend_mode, i16 red, i16 green, i16 blue} (i16 as its
	// two's-complement u16), sorted by (usage, id). The reader consumes the blob exactly; trailing bytes make it corrupt.
	[[nodiscard]] std::vector<std::uint8_t> serialize_appearance_colors_blob(
		const std::vector<appearance_color_cache_row>& rows);
	[[nodiscard]] std::vector<appearance_color_cache_row> parse_appearance_colors_blob(
		std::span<const std::uint8_t> bytes);
	// The animation cache blob (HB-0544): u8 hair_style_count; u8 player_count (entity_action_count), then per player
	// action {u16 frame_period_ms, u8 frames_per_direction, u8 loops}; u8 creature_count (creature_action_count), then
	// the same per creature action. Parse yields nullopt for a count other than the compiled enum's, a zero period or
	// frame count, a zero hair count, or a byte short or over; the caller keeps its previous table.
	[[nodiscard]] std::vector<std::uint8_t> serialize_animation_blob(const hb::shared::game::animation_table& table);
	[[nodiscard]] std::optional<hb::shared::game::animation_table> parse_animation_blob(
		std::span<const std::uint8_t> bytes);

	// The colour id to draw: `id` when the palette holds it for `usage`, else the lowest id of that usage, else 0
	// (no row of that usage at all).
	[[nodiscard]] std::uint16_t appearance_color_or_first(std::span<const appearance_color_cache_row> palette,
	                                                      hb::shared::game::appearance_usage usage, std::uint16_t id);

	// One rank bonus of a mastery (hb_world mastery_rank_bonuses, HB-0489): reaching `rank` grants `bonus_kind`
	// (1 = critical strikes); its label is localization 'mastery_bonus.<bonus_kind>.label'.
	struct mastery_bonus_cache_row
	{
		std::uint8_t rank = 0;       // 1..100
		std::uint8_t bonus_kind = 0;

		[[nodiscard]] bool operator==(const mastery_bonus_cache_row&) const = default;
	};

	// The most rank bonuses one mastery may carry (a u8 count on the wire).
	inline constexpr std::size_t max_mastery_bonuses = 0xff;
	// The 'no element' value of mastery_cache_row::element (masteries.element is NULL).
	inline constexpr std::uint8_t mastery_no_element = 0xff;
	// masteries.id -1 'not_applicable' (HB-0490): an item that is no weapon or shield. Trains nothing; never in the
	// roster resource, a character row or character_masteries (their ids are u8).
	inline constexpr std::int64_t mastery_not_applicable = -1;

	// One mastery as the masteries cache carries it (hb_world masteries, HB-0489). Name and description:
	// 'mastery.<internal_name>.name' / '.description' in loc_mastery.
	struct mastery_cache_row
	{
		std::uint8_t id = 0;            // masteries.id, 0 = Hand to hand
		std::string internal_name;
		std::uint8_t mastery_group = 0; // 0 melee, 1 ranged, 2 magic, 3 defense
		std::uint8_t gain_type = 0;     // 0 attack, 1 block, 2 magic cast, 3 element resist, 4 poison-tick resist
		std::uint8_t element = mastery_no_element; // the spells.element a resist mastery answers; mastery_no_element = none
		std::uint8_t start_mastery = 0; // what a new character is given, 0..100
		std::int16_t sort_order = 0;
		std::vector<mastery_bonus_cache_row> bonuses; // sorted by (rank, bonus_kind)

		[[nodiscard]] bool operator==(const mastery_cache_row&) const = default;
	};
	// u16 row_count, then per row, sorted by (sort_order, id): u8 id, string internal_name, u8 mastery_group,
	// u8 gain_type, u8 element (0xff none), u8 start_mastery, i16 sort_order, u8 bonus_count,
	// bonus_count x {u8 rank, u8 bonus_kind}.
	[[nodiscard]] std::vector<std::uint8_t> serialize_masteries_blob(const std::vector<mastery_cache_row>& rows);
	// Empty on a corrupt blob.
	[[nodiscard]] std::vector<mastery_cache_row> parse_masteries_blob(std::span<const std::uint8_t> bytes);

	// One affix ATTRIBUTE as the affixes cache carries it (HB-0840 #2, hb_world affix_attributes): what every version
	// shares. Its name is localization 'affix.<internal_name>.name'.
	struct affix_attribute_cache_row
	{
		std::uint16_t id = 0;          // hb_world affix_attributes(id)
		std::string internal_name;     // sharp: the name key
		std::uint8_t affix_kind = 0;   // game::affix_kind: 1 prefix, 2 suffix
		std::uint8_t item_classes = 0; // game::affix_item_class bits
		std::uint16_t color_id = 0;    // the tint (appearance_colors usage item); 0 = none

		[[nodiscard]] bool operator==(const affix_attribute_cache_row&) const = default;
	};

	// One item AFFIX as the affixes cache carries it (HB-0840, item_affixes_contracts.md W.6, F.9, G.8, #2): one
	// version of an attribute. What it does is its own item_effects rows (up to four), which the items resource
	// carries, so each tooltip line is that effect's own.
	struct affix_cache_row
	{
		std::uint16_t id = 0;          // hb_world affixes(id) - what an item_affix_block names
		std::string internal_name;     // the version (sharp_v3): what /createitem --affix matches
		std::uint16_t attribute_id = 0; // affix_attribute_cache_row::id: the name, kind, classes and tint
		std::uint8_t version = 0;       // 1..255: the "Sharp (v3)" label
		// item_effect_cache_row ids in slot order (G.8, affixes.effect_id1..4): the affix's dedicated effects; 0 = empty
		std::array<std::uint16_t, hb::shared::game::item_effect_slot_count> effect_ids{};
		std::uint16_t unique_group_id = 0; // APPENDED (HB-0843): affixes.unique_group_id; 0 = none

		[[nodiscard]] bool operator==(const affix_cache_row&) const = default;
	};

	// The affixes resource: both tables, each sorted by id.
	struct affix_catalog_cache
	{
		std::vector<affix_attribute_cache_row> attributes;
		std::vector<affix_cache_row> affixes;

		[[nodiscard]] bool operator==(const affix_catalog_cache&) const = default;
	};
	// u16 attribute_count, then per attribute: u16 id, string internal_name, u8 affix_kind, u8 item_classes,
	// u16 color_id; then u16 affix_count, then per affix: u16 id, string internal_name, u16 attribute_id, u8 version,
	// four u16 effect ids (G.8, 0 = empty), u16 unique_group_id (HB-0843). A malformed blob parses as no rows of either.
	[[nodiscard]] std::vector<std::uint8_t> serialize_affixes_blob(const affix_catalog_cache& catalog);
	[[nodiscard]] affix_catalog_cache parse_affixes_blob(std::span<const std::uint8_t> bytes);

	// One profession as the professions cache carries it (hb_world professions, HB-0645). Name:
	// 'profession.<internal_name>.name' in loc_profession.
	struct profession_cache_row
	{
		std::uint16_t id = 0; // professions.id, 1 = Mining
		std::string internal_name;
		std::uint16_t skill_max = 0;
		std::uint32_t learn_cost_gold = 0; // what the trainer charges
		// APPENDED (HB-0661), last on the row: professions.kind (game::profession_kind: 1 primary, 2 secondary). A blob
		// from before it reads 0, which the client treats as primary.
		std::uint8_t kind = 0;

		[[nodiscard]] bool operator==(const profession_cache_row&) const = default;
	};
	// u16 row_count, then per row sorted by id: u16 id, string internal_name, u16 skill_max, u32 learn_cost_gold,
	// u8 kind.
	[[nodiscard]] std::vector<std::uint8_t> serialize_professions_blob(const std::vector<profession_cache_row>& rows);
	// Empty on a corrupt blob.
	[[nodiscard]] std::vector<profession_cache_row> parse_professions_blob(std::span<const std::uint8_t> bytes);

	// One recipe item line as the recipes cache carries it.
	struct recipe_item_cache_row
	{
		std::uint32_t item_id = 0; // hb_world items(id)
		std::uint16_t qty = 1;

		[[nodiscard]] bool operator==(const recipe_item_cache_row&) const = default;
	};

	// One recipe as the recipes cache carries it (hb_world recipes + recipe_inputs + recipe_outputs, HB-0661). The
	// display name is the first output's item name. skill_gain_percent stays server-only.
	struct recipe_cache_row
	{
		std::uint32_t id = 0;
		std::uint16_t profession_id = 0;
		std::uint16_t required_skill = 0;
		std::uint8_t station_type = 0; // game::station_type
		std::uint16_t cook_ms = 0;
		std::vector<recipe_item_cache_row> inputs;  // sorted by item_id
		std::vector<recipe_item_cache_row> outputs; // sorted by item_id

		[[nodiscard]] bool operator==(const recipe_cache_row&) const = default;
	};
	// u16 count, sorted by id: u32 id, u16 profession_id, u16 required_skill, u8 station_type, u16 cook_ms, u8
	// input_count x {u32 item_id, u16 qty}, u8 output_count x {u32 item_id, u16 qty}.
	[[nodiscard]] std::vector<std::uint8_t> serialize_recipes_blob(const std::vector<recipe_cache_row>& rows);
	// Empty on a corrupt blob.
	[[nodiscard]] std::vector<recipe_cache_row> parse_recipes_blob(std::span<const std::uint8_t> bytes);

	// HB-0629: archetypes.flags bits on the archetypes cache wire.
	inline constexpr std::uint8_t archetype_flag_granted_at_creation = 0x01;   // the creation set, never offered
	// The most rows, items or spells per row the archetypes blob carries (u8 counts).
	inline constexpr std::size_t max_archetype_entries = 0xff;

	// One starter item of an archetype (hb_world starter_items).
	struct archetype_item_cache_row
	{
		std::uint16_t item_id = 0;
		std::uint16_t count = 1;
		std::uint8_t is_equipped = 0; // 1 = worn at the grant when a slot is free (the creation set only)

		[[nodiscard]] bool operator==(const archetype_item_cache_row&) const = default;
	};

	// One archetype as the archetypes cache carries it (hb_world archetypes + starter_items + starter_spells).
	struct archetype_cache_row
	{
		std::uint8_t id = 0;
		std::string internal_name;
		std::uint16_t sort_order = 0;
		std::uint8_t flags = 0; // archetype_flag_*
		std::vector<archetype_item_cache_row> items; // sorted by item_id
		std::vector<std::uint16_t> spell_ids;        // sorted; a confirm grants every one, INT ignored (user, 2026-10-18)

		[[nodiscard]] bool granted_at_creation() const
		{
			return (flags & archetype_flag_granted_at_creation) != 0;
		}
		[[nodiscard]] bool operator==(const archetype_cache_row&) const = default;
	};
	// u8 row_count, then per row, sorted by (sort_order, id): u8 id, string internal_name, u16 sort_order, u8 flags,
	// u8 item_count, item_count x {u16 item_id, u16 count, u8 is_equipped}, u8 spell_count, spell_count x u16 spell_id.
	[[nodiscard]] std::vector<std::uint8_t> serialize_archetypes_blob(const std::vector<archetype_cache_row>& rows);
	// Empty on a corrupt blob.
	[[nodiscard]] std::vector<archetype_cache_row> parse_archetypes_blob(std::span<const std::uint8_t> bytes);

	// One script string as the script_strings cache carries it for one locale (HB-0395).
	struct script_string_row
	{
		std::uint16_t id = 0; // what subtitle_line.subtitle_id and script_text.string_id name; never 0
		std::string text;     // the locale's text, the key itself when the locale has none, or the raw text
	};
	// u16 row_count, then row_count x {u16 id, string text (u16 length + bytes)}, sorted by id ascending.
	[[nodiscard]] std::vector<std::uint8_t> serialize_script_strings_blob(const std::vector<script_string_row>& rows);
	[[nodiscard]] std::vector<script_string_row> parse_script_strings_blob(std::span<const std::uint8_t> bytes);

	// Client -> server (HB-0796): ask for the ledger of every resource this server serves. Sent before each
	// cache_sync_request; the client then asks only for what its ledger check finds missing or mismatched.
	struct cache_ledger_request
	{
		static constexpr message_id id = message_id::cache_ledger_request;

		std::string locale; // e.g. "enUS"; an unknown locale is served as cache_default_locale

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_ledger_request> deserialize(const message& received);
	};

	// Server -> client (HB-0796): string locale (the locale served), u8 count, count x {u16 resource, u64 hash}.
	// One entry per resource; the hash is fnv1a_64 of the canonical bytes the server would send. Refused on read:
	// count over max_cache_resources, an id outside [cache_resource_first_id, id_end), a repeated id, a truncation.
	struct cache_ledger
	{
		static constexpr message_id id = message_id::cache_ledger;
		// one entry: resource u16 + hash u64
		static constexpr std::size_t entry_fixed_size = sizeof(std::uint16_t) + sizeof(std::uint64_t);

		struct entry
		{
			std::uint16_t resource = 0; // cache_resource
			std::uint64_t hash = 0;
		};

		std::string locale;           // the locale served (cache_default_locale when the asked one is unknown)
		std::vector<entry> resources; // <= max_cache_resources, each id once

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_ledger> deserialize(const message& received);
	};

	// Client -> server: the hashes held for a set of resources, plus the locale; sent once per loading phase
	struct cache_sync_request
	{
		static constexpr message_id id = message_id::cache_sync_request;

		// one requested resource + the hash the client currently holds for it (0 = "I have nothing, always send")
		struct entry
		{
			std::uint16_t resource = 0;    // cache_resource
			std::uint64_t client_hash = 0;
		};

		std::string locale;           // e.g. "enUS" (the only locale today); applies to the loc_* resources
		std::vector<entry> resources; // <= max_cache_resources

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_sync_request> deserialize(const message& received);
	};

	// Server -> client: per resource, UNCHANGED or the fresh hash + canonical bytes. The world server may answer one
	// request with several of these, each under the payload cap (HB-0555); each is applied on its own.
	struct cache_sync_response
	{
		static constexpr message_id id = message_id::cache_sync_response;

		struct entry
		{
			std::uint16_t resource = 0;      // cache_resource
			bool changed = false;            // false = the client's copy is current (bytes omitted)
			std::uint64_t server_hash = 0;   // the authoritative hash (sent either way, for the client's record)
			// HB-0557: `bytes` is one CHUNK of the resource, at chunk_offset of total_size bytes (present only when
			// changed). A resource under the cap is one chunk (offset 0, total = size). On serialize, total_size 0
			// means "this chunk is the whole resource".
			std::uint32_t chunk_offset = 0;
			std::uint32_t total_size = 0;
			std::vector<std::uint8_t> bytes;
		};

		std::vector<entry> resources; // <= max_cache_resources

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_sync_response> deserialize(const message& received);
	};

	// A resource larger than this never ships (a malformed total_size is refused past it).
	inline constexpr std::size_t max_cache_resource_bytes = 4u * 1024u * 1024u;

	// One answer as several responses, each under max_payload_size. A changed resource too big for one response goes
	// as consecutive chunks, in offset order, each its own response; no other resource's entry sits between them.
	[[nodiscard]] std::vector<cache_sync_response> split_cache_sync_response(cache_sync_response response);

	// Server -> a connected client: a resource changed on the server; the new bytes refresh it without a handshake
	struct cache_update
	{
		static constexpr message_id id = message_id::cache_update;

		std::uint16_t resource = 0;      // cache_resource
		std::uint64_t server_hash = 0;
		std::vector<std::uint8_t> bytes; // the canonical resource bytes

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_update> deserialize(const message& received);
	};

	// Server -> a connected client: one sweep's changed resources together (HB-0477). A u16 count, then each entry
	// byte-identical to a cache_update body. One resource still goes as cache_update; a sweep larger than one
	// payload goes as several batches.
	struct cache_update_batch
	{
		static constexpr message_id id = message_id::cache_update_batch;
		// a body's fixed part: resource u16 + server_hash u64 + blob length u32
		static constexpr std::size_t entry_fixed_size = sizeof(std::uint16_t) + sizeof(std::uint64_t) +
		                                                sizeof(std::uint32_t);
		// the payload's fixed part: message id u16 + count u16
		static constexpr std::size_t header_size = sizeof(std::uint16_t) + sizeof(std::uint16_t);

		std::vector<cache_update> updates;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cache_update_batch> deserialize(const message& received);
	};

	// What KIND of entity an entity_appeared describes: player => `look`, creature => `display_id`
	enum class entity_kind : std::uint8_t
	{
		player = 0,
		creature = 1,
		pet = 2, // a pendant's pet (HB-0436): pet_id/pet_tier set, summoner_id = its owner, drawn on the owner's tile
	};


	// A creature's script subtitle lines (HB-0395): drawn under its name and above its faction, one line per script
	// kind, top to bottom in slot order. Slot indices are part of the wire.
	enum class subtitle_slot : std::uint8_t
	{
		entity = 0,          // the entity script's line
		entity_modifier = 1, // the entity modifier's line (Explosive, Berserk, ...)
		behavior = 2,        // the behavior script's line
	};
	inline constexpr std::size_t subtitle_slot_count = 3;

	// One subtitle line, 6 bytes: u16 subtitle_id, u8 has_colour, u8 r, u8 g, u8 b. subtitle_id 0 = no line;
	// has_colour 0 = the client's default 1999 gold (RGB 240, 240, 70), and r/g/b are then 0.
	struct subtitle_line
	{
		std::uint16_t subtitle_id = 0; // a script_strings cache id
		std::uint8_t has_colour = 0;
		std::uint8_t r = 0;
		std::uint8_t g = 0;
		std::uint8_t b = 0;

		[[nodiscard]] bool operator==(const subtitle_line&) const = default;
	};

	// entity_appeared.protection bits (HB-0401): who may not harm the entity.
	inline constexpr std::uint8_t entity_protection_keeper = 0x01;       // invulnerable: never damaged by anyone
	inline constexpr std::uint8_t entity_protection_player_proof = 0x02; // never damaged by a player; creatures may
	// entity_appeared.summon_flags bits (HB-0401): the creature is a summon (its owner, if online, in summoner_id).
	inline constexpr std::uint8_t entity_summon_summoned = 0x01;
	// entity_appeared.pet_id for every entity that is not a pet.
	inline constexpr std::uint8_t no_pet_id = 0xFF;

	// A nearby OTHER entity entering the interest area; `look` is meaningful only for players and `display_id`
	// only for creatures.
	struct entity_appeared
	{
		static constexpr message_id id = message_id::entity_appeared;

		entity_kind kind = entity_kind::player;
		std::uint32_t object_id = 0;
		std::int16_t x = 0;
		std::int16_t y = 0;
		std::uint8_t direction = 0;
		hb::shared::game::appearance look{};  // players: the layered appearance
		std::uint16_t display_id = 0;         // creatures: the entity_registry art handle
		std::uint16_t creature_id = 0;        // creatures: the hb_world creatures TEMPLATE id (0 for players); it
		                                      // keys the creatures cache, which disambiguates shared art
		std::uint16_t attack_delay_ms = 0;    // creatures: the swing speed (its attack ATime); the client times
		                                      // its attack ANIMATION to this so a slow creature swings slowly. 0
		                                      // for players (their swing speed rides world_rules).
		std::string name; // players: the character name (<= character_name_size); empty for creatures
		// identity for the client's relationship() (cursor frame + nameplate color). faction applies to every
		// entity; engagement/criminal are meaningful only for player entities; protection marks who may not harm it.
		std::uint8_t faction = 0;       // hb::shared::game::faction
		std::uint8_t engagement = 0;    // hb::shared::game::engagement (players)
		std::uint8_t protection = 0;    // entity_protection_* bits; the rest are reserved and 0
		std::int32_t criminal_count = 0; // players: > 0 = flagged (red)
		std::uint8_t dead = 0;           // 1 = a corpse (killed, awaiting revive, or a lingering creature body): the
		                                 // client streams it straight into the held dying pose instead of standing,
		                                 // so an observer entering range after the killing blow still sees a corpse
		std::vector<worn_item> worn;     // players: the worn equipment overlays (seeds the client's per-entity
		                                 // cache on first sighting; entity_equipment_updated overrides it). Empty
		                                 // for creatures.
		// APPENDED after `worn` (HB-0395): always 3 x 6 = 18 bytes, indexed by subtitle_slot; all zero for a player. An id
		// the script_strings cache does not hold draws nothing.
		std::array<subtitle_line, subtitle_slot_count> subtitles{};
		// APPENDED after the subtitles (HB-0401), the same for every observer: entity_summon_* bits, then the owner's
		// CURRENT player object id (0 when not a summon or the owner is offline). Re-sent on the owner's login/logout.
		std::uint8_t summon_flags = 0;
		std::uint32_t summoner_id = 0;
		// APPENDED after summoner_id (HB-0436): the pets_registry pet id (no_pet_id = not a pet) and its tier (0-4).
		std::uint8_t pet_id = no_pet_id;
		std::uint8_t pet_tier = 0;
		// APPENDED after pet_tier (HB-0446): hb::shared::game::pet_arrival; already_present (0) for a non-pet.
		std::uint8_t pet_arrival = 0;
		// APPENDED after pet_arrival (HB-0430): the summoner's character name for every observer (empty when not a
		// summon), then its remaining lifetime in ms - non-zero only in the summoner's own copy.
		std::string summoner_name;
		std::uint32_t summon_remaining_ms = 0;
		// APPENDED after summon_remaining_ms (HB-0465): the persistent game::item_set_bonus a player's complete worn
		// set shows (dark_knight_shadow); 0 = none, and always 0 for a creature. Never a per-attack visual.
		std::uint8_t worn_set_visual = 0;
		// APPENDED after worn_set_visual (HB-0479): gm_mode_none / gm_mode_gm (draws the gm_tag) / gm_mode_bot (HB-0723,
		// draws the bot tag); 0 for a creature. GM wins when a player is both.
		std::uint8_t gm_mode = 0;
		// APPENDED last (HB-0858 W.5): one game::item_glow per worn piece in `worn` order, as a u8 count (clamped to
		// max_worn_items) then u8 each; empty for a creature.
		std::vector<std::uint8_t> worn_glow;
		// APPENDED after worn_glow (HB-0869): a special_ability_aura, the wearer's live ability window; 0 for a creature.
		std::uint8_t ability_aura = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_appeared> deserialize(const message& received);
	};

	// The gm_mode byte of entity_appeared and entity_gm_mode_changed (HB-0723). The server only ever SENDS
	// gm_mode_bot from DEF_CLAUDE_TESTING code; the constant stays in every build so a client can decode it.
	inline constexpr std::uint8_t gm_mode_none = 0; // an ordinary player (or a creature)
	inline constexpr std::uint8_t gm_mode_gm = 1;   // a player in GM mode
	inline constexpr std::uint8_t gm_mode_bot = 2;  // an MCP-driven testing agent (shown only when not in GM mode)

	// HB-0869: the aura a special ability's active window draws on its wearer (1999 m_sAppr4 0x0010 / 0x0020).
	enum class special_ability_aura : std::uint8_t
	{
		none = 0,
		attack = 1,  // ability kinds 34 / 35
		protect = 2, // ability kinds 36 / 37
	};

	// Server -> every client that knows the player, and the player: GM mode turned on or off (HB-0479), or the
	// player is a bot (HB-0723). 5 bytes: u32 object_id, u8 gm_mode (gm_mode_none / gm_mode_gm / gm_mode_bot).
	struct entity_gm_mode_changed
	{
		static constexpr message_id id = message_id::entity_gm_mode_changed;

		std::uint32_t object_id = 0;
		std::uint8_t gm_mode = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_gm_mode_changed> deserialize(const message& received);
	};

	// Server -> every client that knows the creature: one subtitle slot changed (HB-0395). 11 bytes: u32 object_id,
	// u8 slot (subtitle_slot), then the 6-byte subtitle_line (subtitle_id 0 = the line was cleared). One message per
	// changed slot; a creature leaving view needs none (entity_vanished drops its lines with it).
	struct entity_subtitle_changed
	{
		static constexpr message_id id = message_id::entity_subtitle_changed;

		std::uint32_t object_id = 0;
		std::uint8_t slot = 0; // subtitle_slot
		subtitle_line line{};

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_subtitle_changed> deserialize(const message& received);
	};

	// Who a script_text is addressed to.
	enum class script_text_audience : std::uint8_t
	{
		notify = 0,   // to this player alone
		announce = 1, // to every entered player
	};

	// Server -> one player (notify) or every entered player (announce): a script's text line (HB-0395). 3 bytes:
	// u16 string_id (a script_strings cache id), u8 audience (script_text_audience). How it is drawn is the client's.
	struct script_text
	{
		static constexpr message_id id = message_id::script_text;

		std::uint16_t string_id = 0;
		std::uint8_t audience = 0; // script_text_audience

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<script_text> deserialize(const message& received);
	};

	// A visible player's worn set changed: the COMPLETE new set, broadcast to the observers who know them (not the
	// owner, who gets inventory_update).
	struct entity_equipment_updated
	{
		static constexpr message_id id = message_id::entity_equipment_updated;

		std::uint32_t object_id = 0;
		std::vector<worn_item> worn;
		std::uint8_t worn_set_visual = 0; // APPENDED (HB-0465): as entity_appeared::worn_set_visual
		std::vector<std::uint8_t> worn_glow; // APPENDED (HB-0858 W.5): as entity_appeared::worn_glow
		std::uint8_t ability_aura = 0;       // APPENDED last (HB-0869): as entity_appeared::ability_aura

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_equipment_updated> deserialize(const message& received);
	};

	// A known nearby entity stepped to an adjacent tile. The client slides it there with the same smooth
	// move-state machine the local player uses.
	struct entity_moved
	{
		static constexpr message_id id = message_id::entity_moved;

		std::uint32_t object_id = 0;
		std::int16_t x = 0;         // destination tile
		std::int16_t y = 0;
		std::uint8_t direction = 0;
		std::uint8_t running = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_moved> deserialize(const message& received);
	};

	// A known entity left the client's interest area (moved away, or disconnected). The client drops it. 5 bytes:
	// u32 object_id, u8 reason (HB-0446).
	struct entity_vanished
	{
		static constexpr message_id id = message_id::entity_vanished;

		std::uint32_t object_id = 0;
		std::uint8_t reason = 0; // hb::shared::game::entity_vanish_reason: 0 left the view, 1 removed from the world

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_vanished> deserialize(const message& received);
	};

	// A known entity's movement ENDED: return it to its rest pose, since the move stream carries steps, not stops
	struct entity_stopped
	{
		static constexpr message_id id = message_id::entity_stopped;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_stopped> deserialize(const message& received);
	};

	// HB-0399: one entry of an entity_motion_bundle (the layout is at message_id::entity_motion_bundle).
	enum class motion_kind : std::uint8_t
	{
		step = 0, // the old entity_moved: slide to x,y facing direction, running or not
		stop = 1, // the old entity_stopped: leave the walk animation
		turn = 2, // the old entity_facing_changed: face direction in place
	};
	inline constexpr std::size_t max_motion_bundle_entries = 128; // a full bundle of steps fits one 1460 B segment
	inline constexpr std::size_t motion_entry_head_size = 5;     // u8 op + u32 object_id
	inline constexpr std::size_t motion_step_tail_size = 4;      // i16 x + i16 y, steps only
	inline constexpr std::size_t max_motion_entry_size = motion_entry_head_size + motion_step_tail_size;
	inline constexpr std::size_t motion_bundle_count_size = sizeof(std::uint8_t);
	// op bits
	inline constexpr std::uint8_t motion_op_kind_mask = 0x03;
	inline constexpr std::uint8_t motion_op_running_bit = 0x04;
	inline constexpr int motion_op_direction_shift = 3;
	inline constexpr std::uint8_t motion_op_direction_mask = 0x07; // after the shift
	inline constexpr std::uint8_t motion_op_reserved_mask = 0xC0;
	inline constexpr std::uint8_t motion_kind_reserved = 3;

	struct motion_entry
	{
		motion_kind kind = motion_kind::step;
		std::uint32_t object_id = 0;
		std::int16_t x = 0;         // steps only
		std::int16_t y = 0;         // steps only
		std::uint8_t direction = 0; // steps and turns (0-7)
		bool running = false;       // steps only

		// Writes the entry's wire bytes into out; returns how many (9 for a step, 5 otherwise).
		std::size_t encode(std::array<std::uint8_t, max_motion_entry_size>& out) const;

		[[nodiscard]] bool operator==(const motion_entry&) const = default;
	};

	struct entity_motion_bundle
	{
		static constexpr message_id id = message_id::entity_motion_bundle;

		std::vector<motion_entry> entries; // 1..max_motion_bundle_entries, in the order they happened

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_motion_bundle> deserialize(const message& received);
	};

	// Client -> server: the player drew or sheathed their weapon. The server may refuse and broadcasts the change
	// via entity_status_changed; the client does not adopt the pose on its own request.
	struct stance_change_request
	{
		static constexpr message_id id = message_id::stance_change_request;

		std::uint8_t combat_stance = 0; // 1 = draw the weapon (combat pose), 0 = sheathe it (peace pose)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<stance_change_request> deserialize(const message& received);
	};

	// Client -> server: the player turned IN PLACE (right-hold-to-face). Rate-limited server-side; a refusal is
	// silent.
	struct facing_change_request
	{
		static constexpr message_id id = message_id::facing_change_request;

		std::uint8_t direction = 0; // the requested facing (0-7), same encoding as move_request

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<facing_change_request> deserialize(const message& received);
	};

	// A visible entity turned in place: its own message, since turns are frequent and a step would start a walk
	// animation. Sent to observers via known_ids.
	struct entity_facing_changed
	{
		static constexpr message_id id = message_id::entity_facing_changed;

		std::uint32_t object_id = 0;
		std::uint8_t direction = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_facing_changed> deserialize(const message& received);
	};

	// A visible entity's MUTABLE identity or combat stance changed: the whole set, to every observer that knows
	// it. engagement is the PvP flag; combat_stance is the peace/combat POSE.
	struct entity_status_changed
	{
		static constexpr message_id id = message_id::entity_status_changed;

		std::uint32_t object_id = 0;
		std::uint8_t faction = 0;       // hb::shared::game::faction
		std::uint8_t engagement = 0;    // hb::shared::game::engagement (players): the civilian PvP gate
		std::int32_t criminal_count = 0; // players: > 0 = flagged (red nameplate, open target)
		std::uint8_t combat_stance = 0;  // 1 = weapon drawn (combat pose), 0 = peace pose
		std::uint8_t dead = 0;           // 1 = a corpse; the only channel that tells observers of a death or a
		                                 // revive they did not witness

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_status_changed> deserialize(const message& received);
	};

	// attack_request.attack_modes / spell_release_request.attack_modes (HB-0378, user 2026-10-06). bit0: the SAFE
	// MODE latch (Home key or right-click the combat button), sent raw; bit1: the Ctrl override is HELD at the request (at the release for a cast).
	// Bits 2-7 are reserved and sent 0. An old client's 1/0 reads as safe on / safe off without Ctrl: both protect.
	inline constexpr std::uint8_t attack_mode_safe = 0x01;
	inline constexpr std::uint8_t attack_mode_force = 0x02;

	[[nodiscard]] constexpr std::uint8_t pack_attack_modes(bool safe_mode, bool force_held)
	{
		return static_cast<std::uint8_t>((safe_mode ? attack_mode_safe : 0) | (force_held ? attack_mode_force : 0));
	}
	[[nodiscard]] constexpr bool attack_modes_safe(std::uint8_t attack_modes)
	{
		return (attack_modes & attack_mode_safe) != 0;
	}
	[[nodiscard]] constexpr bool attack_modes_force(std::uint8_t attack_modes)
	{
		return (attack_modes & attack_mode_force) != 0;
	}

	// Client: I am attacking <target_id>. The server validates reach, target, liveness and cooldown, then rolls and
	// broadcasts the outcome.
	struct attack_request
	{
		static constexpr message_id id = message_id::attack_request;

		std::uint32_t target_id = 0;
		std::uint8_t attack_type = 0; // 0 = basic, 1 = dash, 2 = critical
		std::uint8_t stance = 1;      // 0 = peace, 1 = combat at request time; a peace basic swing deals no damage
		// attack_mode_* bits (HB-0378): the safe-mode latch and the held Ctrl override, sent apart so the server
		// applies game::may_strike. They never open what the permission layer forbids.
		std::uint8_t attack_modes = attack_mode_safe;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<attack_request> deserialize(const message& received);
	};

	// attack_event.hit. An evaded swing reached a creature that is heading back after a leash pull (HB-0272):
	// damage 0, killed 0, and the client draws the word.
	inline constexpr std::uint8_t attack_hit_missed = 0;
	inline constexpr std::uint8_t attack_hit_landed = 1;
	inline constexpr std::uint8_t attack_hit_evaded = 2;
	// HB-0637: a melee swing whose harm is still to come. Its attack_event plays the swing only (damage 0, killed 0);
	// the outcome follows in a swing_resolutions entry at the swing's impact.
	inline constexpr std::uint8_t attack_hit_pending = 3;
	// HB-0770, ranged_impact.hit only: the shot failed its hit roll (the client draws "Miss" over the target) ...
	inline constexpr std::uint8_t attack_hit_dodged = 4;
	// ... or the target's shield blocked it (the client draws "Blocked" over the target). Damage 0, killed 0.
	inline constexpr std::uint8_t attack_hit_blocked = 5;

	// attack_event.delivery: how the blow travels (HB-0375). An arrow is drawn in flight from attacker to target.
	// A spell swing (HB-0401) is the motion of a creature's cast: attack_type 0, hit/killed/damage 0; the client plays
	// the attack animation and the attacker's normal attack sound only, and the harm comes in the spell's own packets
	// (spell_cast_resolved, then spell_hit), sent right after it with the attacker as caster_id.
	enum class attack_delivery : std::uint8_t
	{
		melee = 0,
		arrow = 1,
		spell = 2,
	};

	// Server -> observers: <attacker> swung at <target> (the motion, the number, a kill). A bow shot (delivery
	// arrow) carries hit/damage/killed 0 and its harm comes in ranged_impact; no_ammo 1 = the draw, no arrow.
	struct attack_event
	{
		static constexpr message_id id = message_id::attack_event;

		std::uint32_t attacker_id = 0;
		std::uint32_t target_id = 0;
		std::uint8_t attack_type = 0;
		std::uint8_t hit = 0;    // attack_hit_missed / attack_hit_landed / attack_hit_evaded / attack_hit_pending
		std::uint8_t killed = 0; // 1 = this blow dropped the target to 0 HP
		// the attacker's echoed STANCE (0 = peace, 1 = combat): a peace swing makes no weapon sound and the client
		// cannot infer it. A combat swing in a no-damage zone also reports hit 0.
		std::uint8_t stance = 0;
		std::int32_t damage = 0;
		std::uint8_t delivery = static_cast<std::uint8_t>(attack_delivery::melee); // attack_delivery
		bool no_ammo = false; // u8 on the wire: the shot found no matching ammunition in the bag
		std::uint8_t set_bonus = 0; // APPENDED (HB-0465): game::item_set_bonus the attacker's worn set plays
		// APPENDED (HB-0775): how much slower than a full swing this melee swing winds up, whole percent (0 = full;
		// game::swing_slow_pct). Observers stretch the frames before the impact frame by it; a shot is always 0.
		std::uint8_t swing_slow_pct = 0;
		// APPENDED (HB-0840): Agile's haste this swing or shot applied, whole percent (0 = none); observers shorten the
		// motion by it (game::hasted_swing_ms) before any slow stretches it
		std::uint8_t swing_haste_pct = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<attack_event> deserialize(const message& received);
	};

	// Server -> observers: <attacker>'s arrow struck <target>, arrow_impact_delay_ms after the shot's attack_event.
	// A wasted arrow (target or shooter gone, a no-damage zone at impact) sends none.
	struct ranged_impact
	{
		static constexpr message_id id = message_id::ranged_impact;

		std::uint32_t attacker_id = 0;
		std::uint32_t target_id = 0;
		std::uint8_t attack_type = 0; // the shot's echoed type: 0 basic, 2 critical
		std::uint8_t hit = 0; // attack_hit_landed, attack_hit_evaded (a leash-pulled creature), _dodged or _blocked
		std::uint8_t killed = 0;      // 1 = this arrow dropped the target to 0 HP
		std::int32_t damage = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ranged_impact> deserialize(const message& received);
	};

	// HB-0637: how one pending melee swing (attack_event hit = attack_hit_pending) ended. Its own enum: the
	// attack_hit_* values belong to attack_event alone.
	enum class swing_outcome : std::uint8_t
	{
		landed = 0,    // struck: damage (0 is possible, e.g. a battle staff's bolt swing) and killed apply
		evaded = 1,    // a leash-pulled creature turned it aside: damage 0, the client draws the word
		missed = 2,    // found nothing at impact (target gone or out of reach, a safe tile, peace stance)
		cancelled = 3, // the attacker was flinched, killed, stepped or warped first: draws nothing on its own
		dodged = 4,    // HB-0770: the hit roll failed: damage 0, the client draws "Miss" over the target
		blocked = 5,   // HB-0770: the target's shield blocked it: damage 0, the client draws "Blocked" over the target
	};
	inline constexpr std::uint8_t swing_outcome_last = static_cast<std::uint8_t>(swing_outcome::blocked);
	// u32 attacker + u32 target + u8 outcome + u8 attack_type + i32 damage + u8 killed
	inline constexpr std::size_t swing_resolution_entry_size = 15;
	// a full bundle fits one 1460 B segment (96 x 15 + 3 = 1443)
	inline constexpr std::size_t max_swing_resolution_entries = 96;

	struct swing_resolution
	{
		std::uint32_t attacker_id = 0;
		std::uint32_t target_id = 0;
		swing_outcome outcome = swing_outcome::missed;
		std::uint8_t attack_type = 0; // echoed from the swing: 0 basic, 1 dash, 2 critical
		std::int32_t damage = 0;      // 0 unless landed
		std::uint8_t killed = 0;      // 1 = this blow dropped the target to 0 HP

		// The entry's wire bytes, swing_resolution_entry_size of them.
		[[nodiscard]] std::array<std::uint8_t, swing_resolution_entry_size> encode() const;

		[[nodiscard]] bool operator==(const swing_resolution&) const = default;
	};

	// Server -> observers (HB-0637), bundled through the connection's batch: u16 id = 0x021E, u8 count
	// (1..max_swing_resolution_entries), then `count` entries of swing_resolution_entry_size bytes, little-endian:
	//   u32 attacker_id, u32 target_id, u8 outcome (swing_outcome), u8 attack_type, i32 damage, u8 killed.
	// Entries are in the order the swings resolved. A killing entry is queued BEFORE the target's entity_hp,
	// death and despawn messages, and any other message closes the open bundle, so the stream order is the
	// server's. Sent to the attacker, the target and everyone streaming either. Deserialize refuses count 0, a
	// count over the cap, an unknown outcome, and any short or trailing byte.
	struct swing_resolutions
	{
		static constexpr message_id id = message_id::swing_resolutions;

		std::vector<swing_resolution> entries; // 1..max_swing_resolution_entries, in resolve order

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<swing_resolutions> deserialize(const message& received);
	};

	// Client -> server (HB-0629): choose a path at the path NPC whose conversation is open. Layout: u32 npc_ucid,
	// u8 archetype_id. A forged request (no open conversation, no path offering, an unknown or creation-only
	// archetype) is dropped with no reply. Deserialize refuses trailing bytes.
	struct path_choice_request
	{
		static constexpr message_id id = message_id::path_choice_request;

		std::uint32_t npc_ucid = 0;
		std::uint8_t archetype_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<path_choice_request> deserialize(const message& received);
	};

	// path_choice_result.result. Stable: the client keys its text on it.
	enum class path_choice_outcome : std::uint8_t
	{
		granted = 0,
		already_chosen = 1,
		bag_full = 2, // nothing granted, nothing chosen: free space and choose again
		failed = 3,
	};

	// The most spells one path_choice_result names (u8 count).
	inline constexpr std::size_t max_path_choice_spells = 0xff;

	// Server -> the CALLER ONLY (HB-0629), queued AFTER the inventory_update a grant sends. Layout: u8 result
	// (path_choice_outcome), u8 archetype_id (the character's path after the call: the new one on granted, the held
	// one on already_chosen, 0 otherwise), u8 spell_count, spell_count x u16 spell_id (granted only; the spells
	// learned, in place of one spell_learned each). Deserialize refuses trailing bytes; the result passes unchecked.
	struct path_choice_result
	{
		static constexpr message_id id = message_id::path_choice_result;

		path_choice_outcome result = path_choice_outcome::failed;
		std::uint8_t archetype_id = 0;
		std::vector<std::uint16_t> spell_ids;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<path_choice_result> deserialize(const message& received);
	};

	// The most spells one spell_grants names (u8 count).
	inline constexpr std::size_t max_spell_grants = 0xff;

	// Server -> the OWNER ONLY (HB-0643): the COMPLETE set of spells the worn items grant (item_effect
	// grants_spell_while_equipped), apart from the learned book. Sent at entry after the spell_learned burst and on
	// every change; an empty set revokes them all. Layout: u8 count, count x u16 spell_id. Deserialize refuses
	// trailing bytes and a count above max_spell_grants.
	struct spell_grants
	{
		static constexpr message_id id = message_id::spell_grants;

		std::vector<std::uint16_t> spell_ids;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_grants> deserialize(const message& received);
	};

	// The most professions one profession_skills message may carry (a u8 count).
	inline constexpr std::size_t max_profession_skills = 0xff;

	// One profession a character has learned (hb_player character_professions). progress and step_cost are in
	// hundredths of a curve unit (game::profession_progress_scale): the bar is progress / step_cost.
	struct profession_skill_entry
	{
		std::uint16_t profession_id = 0;
		std::uint16_t skill = 0;     // game::profession_skill_start..skill_max
		std::uint32_t progress = 0;  // toward the next point
		std::uint32_t step_cost = 0; // the next point's cost; 0 at the top

		[[nodiscard]] bool operator==(const profession_skill_entry&) const = default;
	};

	// Server -> the OWNER ONLY (HB-0645): every profession the character has learned, COMPLETE - at world entry and
	// after a learn, an unlearn or a gain (at most one per strike). An absent profession is not learned. Layout: u8
	// count, count x {u16 profession_id, u16 skill, u32 progress, u32 step_cost}, sorted by profession_id.
	// Deserialize refuses a count over the cap and any short or trailing byte.
	struct profession_skills
	{
		static constexpr message_id id = message_id::profession_skills;

		std::vector<profession_skill_entry> professions;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<profession_skills> deserialize(const message& received);
	};

	// Client -> server (HB-0645): learn a profession at the trainer whose conversation is open. Layout: u32 npc_ucid,
	// u16 profession_id. Deserialize refuses trailing bytes.
	struct profession_learn_request
	{
		static constexpr message_id id = message_id::profession_learn_request;

		std::uint32_t npc_ucid = 0;
		std::uint16_t profession_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<profession_learn_request> deserialize(const message& received);
	};

	// Client -> server (HB-0645): forget a learned profession, anywhere (the Professions tab). Layout: u16
	// profession_id. Deserialize refuses trailing bytes.
	struct profession_unlearn_request
	{
		static constexpr message_id id = message_id::profession_unlearn_request;

		std::uint16_t profession_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<profession_unlearn_request> deserialize(const message& received);
	};

	// profession_learn_result / profession_unlearn_result .result. Stable: the client keys its text on it.
	enum class profession_outcome : std::uint8_t
	{
		done = 0,            // learned (skill game::profession_skill_start) / forgotten
		already_learned = 1, // learn: held already
		not_learned = 2,     // unlearn: nothing to forget
		not_a_trainer = 3,   // learn: no open conversation with a trainer of this profession
		cannot_afford = 4,   // learn: not enough gold (professions.learn_cost_gold)
		failed = 5,          // unknown profession, or the write failed: nothing changed
		path_required = 6,   // learn: a Traveler (or no path yet) may learn no profession (HB-0661)
	};

	// Server -> the CALLER ONLY (HB-0645), queued AFTER the inventory_update a paid learn sends and BEFORE the
	// profession_skills it causes. Layout: u8 result (profession_outcome), u16 profession_id. Deserialize refuses
	// trailing bytes; the result passes unchecked.
	struct profession_learn_result
	{
		static constexpr message_id id = message_id::profession_learn_result;

		profession_outcome result = profession_outcome::failed;
		std::uint16_t profession_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<profession_learn_result> deserialize(const message& received);
	};

	// Server -> the CALLER ONLY (HB-0645), before the profession_skills it causes. Layout as profession_learn_result.
	struct profession_unlearn_result
	{
		static constexpr message_id id = message_id::profession_unlearn_result;

		profession_outcome result = profession_outcome::failed;
		std::uint16_t profession_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<profession_unlearn_result> deserialize(const message& received);
	};

	// Server -> client: an entity's current/max HP changed (took damage, healed, respawned). Sent for the
	// player's own character to drive the HP bar; creature HP bars over heads can reuse it later.
	struct entity_hp
	{
		static constexpr message_id id = message_id::entity_hp;

		std::uint32_t object_id = 0;
		std::int32_t hp = 0;
		std::int32_t max_hp = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_hp> deserialize(const message& received);
	};

	// Server -> owner: level / experience changed; carries the pools too, since a level-up recomputes them and
	// full-heals.
	struct entity_experience
	{
		static constexpr message_id id = message_id::entity_experience;

		std::uint32_t object_id = 0;
		std::uint16_t level = 1;
		std::uint64_t experience = 0;      // experience into the current level
		std::uint64_t experience_next = 0; // experience needed to reach the next level (0 at the cap)
		std::int32_t hp = 0, max_hp = 0;
		std::int32_t mp = 0, max_mp = 0;
		std::int32_t sp = 0, max_sp = 0;
		// HB-0789, appended: the experience this update granted after every multiplier; 0 when it is not a gain
		// (login, GM set, curve reload). Absent on an older server (stays 0).
		std::uint32_t experience_gained = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_experience> deserialize(const message& received);
	};

	// Server -> owner only: stamina and hunger changed (running spends SP, eating restores hunger); private pools
	struct vitals_update
	{
		static constexpr message_id id = message_id::vitals_update;

		std::int32_t mp = 0, max_mp = 0;
		std::int32_t sp = 0, max_sp = 0;
		std::int32_t hunger = 0, max_hunger = 0;
		// APPENDED (HB-0424): critical strikes held now and the most the level allows; sent whenever either changes.
		std::uint8_t critical_strikes = 0;
		std::uint8_t max_critical_strikes = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<vitals_update> deserialize(const message& received);
	};

	// Server -> client: a ground item entered the interest area. Only a tile's top (highest z) item is drawn and
	// picked up; before owner_protect_until only owner_id may take it. The definition comes from the items cache.
	struct ground_item_appeared
	{
		static constexpr message_id id = message_id::ground_item_appeared;

		std::uint32_t ground_instance_id = 0;  // server instance id (keys the client's ground-item map)
		std::int16_t x = 0;                    // tile position
		std::int16_t y = 0;
		std::uint16_t z = 0;                    // per-tile stack layer; top (highest z) is the rendered/pickable one
		std::uint32_t item_id = 0;             // hb_world items(id) - the definition the client resolves from the cache
		std::uint32_t owner_id = 0;            // owning OBJECT id while the owner is online (0 = nobody / free / offline)
		std::uint64_t owner_protect_until = 0; // UTC epoch ms; before it, only owner_id may pick up (fade + gate)
		std::uint32_t quantity = 1;            // stack quantity of this single instance (u32 so gold reaches millions)
		std::uint16_t color_id = 0;            // the copy's tint override (dye, else affix, HB-0840); 0 = the type's own
		std::uint8_t fresh = fresh_known;      // fresh_landed = it just landed (drop sound + dust); fresh_known = silent
		std::uint16_t affix_id = 0;            // APPENDED (HB-0840): the copy's affix for its label; 0 = none

		// `fresh` values: landed in view this moment (mining, loot, player drop, catch) vs every other send
		// (stream-in, area entry, resume, re-send of a split stack).
		static constexpr std::uint8_t fresh_known = 0;
		static constexpr std::uint8_t fresh_landed = 1;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_item_appeared> deserialize(const message& received);
	};

	// Server -> client: a known ground item was picked up, despawned, or left the interest area. The client
	// drops it from its ground-item map (and the next item down the tile's stack becomes the new top).
	struct ground_item_vanished
	{
		static constexpr message_id id = message_id::ground_item_vanished;

		std::uint32_t ground_instance_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_item_vanished> deserialize(const message& received);
	};

	// Client -> server: I am picking up the top item on my tile. The server picks the authoritative top (highest
	// z) on the player's tile, validates owner window / range / inventory cap, and moves it into the bag.
	struct pickup_request
	{
		static constexpr message_id id = message_id::pickup_request;

		std::uint32_t ground_instance_id = 0; // the top item the client saw (the server re-resolves the real top)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<pickup_request> deserialize(const message& received);
	};

	// Client -> server: drop one owned item onto my own tile; quantity is clamped to [1, the stack], 0 = the whole
	// stack. The server validates ownership and the per-tile cap.
	struct drop_item_request
	{
		static constexpr message_id id = message_id::drop_item_request;

		std::uint64_t row_id = 0;      // hb_player player_items.id of the item to drop
		std::uint32_t quantity = 0;  // how many to drop (0 = the whole stack); clamped server-side to [1, stack]

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<drop_item_request> deserialize(const message& received);
	};

	// Why a drop/pickup was rejected, shown to the player as a brief notice. Wire enum: the client maps the
	// code to a localized lang.json string (a client-side prettification of a shared code).
	enum class notice_code : std::uint16_t
	{
		none = 0,
		ground_tile_full = 1, // drop rejected: the target tile already holds the maximum ground items
		inventory_full = 2,   // pickup rejected: the bag is at the item cap
		not_owner_yet = 3,    // pickup rejected: still inside the owner's protection window
		too_far = 4,          // pickup rejected: out of range
		item_gone = 5,        // pickup rejected: the item is no longer there (already taken / despawned)
		on_cooldown = 6,      // use rejected: the item's effect is still cooling down
		item_broken = 7,      // equip/use rejected (or a worn piece just broke): 0 durability - repair it first
		cannot_afford = 8,    // shop action rejected: not enough gold
		not_sellable = 9,     // sell rejected: the item has no sale value (or is currency)
		// spell cast refusals and the stat backstop (.claude/design/decisions/wire-protocol.md sect. 7). Anti-cheat
		// refusals (a forged or unlearned spell id) are dropped silently and logged instead.
		spell_not_known = 10,   // the character has not learned this spell
		not_enough_mana = 11,   // mana_cost exceeds the current pool
		spell_on_cooldown = 12, // this spell's cooldown has not elapsed
		out_of_range = 13,      // the aim is beyond cast_range_tiles
		no_valid_target = 14,   // the aim tile is out of bounds / impassable, or the target is not castable on
		cast_interrupted = 15,  // a wind-up broken off by something OTHER than the player (death, a warp); a player
		                        // cancel gets only spell_cast_cancelled (spells.md 4.35)
		cast_failed = 16,       // the cast-success roll fizzled (costs no mana)
		magic_forbidden = 17,   // an offensive spell inside a no-damage zone
		int_too_low = 18,       // required_int no longer met (the cast-time backstop); narrowed to INT alone on
		                        // 2026-09-09 with the value unchanged
		already_protected = 19, // one ward at a time (spells.md 4.46): every reachable entity already holds a ward
		                        // from the same exclusive_group; an aim refusal, so the arm is held
		safe_mode_forbids = 20, // safe attack mode forbids this cast (user rule, 2026-09-07): today every field
		                        // spell, since a field hurts its caster too; an aim refusal, so the arm is held
		status_forbids = 21,    // a status on you refuses this action (spells.md 4.50 items 15/16/19), one code for
		                        // every gate; the client's arm state decides disarm (armed) or re-arm (released)
		level_too_low = 22,  // the cast-time stat backstop, split three ways (2026-09-09); additive, so 18 only
		spirit_too_low = 23, // narrows. Only the first unmet one is sent, in the order INT -> level -> SPI.
		// object use refusals (HB-0326); an object's range, cooldown and level refusals reuse too_far, on_cooldown
		// and level_too_low. Only the first unmet check is sent: range -> level -> faction -> item -> cooldown.
		wrong_faction = 24,  // the object serves another faction
		item_required = 25,  // the object needs an item the player does not carry, or (HB-0388) the spell needs an
		                     // item EQUIPPED (spells.required_item_id); a spell refusal acts like status_forbids
		hands_not_free = 26, // a requires_wand spell needs free hands or a wand in the weapon hand (HB-0388); a shield
		                     // or a two-handed weapon blocks. Acts like status_forbids on the arm state
		item_wrong_faction = 27, // equip, shop buy or pickup refused: the item serves another faction (HB-0463)
		item_bound = 28,         // drop refused: the item is soulbound or account-bound (HB-0502)
		// HB-0843 uniqueness groups: subject_item_id = the item refused, required_value = the unique group id (its name,
		// scope and max_count come from the items cache). 29: an equip would pass an equipped group's limit. 30: a
		// pickup, buy, buy-back, mail take, warehouse take, craft, gather or grant would pass an owned group's limit.
		item_equip_limit = 29,
		item_unique_held = 30,
		// HB-0515 citizenship at a city hall officer:
		citizenship_granted = 31, // you are now a citizen of the hall's town (your faction changed)
		not_traveler = 32,        // refused: only a traveler may request citizenship
		below_level_cap = 33,     // refused: citizenship needs game::traveler_level_cap
		officer_out_of_range = 34, // refused: too far from the officer (13 out_of_range is the spell aim's)
		no_hall_town = 35,        // refused: this hall leads to no faction town (a content fault)
		enlisted_combatant = 36,  // HB-0519: you are now a combatant (PvP opted in)
		returned_civilian = 37,   // HB-0519: you are a civilian again
		not_hall_citizen = 38,    // refused: you are not a citizen of this hall's town
		switch_cooldown = 39,     // refused: switched too recently (city_hall.switch_cooldown_minutes)
		criminal_cannot_return = 40, // refused: a criminal may not return to civilian
		not_enough_currency = 41, // HB-0506: shop refused - not enough of action_notice.subject_item_id
		shop_wrong_faction = 42,  // HB-0527: this shop serves another faction's citizens only
		// HB-0597 dyes (use_item_on_item_request):
		item_dyed = 43,           // the target took the dye's colour (or Clear's normal colour)
		item_not_dyable = 44,     // refused: the target is not dyeable, or the tool is not a dye; nothing spent
		dye_target_missing = 45,  // refused: the target is not an item you hold (bag or worn), or is the dye itself
		item_already_that_colour = 46, // refused: the target already has the dye's colour (Clear on undyed); nothing spent
		// HB-0645 resource strikes (attack_request on a resource node):
		profession_skill_too_low = 47, // refused: the profession skill is below the node's required_skill
		profession_tool_required = 48, // refused: the node's tool is not equipped
		profession_not_learned = 49,   // refused: the node's profession is not learned
		// HB-0660 placing an object (place_gameobject_request):
		placement_blocked = 50,        // refused: unwalkable, occupied, a dead_spot, an object or a footprint tile
		placement_not_adjacent = 51,   // refused: not one of the 8 tiles around the player
		// HB-0661 cooking (cook_request):
		cook_missing_ingredients = 52, // refused or stopped: the inputs are not all held
		cook_bag_full = 53,            // refused or stopped: the output has no room in the bag
		cook_interrupted = 54,         // the craft in hand ended (moved, hit, attacked or cast): nothing consumed
		// HB-0670: subject_item_id carries the PROFESSION id the placing item needs (not an item id).
		placement_requires_profession = 55, // refused: the placing item's profession is not learned
		// HB-0715 fishing (fishing_cast_request); a refused cast sends the notice alone, no fishing_state:
		fishing_not_water = 56,    // refused: the aimed point is not a water tile
		fishing_out_of_range = 57, // refused: the aimed point is beyond the attack reach circle
		fishing_bag_full = 58,     // refused: the cast only; the bag has room for no fish the catch table holds
		// HB-0767: a jail holds its prisoner for 3 minutes; a pad or Recall inside it is refused with this.
		map_locked = 59,           // refused: the jail lock has not run out yet
		// HB-0775 item requirements (game::check_requirements, against FULL stats); subject_item_id = the item id,
		// required_value = what it needs (a melee weapon's STR: its equip minimum). Only the first unmet is sent,
		// in the order level -> STR -> VIT -> DEX -> INT -> MAG -> SPI -> AGI:
		equip_requires_level = 60,
		equip_requires_str = 61,
		equip_requires_dex = 62,
		equip_requires_spi = 63,
		equip_requires_agi = 64,
		// A worn item no longer qualifies and went to the bag, or to the feet with the bag full ("<item> was
		// unequipped due to stat requirements not met."); subject_item_id = the item id, required_value 0.
		item_unequipped_requirements = 65,
		// HB-0775 round 2: the three further stats, same subject_item_id / required_value as 60-64.
		equip_requires_vit = 66,
		equip_requires_int = 67,
		equip_requires_mag = 68,
		// HB-0781: a map change into a level-capped map (maps.max_level, the barracks) was refused; the character stays
		// put. required_value = the lowest level refused (max_level + 1), subject_item_id 0.
		map_level_cap = 69,
		// HB-0788: level gold was paid into the purse (70) or, the bag being full, sent by system mail (71);
		// required_value = the gold (clamped to 65535 in the notice only), subject_item_id 0.
		level_gold_paid = 70,
		level_gold_mailed = 71,
		// HB-0790: a traveler's experience stopped at traveler_level_cap; required_value = the first level it cannot
		// reach (cap + 1), subject_item_id 0.
		traveler_level_cap = 72,
		// HB-0815: a herb gather start was refused: a weapon or tool is equipped (73), the bag has no room for the
		// herb's yield (74), or another player is already picking that plant (75). subject_item_id 0, required_value 0.
		herb_weapon_equipped = 73,
		herb_bag_full = 74,
		herb_in_use = 75,
		// HB-0834 alchemy: a brew was refused because the slots match no recipe the player could find (76) or the matched
		// recipe needs more skill (77, names no recipe); a recipe note was refused, its recipe already known (78); the
		// brew in hand was interrupted (79). subject_item_id 0, required_value 0.
		brew_no_reaction = 76,
		brew_beyond_skill = 77,
		recipe_already_known = 78,
		brew_interrupted = 79,
		// HB-0857 special abilities: the request found no worn ability item (80, subject 0); the ability is cooling
		// (81, required_value = seconds until ready, clamped) or already on (82, required_value = seconds left); a second
		// ability item was refused (83); an ability item was moved off at load (84). required_value 0 where not named.
		// 83 and 84 are RETIRED by HB-0843 (the special_ability uniqueness group sends 29 and 91): never sent.
		special_ability_none = 80,
		special_ability_cooling = 81,
		special_ability_already_active = 82,
		special_item_equip_limit = 83,
		special_item_unequipped = 84,
		// HB-0896 warehouse: a store needing a new row met a full tab (85); an expand found no further stage or a stale
		// next_stage (86); the bag holds less than the stage's cost (87, subject = the cost item); a take found no bag
		// room (88); a request came with no open warehouse, or the Shared tab is held by another of the account's
		// characters (89). subject_item_id 0 and required_value 0 where not named.
		warehouse_full = 85,
		warehouse_no_stage = 86,
		warehouse_cannot_afford = 87,
		warehouse_bag_full = 88,
		warehouse_not_open = 89,
		// HB-0845: the world cannot save just now (the database has been out of reach past
		// persistence.economy_pause_seconds); a buy, sale, buy-back, drop, pickup or warehouse move is refused, nothing
		// changed. subject_item_id 0, required_value 0.
		try_again_later = 90,
		// HB-0843: at world entry or a reload a character was over a uniqueness group's limit. 91: a worn extra went
		// into the bag (equipped scope). 92: a carried extra went to the mailbox as a system letter (owned scope).
		// subject_item_id = the item moved, required_value = the unique group id.
		unique_unequipped = 91,
		unique_mailed = 92,
	};

	// Server -> client: a brief reason an action was rejected (drop onto a full tile, pickup with a full bag,
	// pickup of another player's not-yet-released loot, ...). The client shows the matching lang.json line.
	struct action_notice
	{
		static constexpr message_id id = message_id::action_notice;

		std::uint16_t code = 0; // notice_code
		std::uint32_t subject_item_id = 0; // the item a notice names (not_enough_currency); 0 = none
		std::uint16_t required_value = 0;  // APPENDED (HB-0775): the value an equip_requires_* notice quotes; 0 = none

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<action_notice> deserialize(const message& received);
	};

	// One owned item INSTANCE: its row id, its definition (item_id, resolved from the items cache), quantity,
	// where it lives and its panel spot.
	struct inventory_item
	{
		std::uint64_t id = 0;      // hb_player player_items.id (the row; it changes on a move)
		std::uint32_t item_id = 0; // hb_world items(id) - the definition the client resolves from the items cache
		std::uint32_t quantity = 1; // stack size (u32 so gold reaches millions - the comma display expects it)
		std::uint8_t location = 0; // item_location enum: 0 inventory, 1 equipped, 2 storage
		std::uint8_t worn_slot = 0; // equip_position the piece occupies while equipped (10/11 for a ring); 0 = not worn
		std::int16_t pos_x = 0;    // inventory-panel-relative position (free-floating layout)
		std::int16_t pos_y = 0;
		std::uint16_t pos_z = 1;   // draw layer (stacking order on the panel; u16 since HB-0282)
		// per-instance durability (.claude/design/plans/completed/shop-dialog.md, phase 2a): 0 on a wearable = BROKEN
		// until repaired; 0/0 = indestructible
		std::uint16_t current_durability = 0;
		std::uint16_t max_durability = 0;
		// APPENDED (HB-0502): 1 once a soulbound_on_equip item was first worn (player_items.is_soulbound)
		std::uint8_t is_soulbound = 0;
		// APPENDED (HB-0597): player_items.color_id, this copy's dye (appearance_colors usage item); 0 = the item
		// type's own colour (items.color_id)
		std::uint16_t color_id = 0;
		// APPENDED (HB-0840): this copy's affix (0 = none); its values are those of the effect its affixes row names
		item_affix_block affix{};
		// APPENDED (HB-0840): this copy's after-tax unit value (the cache's sell_price with the affix's price rule);
		// meaningful only with an affix, 0 otherwise (the client keeps the cache's sell_price)
		std::int32_t unit_value = 0;
		// APPENDED (HB-0898): a whole copy's item_provenance.uiid, constant across every row it moves through; 0 = a
		// stack, which has none
		std::uint32_t uiid = 0;
	};

	// Server -> client: the full snapshot of a character's owned items, sent at entry and on every change; the
	// client replaces its whole view. Layout: u16 slot_limit, u16 slots_used, u16 count (<= max_inventory_items),
	// then count rows of inventory_item_wire_size. More rows than the bound is refused on both sides, never clamped.
	struct inventory_update
	{
		static constexpr message_id id = message_id::inventory_update;

		std::uint16_t slot_limit = 0; // the running items.inventory_max
		std::uint16_t slots_used = 0; // the slots the server counts (bag + worn rows, a stack one, currency none)
		std::vector<inventory_item> items; // the character's complete current inventory (bag + worn)

		// Whether the rows fit one frame; a sender checks it first, since serialize never drops a row.
		[[nodiscard]] bool fits() const
		{
			return items.size() <= max_inventory_items;
		}
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<inventory_update> deserialize(const message& received);
	};

	// --- mail (HB-0605) ---

	// A letter's text caps: VISIBLE characters under rich_text typed_syntax (a body '\n' counts as one), and the hard
	// byte caps on the wire and in hb_player mail_letters.
	inline constexpr std::size_t mail_subject_visible_size = 64;
	inline constexpr std::size_t mail_subject_wire_size = 256;
	inline constexpr std::size_t mail_body_visible_size = 512;
	inline constexpr std::size_t mail_body_wire_size = 2048;
	// The most line breaks a body may hold; the subject holds none.
	inline constexpr std::size_t mail_body_max_line_breaks = 32;
	// The attachments one letter carries, non-zero gold counting as one of them.
	inline constexpr std::size_t max_mail_attachments = 5;
	// The letters one mail_inbox shows (the oldest first); the rest wait in the table and appear as room frees.
	inline constexpr std::size_t max_mail_shown = 100;
	// The player letters an inbox may hold before a player send to it is refused (inbox_full). System, GM and returned
	// letters do not count.
	inline constexpr std::size_t max_mail_player_letters = 30;
	// What one player letter costs to send, in gold (the attachments cost nothing more).
	inline constexpr std::int64_t mail_postage_gold = 100;
	// A player letter goes back to its sender this long after it was sent: seven days.
	inline constexpr std::int64_t mail_expiry_seconds = 7 * 24 * 60 * 60;

	// Who sent a letter. Stored in hb_player mail_letters.sender_kind with the same values. Never renumber a value.
	enum class mail_sender_kind : std::uint8_t
	{
		player = 0,
		gm = 1,     // a GM in GM mode who ticked "send as GM": the GM icon and the sender's name
		system = 2, // the server itself (bag overflow, grants); no sender name
	};

	// What a mail_result answers. Never renumber a value.
	enum class mail_operation : std::uint8_t
	{
		send = 0,
		take = 1,
		delete_letter = 2,
		open = 3,
	};

	// Why a mail request went the way it did. Never renumber a value.
	enum class mail_reason : std::uint8_t
	{
		ok = 0,
		not_at_mailbox = 1,         // no open mailbox dialog in range
		no_such_character = 2,
		self = 3,                   // a letter to yourself
		other_faction = 4,          // player mail reaches the sender's own faction only (a traveler receives none)
		traveler = 5,               // a traveler sends no player mail
		cannot_receive = 6,         // the recipient ignores the sender
		inbox_full = 7,             // the recipient already holds max_mail_player_letters player letters
		too_many_attachments = 8,   // past max_mail_attachments, gold counting as one
		item_bound = 9,             // an attachment may not leave the character
		item_missing = 10,          // an attachment is not a bag item of the sender (or the letter lacks that item)
		not_enough_gold = 11,       // the postage plus the attached gold is more than the sender carries
		text_too_long = 12,         // past a visible or byte cap
		text_invalid = 13,          // a character outside the allowed set, or too many line breaks
		letter_gone = 14,           // no such letter in this inbox (taken, deleted or returned meanwhile)
		bag_full = 15,              // the attachment does not fit the bag (or the purse)
		take_attachments_first = 16, // a letter that cannot be returned keeps its attachments until they are taken
		not_gm = 17,                // as_gm asked by a session not in GM mode
		try_again = 18,             // the server could not check just now; nothing changed
		stack_full = 19,            // take: the player already carries a full stack of this item
		unique_held = 20,           // take (HB-0843): the item would pass an owned uniqueness group's limit
	};

	// mail_inbox_entry.flags
	inline constexpr std::uint8_t mail_flag_read = 0x01;
	inline constexpr std::uint8_t mail_flag_returned = 0x02;

	// Client -> server. No payload. Deserialize refuses trailing bytes.
	struct mail_inbox_request
	{
		static constexpr message_id id = message_id::mail_inbox_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_inbox_request> deserialize(const message& received);
	};

	// One letter as the inbox list shows it.
	struct mail_inbox_entry
	{
		std::uint64_t letter_id = 0;
		mail_sender_kind sender_kind = mail_sender_kind::player;
		std::string sender_name;          // <= character_name_size, RAW; empty for system mail
		std::string subject;              // <= mail_subject_wire_size bytes, rich_text source (typed_syntax)
		std::int64_t sent_at = 0;         // unix seconds
		std::int64_t expires_at = 0;      // unix seconds; 0 = never (system, GM and returned letters)
		std::uint8_t flags = 0;           // mail_flag_read | mail_flag_returned
		std::uint8_t attachment_count = 0; // items plus one for non-zero gold
		std::int64_t gold = 0;

		[[nodiscard]] bool operator==(const mail_inbox_entry&) const = default;
	};

	// Server -> the OWNER ONLY, after an inbox request and after every ok send, take or delete (and an arrival or a return
	// while the mailbox is open). Layout: u16 total_count (every letter held, may exceed the shown ones), u8 shown_count
	// (<= max_mail_shown), then per letter: u64 letter_id, u8 sender_kind, fixed character_name_size sender_name,
	// u16-length subject, i64 sent_at, i64 expires_at, u8 flags, u8 attachment_count, i64 gold. Oldest first.
	// Deserialize refuses a count over the cap, an unknown sender kind, a subject over its byte cap or trailing bytes.
	struct mail_inbox
	{
		static constexpr message_id id = message_id::mail_inbox;

		std::uint16_t total_count = 0;
		std::vector<mail_inbox_entry> letters;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_inbox> deserialize(const message& received);
	};

	// Client -> server. Layout: u64 letter_id. Deserialize refuses trailing bytes.
	struct mail_open_request
	{
		static constexpr message_id id = message_id::mail_open_request;

		std::uint64_t letter_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_open_request> deserialize(const message& received);
	};

	// Server -> the OWNER ONLY, after an ok open and after every ok take. Layout: u64 letter_id, u16-length body (<=
	// mail_body_wire_size bytes), i64 gold, u8 item_count (<= max_mail_attachments), then per item the inventory_item
	// row exactly as inventory_update carries it (inventory_item_wire_size bytes; location 3 = mail, the row_id is the
	// take handle). Deserialize refuses a count over the cap, a body over its byte cap or trailing bytes.
	struct mail_letter
	{
		static constexpr message_id id = message_id::mail_letter;

		std::uint64_t letter_id = 0;
		std::string body;
		std::int64_t gold = 0;
		std::vector<inventory_item> items;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_letter> deserialize(const message& received);
	};

	// The item_row_id that takes a letter's gold.
	inline constexpr std::uint64_t mail_take_gold = 0;

	// Client -> server. Layout: u64 letter_id, u64 item_row_id (mail_take_gold = the gold). Deserialize refuses trailing
	// bytes.
	struct mail_take_request
	{
		static constexpr message_id id = message_id::mail_take_request;

		std::uint64_t letter_id = 0;
		std::uint64_t item_row_id = mail_take_gold;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_take_request> deserialize(const message& received);
	};

	// Client -> server. Layout: u64 letter_id. The client confirms first when attachments remain (they go back to the
	// sender). Deserialize refuses trailing bytes.
	struct mail_delete_request
	{
		static constexpr message_id id = message_id::mail_delete_request;

		std::uint64_t letter_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_delete_request> deserialize(const message& received);
	};

	// Client -> server. Layout: fixed character_name_size recipient, u16-length subject, u16-length body, i64 gold,
	// u8 item_count (<= max_mail_attachments), u64 row_id each, u8 as_gm (0 or 1). The text and gold are RAW: the server
	// checks them (text_too_long, text_invalid, too_many_attachments with gold). Deserialize refuses a count over the
	// cap, an as_gm other than 0 or 1, or trailing bytes.
	struct mail_send_request
	{
		static constexpr message_id id = message_id::mail_send_request;

		std::string recipient_name; // <= character_name_size
		std::string subject;
		std::string body;
		std::int64_t gold = 0;
		std::vector<std::uint64_t> item_row_ids;
		std::uint8_t as_gm = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_send_request> deserialize(const message& received);
	};

	// Server -> the CALLER ONLY. Layout: u8 mail_operation, u8 mail_reason, u64 letter_id (0 for a send), fixed
	// character_name_size recipient (a send only: as resolved, or as typed when refused before resolving). An ok send,
	// take or delete is followed by a fresh mail_inbox (and a take by its mail_letter). Deserialize refuses an unknown
	// operation or trailing bytes; the reason passes unchecked so a client can fall back on one newer than it knows.
	struct mail_result
	{
		static constexpr message_id id = message_id::mail_result;

		mail_operation operation = mail_operation::send;
		mail_reason reason = mail_reason::ok;
		std::uint64_t letter_id = 0;
		std::string recipient_name;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_result> deserialize(const message& received);
	};

	// Server -> the OWNER ONLY, once the inbox has loaded at world entry and whenever the count changes (an arrival, an
	// open, a return), mailbox open or not. Layout: u16 unread_count (every unread letter held). Deserialize refuses
	// trailing bytes.
	struct mail_unread
	{
		static constexpr message_id id = message_id::mail_unread;

		std::uint16_t unread_count = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<mail_unread> deserialize(const message& received);
	};

	// One owned item's new durability (HB-0335).
	struct item_durability_entry
	{
		std::uint64_t row_id = 0;                // the owned item (player_items.id)
		std::uint16_t current_durability = 0;  // its durability now
	};

	// Server -> owner, at most once per tick: every owned item whose durability changed that tick without breaking,
	// last value per row_id. Breaking changes the bag, so it rides a full inventory_update instead.
	struct item_durability_update
	{
		static constexpr message_id id = message_id::item_durability_update;

		std::vector<item_durability_entry> items;

		[[nodiscard]] bool fits() const
		{
			return items.size() <= max_item_durability_entries;
		}
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<item_durability_update> deserialize(const message& received);
	};

	// Client -> server: the player dragged an owned item to a new panel position and layer; the server validates,
	// clamps and persists it (the client moved it optimistically).
	struct inventory_move_request
	{
		static constexpr message_id id = message_id::inventory_move_request;

		std::uint64_t row_id = 0;  // hb_player player_items.id of the dragged item
		std::int16_t pos_x = 0;  // new inventory-panel-relative position
		std::int16_t pos_y = 0;
		std::uint16_t pos_z = 1; // new draw layer (a grab raises the item to the front of the stack)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<inventory_move_request> deserialize(const message& received);
	};

	// Client -> server: equip one owned bag item; the server resolves the slot and its conflicts, persists, and
	// re-sends inventory_update.
	struct equip_request
	{
		static constexpr message_id id = message_id::equip_request;

		std::uint64_t row_id = 0; // hb_player player_items.id of the item to equip
		std::uint8_t target_slot = 0; // 0 = the server chooses; a ring may name right_finger (10) or left_finger (11)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<equip_request> deserialize(const message& received);
	};

	// Client -> server: take one equipped item off (back to the bag). The server persists and re-sends the full
	// inventory_update. Only the row_id travels.
	struct unequip_request
	{
		static constexpr message_id id = message_id::unequip_request;

		std::uint64_t row_id = 0; // hb_player player_items.id of the equipped item to take off

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<unequip_request> deserialize(const message& received);
	};

	// Client -> server: use one owned consumable; the server re-validates, checks the cooldown, runs the effect,
	// consumes a unit and re-sends inventory_update.
	struct use_item_request
	{
		static constexpr message_id id = message_id::use_item_request;

		std::uint64_t row_id = 0; // hb_player player_items.id of the item to use

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<use_item_request> deserialize(const message& received);
	};

	// Client -> server (HB-0597): use one owned item (a dye) on another owned item. Layout: u64 tool_row_id,
	// u64 target_row_id; trailing bytes are refused. A refusal spends nothing and answers with an action_notice.
	struct use_item_on_item_request
	{
		static constexpr message_id id = message_id::use_item_on_item_request;

		std::uint64_t tool_row_id = 0;   // player_items.id of the item being used (the dye)
		std::uint64_t target_row_id = 0; // player_items.id of the item it is used on (bag or worn)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<use_item_on_item_request> deserialize(const message& received);
	};

	// DEBUG aid: a creature spawn's home tile and spawn rectangle for the tile-tint overlay; sent by debug servers
	// only, once per map on enter/warp.
	struct creature_spawn_region
	{
		static constexpr message_id id = message_id::creature_spawn_region;

		std::int16_t anchor_x = 0;
		std::int16_t anchor_y = 0;
		std::int16_t rect_x = 0; // spawn rectangle top-left tile
		std::int16_t rect_y = 0;
		std::int16_t rect_w = 0; // extent in tiles
		std::int16_t rect_h = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<creature_spawn_region> deserialize(const message& received);
	};

	// A static map object inside the interest area. Objects never move; display_id indexes objects.pak
	// (object_sheet_cell_of) and object_id keys the client's object map. gameobject_id is the placement's catalog
	// type (hb_world gameobjects.id; several types may share one display_id), appended last (HB-0326).
	struct object_appeared
	{
		static constexpr message_id id = message_id::object_appeared;

		std::uint32_t object_id = 0;
		std::uint16_t display_id = 0;
		std::int16_t x = 0;
		std::int16_t y = 0;
		std::uint32_t gameobject_id = 0; // the gameobject_interactions cache is keyed by it
		std::uint8_t felled = 0; // APPENDED (HB-0750): 1 = a felled static tree, drawn as its stump; not strikable, still blocks

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_appeared> deserialize(const message& received);
	};

	// A known map object left the client's interest area. The client drops it.
	struct object_vanished
	{
		static constexpr message_id id = message_id::object_vanished;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_vanished> deserialize(const message& received);
	};

	//============================================================================
	// click-to-use game objects (HB-0326)
	//============================================================================
	// Range is Chebyshev tiles from the player's tile to the object's anchor; the server alone closes a window on
	// range, so client and server never disagree at the boundary.

	// Client -> server: use this streamed object (sent once the player is within the type's use_range; the server
	// re-validates everything). A refusal comes back as action_notice; a stale or forged id is dropped silently.
	struct object_interact_request
	{
		static constexpr message_id id = message_id::object_interact_request;

		std::uint32_t object_id = 0; // object_appeared.object_id (the server instance id)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_interact_request> deserialize(const message& received);
	};

	// Server -> client: the object's window is open. One object window at a time; opening it ends an NPC conversation.
	struct object_dialog_open
	{
		static constexpr message_id id = message_id::object_dialog_open;

		std::uint32_t object_id = 0;
		std::uint8_t dialog_kind = 0; // hb::shared::game::gameobject_dialog_kind

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_dialog_open> deserialize(const message& received);
	};

	// Client -> server: the player closed the object's window (Close or Escape). Answered with object_dialog_end.
	struct object_dialog_close_request
	{
		static constexpr message_id id = message_id::object_dialog_close_request;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_dialog_close_request> deserialize(const message& received);
	};

	// Why an object window ended. Wire enum: stable values, never renumbered.
	enum class object_dialog_end_reason : std::uint8_t
	{
		closed = 1,       // the player closed it (the answer to object_dialog_close_request)
		out_of_range = 2, // a step took the player beyond the type's use_range
		object_gone = 3,  // the object is no longer there
		superseded = 4,   // another interaction opened (an NPC conversation, another object)
		player_state = 5, // the player died or warped
	};

	// Server -> client: the object's window is over. The client ignores one for an object it has no window open on.
	struct object_dialog_end
	{
		static constexpr message_id id = message_id::object_dialog_end;

		std::uint32_t object_id = 0;
		std::uint8_t reason = 0; // object_dialog_end_reason

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<object_dialog_end> deserialize(const message& received);
	};

	//============================================================================
	// placed game objects (HB-0660) and cooking at stations (HB-0661)
	//============================================================================

	// Client -> server: place the item's gameobject on the tile. Layout: u64 item_row_id, i16 x, i16 y. Deserialize
	// refuses trailing bytes. A refusal is an action_notice (placement_blocked / placement_not_adjacent); success has
	// no notice, the object streams in.
	struct place_gameobject_request
	{
		static constexpr message_id id = message_id::place_gameobject_request;

		std::uint64_t item_row_id = 0;
		std::int16_t x = 0;
		std::int16_t y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<place_gameobject_request> deserialize(const message& received);
	};

	// placed_object_lifetime_entry.flags bits.
	inline constexpr std::uint8_t placed_object_flag_yours = 0x01;

	// The most entries one placed_object_lifetimes message carries (a u8 count).
	inline constexpr std::size_t max_placed_object_lifetimes = 0xff;

	// One placed object's remaining life; the client counts it down locally.
	struct placed_object_lifetime_entry
	{
		std::uint32_t object_id = 0;    // object_appeared.object_id
		std::uint32_t remaining_ms = 0; // until it despawns; the tail after a replace or Despawn is 5000
		std::uint8_t flags = 0;         // placed_object_flag_*

		[[nodiscard]] bool operator==(const placed_object_lifetime_entry&) const = default;
	};

	// Server -> a viewer: bundled. Layout: u8 count, count x {u32 object_id, u32 remaining_ms, u8 flags}. Sent with
	// each appear batch for placed objects, and again to every viewer when a timer is cut to the tail. No periodic
	// resync.
	struct placed_object_lifetimes
	{
		static constexpr message_id id = message_id::placed_object_lifetimes;

		std::vector<placed_object_lifetime_entry> entries;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<placed_object_lifetimes> deserialize(const message& received);
	};

	// Client -> server (HB-0678): a GM middle-clicked this tile - step me there, as the Teleport spell does. Layout:
	// u16 tile_x, u16 tile_y; trailing bytes refused. The server checks the role and the /teleport toggle on every
	// request and drops a refused one silently; a bad tile answers action_notice no_valid_target.
	struct gm_teleport_request
	{
		static constexpr message_id id = message_id::gm_teleport_request;

		std::uint16_t tile_x = 0;
		std::uint16_t tile_y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<gm_teleport_request> deserialize(const message& received);
	};

	// Server -> everyone who sees either end, each exactly once, the mover included (HB-0678): a GM click-teleport moved
	// <mover_id> from one tile to another on the same map - play the depart art at `from` and the arrive art at `to`.
	// Carries no effect id: the art is the client's own (its gm_teleport effects record). Layout: u32 mover_id,
	// u16 from_x, u16 from_y, u16 to_x, u16 to_y, u8 direction (the mover's facing, kept by the exact landing);
	// trailing bytes refused. The move itself streams as for any warp.
	struct gm_teleport_visual
	{
		static constexpr message_id id = message_id::gm_teleport_visual;

		std::uint32_t mover_id = 0;
		std::uint16_t from_x = 0;
		std::uint16_t from_y = 0;
		std::uint16_t to_x = 0;
		std::uint16_t to_y = 0;
		std::uint8_t direction = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<gm_teleport_visual> deserialize(const message& received);
	};

#ifdef DEF_CLAUDE_TESTING
	// agent_flags bits (HB-0723). Every other bit is ignored.
	inline constexpr std::uint8_t agent_flag_bot = 0x01; // bit 0: this client is an MCP-driven testing agent
	// bit 1 (HB-0724): god mode - no harm lands and no creature hunts it. Honoured only with bit 0 set.
	inline constexpr std::uint8_t agent_flag_god = 0x02;

	// Client -> server (Debug builds only, DEF_CLAUDE_TESTING on BOTH sides; a Release server has no such id): the
	// session's agent flags. 1 byte payload: u8 flags (agent_flag_bot = bit 0); sent again to change, 0 clears. Trailing
	// bytes refused. The server announces a bot as gm_mode_bot (gm_mode_gm wins); never persisted.
	struct agent_flags
	{
		static constexpr message_id id = message_id::agent_flags;

		std::uint8_t flags = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<agent_flags> deserialize(const message& received);
	};

	// HB-0753 caps on the debug teleport table: one map's rows, and the loaded maps. Far above the seeded data.
	inline constexpr std::size_t max_debug_teleport_rows = 1000;
	inline constexpr std::size_t max_debug_teleport_maps = 200;
	// dest_x / dest_y of a row that leads to the destination map's spawn point (map_service.h map_teleport).
	inline constexpr std::int16_t debug_teleport_spawn_coord = -1;
	inline constexpr std::size_t debug_teleport_row_wire_size = 12; // i16 x, i16 y, u32 dest map, i16 x, i16 y
	// u32 id + u16 name length + the name + u16 width + u16 height
	inline constexpr std::size_t debug_map_entry_wire_size = 4 + 2 + map_name_size + 2 + 2;
	static_assert(2 + 4 + 2 + max_debug_teleport_rows * debug_teleport_row_wire_size + 2 +
	                      max_debug_teleport_maps * debug_map_entry_wire_size <=
	                  max_payload_size,
	              "the debug teleport table fits one message at its caps");

	// Client -> server (Debug builds only): send me the teleport rows of my current map and the list of loaded maps.
	// Empty body, trailing bytes refused. Answered with debug_teleport_table; dropped silently outside the world.
	struct debug_teleport_query
	{
		static constexpr message_id id = message_id::debug_teleport_query;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<debug_teleport_query> deserialize(const message& received);
	};

	// One teleport row as booted. dest_x / dest_y of debug_teleport_spawn_coord = the destination map's spawn.
	struct debug_teleport_row
	{
		std::int16_t x = 0;
		std::int16_t y = 0;
		std::uint32_t dest_map_id = 0;
		std::int16_t dest_x = 0;
		std::int16_t dest_y = 0;
	};

	// One loaded map: its id, internal name (the wire carries the INTERNAL name) and tile size.
	struct debug_map_entry
	{
		std::uint32_t map_id = 0;
		std::string name; // <= map_name_size
		std::uint16_t width = 0;
		std::uint16_t height = 0;
	};

	// Server -> the caller only (Debug builds only). Layout: u32 map_id (the caller's current map); u16 row count, then
	// per row i16 x, i16 y, u32 dest_map_id, i16 dest_x, i16 dest_y; u16 map count, then per map u32 map_id, string
	// name (u16 length + bytes), u16 width, u16 height. A count over its cap, a short read or trailing bytes is refused.
	struct debug_teleport_table
	{
		static constexpr message_id id = message_id::debug_teleport_table;

		std::uint32_t map_id = 0;
		std::vector<debug_teleport_row> rows;
		std::vector<debug_map_entry> maps;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<debug_teleport_table> deserialize(const message& received);
	};
#endif

	// Client -> server: the OWNER sends the placed object into its tail. Layout: u32 object_id. Trailing bytes
	// refused. Dropped silently when not the owner's or already in the tail.
	struct despawn_placed_object_request
	{
		static constexpr message_id id = message_id::despawn_placed_object_request;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<despawn_placed_object_request> deserialize(const message& received);
	};

	// cook_request.count is 1..this.
	inline constexpr std::uint16_t cook_count_max = 999;

	// Client -> server: cook a recipe `count` times at the open station. Layout: u32 object_id, u32 recipe_id, u16
	// count. Deserialize refuses trailing bytes and a count outside 1..cook_count_max.
	struct cook_request
	{
		static constexpr message_id id = message_id::cook_request;

		std::uint32_t object_id = 0;
		std::uint32_t recipe_id = 0;
		std::uint16_t count = 1;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cook_request> deserialize(const message& received);
	};

	// Client -> server: stop the craft in hand. Layout: u32 object_id. Trailing bytes refused.
	struct cook_cancel_request
	{
		static constexpr message_id id = message_id::cook_cancel_request;

		std::uint32_t object_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cook_cancel_request> deserialize(const message& received);
	};

	// cook_progress.state. Wire enum: stable values.
	enum class cook_state : std::uint8_t
	{
		started = 0,   // a craft began (remaining counts it); the bar runs cook_ms
		succeeded = 1, // one craft finished and its output was granted
		failed = 2,    // one craft finished and its inputs were lost
		finished = 3,  // the batch is done
		cancelled = 4, // the batch ended early (cancel, interrupt, a gate failed); the craft in hand consumed nothing
	};

	// Server -> the CALLER ONLY. Layout: u8 state (cook_state), u32 recipe_id, u16 remaining (crafts left, the one
	// now running included for `started`), u16 cook_ms. Sent at the start, after each craft (before the
	// inventory_update it causes) and at the end. Trailing bytes refused; the state passes unchecked.
	struct cook_progress
	{
		static constexpr message_id id = message_id::cook_progress;

		cook_state state = cook_state::started;
		std::uint32_t recipe_id = 0;
		std::uint16_t remaining = 0;
		std::uint16_t cook_ms = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<cook_progress> deserialize(const message& received);
	};

	// HB-0715 FISHING. Every x, y below is a WORLD PIXEL (the bobber sits exactly where the player clicked); the
	// server checks the tile under it (px / tile_pixels) for water and the attack reach circle.

	// Client -> server: cast the rod at this point. Layout: u64 rod_row_id, i16 x, i16 y; trailing bytes refused. A cast
	// while a line is out replaces it (cancelled/interrupted, then accepted). A refused cast answers an action_notice
	// alone (fishing_not_water, fishing_out_of_range, fishing_bag_full, profession_not_learned,
	// profession_tool_required, item_broken), never a fishing_state.
	struct fishing_cast_request
	{
		static constexpr message_id id = message_id::fishing_cast_request;

		std::uint64_t rod_row_id = 0; // player_items.id of the rod in the bag
		std::int16_t x = 0;
		std::int16_t y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<fishing_cast_request> deserialize(const message& received);
	};

	// Client -> server: strike. Layout: u16 event_seq, the newest fishing_state event_seq the client saw. Trailing bytes
	// refused. The current line's pull seq, in time, is a catch; any other issued seq is spooked (a strike on a nibble,
	// or before any pull, including before the first nibble); a seq above the newest issued is dropped and logged.
	struct fishing_strike_request
	{
		static constexpr message_id id = message_id::fishing_strike_request;

		std::uint16_t event_seq = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<fishing_strike_request> deserialize(const message& received);
	};

	// Client -> server: reel the line in. No payload; trailing bytes refused. Answered fishing_state cancelled/none.
	struct fishing_cancel_request
	{
		static constexpr message_id id = message_id::fishing_cancel_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<fishing_cancel_request> deserialize(const message& received);
	};

	// fishing_state.state. Wire enum: stable values.
	enum class fishing_line_state : std::uint8_t
	{
		accepted = 0,  // the cast landed; the bobber floats at (x, y)
		nibble = 1,    // a dip: striking now spooks the fish
		pull = 2,      // the real pull: the bobber is under for window_ms; strike now
		caught = 3,    // item_id is in the bag (the inventory_update follows); the line is in
		lost = 4,      // reason says how; the line is in
		cancelled = 5, // reason says how; the line is in
	};

	// fishing_state.reason. Wire enum: stable values.
	enum class fishing_end_reason : std::uint8_t
	{
		none = 0,        // every non-ending state, and a cancel the player asked for
		spooked = 1,     // lost: struck on a nibble or before any pull
		missed = 2,      // lost: the pull window passed with no strike
		bag_full = 3,    // lost: a fish was caught but the bag filled during the wait (never a cast refusal)
		interrupted = 4, // cancelled: moved, hit, swung, cast, died, warped, the rod left the bag, or a recast
	};

	// Server -> the OWNER ONLY, immediate. Layout: u8 state (fishing_line_state), u8 reason (fishing_end_reason),
	// u16 event_seq, i16 x, i16 y (the bobber's world pixel, on every state), u16 window_ms (pull only, else 0),
	// u32 item_id (caught only, else 0) = 14 bytes. event_seq rises for the whole session and never resets per cast.
	// Trailing bytes refused; the enums pass unchecked.
	struct fishing_state
	{
		static constexpr message_id id = message_id::fishing_state;

		fishing_line_state state = fishing_line_state::accepted;
		fishing_end_reason reason = fishing_end_reason::none;
		std::uint16_t event_seq = 0;
		std::int16_t x = 0;
		std::int16_t y = 0;
		std::uint16_t window_ms = 0;
		std::uint32_t item_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<fishing_state> deserialize(const message& received);
	};

	// fishing_bobber_entry.state. Wire enum: stable values.
	enum class fishing_bobber_state : std::uint8_t
	{
		floating = 0, // out and floating (the client may play cosmetic dips)
		under = 1,    // the real pull: drawn fully under
		gone = 2,     // the line is in; remove the bobber
	};

	// The most entries one fishing_bobbers message carries (a u8 count).
	inline constexpr std::size_t max_fishing_bobbers = 0xff;

	struct fishing_bobber_entry
	{
		std::uint32_t owner_id = 0; // the fishing player's entity id
		std::int16_t x = 0;         // world pixel
		std::int16_t y = 0;
		fishing_bobber_state state = fishing_bobber_state::floating;

		[[nodiscard]] bool operator==(const fishing_bobber_entry&) const = default;
	};

	// Server -> a viewer: bundled once per viewer per tick, split into further messages past max_fishing_bobbers
	// entries. Layout: u8 count, count x {u32 owner_id, i16 x, i16 y, u8 state} = 1 + 9 per entry. Sent when a bobber
	// changes (cast, pull, end) and when a fishing player comes into view; never to the bobber's owner (fishing_state
	// drives it), and a non-gone entry only for an owner the viewer knows. A bobber also leaves with its owner's
	// disappear; an entry for an unknown owner is ignored. Trailing bytes refused.
	struct fishing_bobbers
	{
		static constexpr message_id id = message_id::fishing_bobbers;

		std::vector<fishing_bobber_entry> entries;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<fishing_bobbers> deserialize(const message& received);
	};

	// --- HB-0815 herbalism: a gather starts with object_interact_request on a herb plant ---

	// Client -> server: stop the gather in hand. No payload; trailing bytes refused. Answered herb_gather_state
	// cancelled / reason none; dropped silently when no gather runs.
	struct herb_gather_cancel_request
	{
		static constexpr message_id id = message_id::herb_gather_cancel_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<herb_gather_cancel_request> deserialize(const message& received);
	};

	// herb_gather_state.state. Wire enum: stable values.
	enum class herb_gather_phase : std::uint8_t
	{
		started = 0,   // the 2 s pick began on object_id; gather_ms says how long
		gathered = 1,  // item_id x qty went into the bag (the inventory_update follows); the plant is used up
		ruined = 2,    // the roll failed: nothing granted (item_id names the herb); the plant is used up
		cancelled = 3, // reason says why; the plant is untouched
	};

	// herb_gather_state.reason. Wire enum: stable values.
	enum class herb_gather_end_reason : std::uint8_t
	{
		none = 0,        // every non-cancel phase, and a cancel the player asked for (herb_gather_cancel_request)
		interrupted = 1, // moved, attacked, cast, was hit, died, warped, clicked another object / NPC / ground item, equipped
		bag_full = 2,    // the bag filled during the pick; no roll was made
		gone = 3,        // the plant left the world during the pick (a GM despawn, a map unload)
	};

	// Server -> the OWNER ONLY, immediate. Layout: u8 state, u8 reason, u32 object_id, u32 item_id (gathered and ruined,
	// else 0), u16 qty (gathered, else 0), u16 gather_ms (started, else 0) = 14 bytes. Trailing bytes refused; the enums
	// pass unchecked.
	struct herb_gather_state
	{
		static constexpr message_id id = message_id::herb_gather_state;

		herb_gather_phase state = herb_gather_phase::started;
		herb_gather_end_reason reason = herb_gather_end_reason::none;
		std::uint32_t object_id = 0;
		std::uint32_t item_id = 0;
		std::uint16_t qty = 0;
		std::uint16_t gather_ms = 0;

		[[nodiscard]] bool operator==(const herb_gather_state&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<herb_gather_state> deserialize(const message& received);
	};

	// herb_gather_motion_entry.phase. Wire enum: stable values.
	enum class herb_motion_phase : std::uint8_t
	{
		hold = 0,   // play entity_action::pickup to frame index 1 (its second frame) and hold it there
		finish = 1, // play the rest of the pickup (frames 2..3), then the stand pose
	};

	// The most entries one herb_gather_motions message carries (a u8 count).
	inline constexpr std::size_t max_herb_gather_motions = 0xff;

	struct herb_gather_motion_entry
	{
		std::uint32_t entity_id = 0; // the gathering player
		herb_motion_phase phase = herb_motion_phase::hold;
		std::uint8_t direction = 0;  // 0-7, facing the plant (hold; repeated on finish)

		[[nodiscard]] bool operator==(const herb_gather_motion_entry&) const = default;
	};

	// Server -> a viewer: bundled once per viewer per tick, split past max_herb_gather_motions. Layout: u8 count, count x
	// {u32 entity_id, u8 phase, u8 direction} = 1 + 6 per entry. Never sent to the gatherer (herb_gather_state drives
	// it). A hold also goes to a viewer that sees a holding gatherer appear. An unknown entity_id is ignored.
	// Trailing bytes refused.
	struct herb_gather_motions
	{
		static constexpr message_id id = message_id::herb_gather_motions;

		std::vector<herb_gather_motion_entry> entries;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<herb_gather_motions> deserialize(const message& received);
	};

	// --- HB-0834 alchemy: the bowl is an item; every message is owner-only and none goes to viewers ---

	// The most ingredient types one brew holds: the cauldron's six star points.
	inline constexpr std::size_t brew_slot_count_max = 6;
	// One slot's most units per brew; the schema's recipe_item_qty_max (a recipe line's cap) takes its value from this.
	inline constexpr std::uint16_t brew_slot_qty_max = 999;

	// Server -> the OWNER ONLY, immediate: the bowl use passed; open the alchemy dialog on this bowl. Layout: u64
	// bowl_row_id. Trailing bytes refused. The client sends bowl_row_id back on every probe and brew.
	struct alchemy_open
	{
		static constexpr message_id id = message_id::alchemy_open;

		std::uint64_t bowl_row_id = 0; // hb_player player_items.id of the bowl in the bag

		[[nodiscard]] bool operator==(const alchemy_open&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<alchemy_open> deserialize(const message& received);
	};

	// known_recipes.learned_how. Wire enum: stable values.
	enum class recipe_learned_how : std::uint8_t
	{
		sync = 0,       // a plain snapshot: world entry, an unlearn, a GM change. No feed line
		starter = 1,    // the starter set was granted (the profession was just learned). No feed line
		discovered = 2, // learned_recipe_id was found by brewing it
		note = 3,       // learned_recipe_id was read from a recipe note
	};

	struct known_recipe_entry
	{
		std::uint32_t recipe_id = 0;
		std::uint16_t required_skill = 0;
		std::uint16_t brew_ms = 0;                 // recipes.cook_ms
		std::vector<recipe_item_cache_row> inputs; // 1..brew_slot_count_max, sorted by item_id
		recipe_item_cache_row output;              // exactly one

		[[nodiscard]] bool operator==(const known_recipe_entry&) const = default;
	};

	// Server -> the OWNER ONLY. The COMPLETE private book of one profession (Alchemy, 6, today); a newer snapshot
	// replaces the older whole. Layout:
	//   u16 profession_id, u8 learned_how, u32 learned_recipe_id (0 for sync / starter),
	//   u8 known_count, known_count x {u32 recipe_id, u16 required_skill, u16 brew_ms, u8 input_count,
	//                                  input_count x {u32 item_id, u16 qty}, u32 output_item_id, u16 output_qty},
	//   u8 unknown_count, unknown_count x {u16 required_skill}  (ascending; nothing else about the recipe),
	//   u16 reagent_count, reagent_count x {u32 item_id}         (ascending; every item any recipe of it uses).
	// Trailing bytes refused; an input_count of 0 or above brew_slot_count_max refuses the message.
	struct known_recipes
	{
		static constexpr message_id id = message_id::known_recipes;

		std::uint16_t profession_id = 0;
		recipe_learned_how learned_how = recipe_learned_how::sync;
		std::uint32_t learned_recipe_id = 0;
		std::vector<known_recipe_entry> known;
		std::vector<std::uint16_t> unknown_required_skills;
		std::vector<std::uint32_t> reagent_item_ids;

		[[nodiscard]] bool operator==(const known_recipes&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<known_recipes> deserialize(const message& received);
	};

	// Client -> server: ask what the slots' ingredient TYPES make (counts are never sent). Layout: u8 seq, u64
	// bowl_row_id, u8 count (0..brew_slot_count_max), count x u32 item_id (distinct). Trailing bytes, a count above the
	// cap and a repeated item_id are refused. Answered by brew_probe_result with the same seq.
	struct brew_probe_request
	{
		static constexpr message_id id = message_id::brew_probe_request;

		std::uint8_t seq = 0;
		std::uint64_t bowl_row_id = 0;
		std::vector<std::uint32_t> item_ids;

		[[nodiscard]] bool operator==(const brew_probe_request&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<brew_probe_request> deserialize(const message& received);
	};

	// brew_probe_result.answer. Wire enum: stable values.
	enum class brew_probe_answer : std::uint8_t
	{
		nothing = 0, // no recipe the player could find has exactly these types
		maybe = 1,   // an UNKNOWN discoverable recipe has exactly these types: "Something stirs in the brew"
		known = 2,   // a KNOWN recipe has exactly these types; recipe_id names it
	};

	// Server -> the CALLER ONLY. Layout: u8 seq (echoed), u8 answer, u32 recipe_id (known only, else 0) = 6 bytes.
	// Trailing bytes refused; the enum passes unchecked.
	struct brew_probe_result
	{
		static constexpr message_id id = message_id::brew_probe_result;

		std::uint8_t seq = 0;
		brew_probe_answer answer = brew_probe_answer::nothing;
		std::uint32_t recipe_id = 0;

		[[nodiscard]] bool operator==(const brew_probe_result&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<brew_probe_result> deserialize(const message& received);
	};

	struct brew_slot
	{
		std::uint32_t item_id = 0;
		std::uint16_t qty = 0; // 1..brew_slot_qty_max per brew

		[[nodiscard]] bool operator==(const brew_slot&) const = default;
	};

	// Client -> server: brew the slot contents `count` times. Layout: u64 bowl_row_id, u16 count (1..cook_count_max), u8
	// slot_count (1..brew_slot_count_max), slot_count x {u32 item_id, u16 qty}. Deserialize refuses trailing bytes, a
	// count or slot_count out of range, a qty of 0 or above brew_slot_qty_max, and a repeated item_id. The slot order
	// is not meaningful.
	struct brew_request
	{
		static constexpr message_id id = message_id::brew_request;

		std::uint64_t bowl_row_id = 0;
		std::uint16_t count = 1;
		std::vector<brew_slot> slots;

		[[nodiscard]] bool operator==(const brew_request&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<brew_request> deserialize(const message& received);
	};

	// Client -> server: stop the brew in hand. No payload; trailing bytes refused. Answered brew_progress cancelled /
	// reason none; dropped silently when no brew runs.
	struct brew_cancel_request
	{
		static constexpr message_id id = message_id::brew_cancel_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<brew_cancel_request> deserialize(const message& received);
	};

	// brew_progress.state. Wire enum: stable values.
	enum class brew_state : std::uint8_t
	{
		started = 0,   // a brew began; the bar runs brew_ms. remaining counts it
		brewed = 1,    // one brew succeeded: output_item_id x output_qty went into the bag (inventory_update follows)
		ruined = 2,    // one brew failed: its ingredients are gone, nothing granted
		finished = 3,  // the batch is done
		cancelled = 4, // the batch ended early; reason says why; the brew in hand consumed nothing
	};

	// brew_progress.reason. Wire enum: stable values.
	enum class brew_end_reason : std::uint8_t
	{
		none = 0,        // every non-cancel state, and a cancel the player asked for (brew_cancel_request)
		interrupted = 1, // moved, attacked, cast, was hit, died, warped, equipped, started another action
		refused = 2,     // a gate failed before the next brew (the action_notice sent with it says which)
	};

	// Server -> the CALLER ONLY, immediate. Layout: u8 state, u8 reason, u32 recipe_id, u32 output_item_id, u16
	// output_qty, u16 remaining, u16 brew_ms = 16 bytes. recipe_id is 0 while the recipe is UNKNOWN to the player (a
	// discovery attempt) and real from `brewed` on. output_item_id / output_qty are set on `brewed` only. Trailing
	// bytes refused; the enums pass unchecked.
	struct brew_progress
	{
		static constexpr message_id id = message_id::brew_progress;

		brew_state state = brew_state::started;
		brew_end_reason reason = brew_end_reason::none;
		std::uint32_t recipe_id = 0;
		std::uint32_t output_item_id = 0;
		std::uint16_t output_qty = 0;
		std::uint16_t remaining = 0;
		std::uint16_t brew_ms = 0;

		[[nodiscard]] bool operator==(const brew_progress&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<brew_progress> deserialize(const message& received);
	};

	// Client -> server (HB-0857 W.1): switch on the worn item's special ability. No payload; trailing bytes refused. The
	// server resolves the one worn ability item; a refusal is an action_notice (80-82), success a special_ability_state.
	struct special_ability_request
	{
		static constexpr message_id id = message_id::special_ability_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<special_ability_request> deserialize(const message& received);
	};

	// special_ability_state.phase. Wire enum: stable values.
	enum class special_ability_phase : std::uint8_t
	{
		none = 0,    // no ability item is worn
		cooling = 1, // worn, waiting; remaining_ms until ready
		ready = 2,   // worn, may be switched on
		active = 3,  // switched on; remaining_ms until it ends
	};

	// special_ability_state.cause: what moved the state. Wire enum: stable values.
	enum class special_ability_cause : std::uint8_t
	{
		worn = 1,      // the item went on (an actual equip)
		activated = 2, // the wearer switched it on
		expired = 3,   // the active window ended; the cooldown runs
		ready = 4,     // the cooldown ended
		removed = 5,   // the item came off
		gm_ready = 6,  // a GM /abilityready ended the cooldown
		restored = 7,  // the state re-sent at world entry or after a content reload (HB-0869): no equip happened
	};

	// Server -> the OWNER ONLY, event-driven (W.1). Layout: u8 phase, u8 cause, u16 effect_id, u16 item_id, u32
	// remaining_ms = 10 bytes. effect_id / item_id are 0 with phase none; remaining_ms is 0 unless cooling or active.
	// The client turns remaining_ms into a deadline on receipt; no refresh is sent. Trailing bytes refused.
	struct special_ability_state
	{
		static constexpr message_id id = message_id::special_ability_state;

		special_ability_phase phase = special_ability_phase::none;
		special_ability_cause cause = special_ability_cause::removed;
		std::uint16_t effect_id = 0; // the ability's item_effects id
		std::uint16_t item_id = 0;   // the worn ability item's type id
		std::uint32_t remaining_ms = 0;

		[[nodiscard]] bool operator==(const special_ability_state&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<special_ability_state> deserialize(const message& received);
	};
	// special_ability_state's payload size in bytes.
	inline constexpr std::size_t special_ability_state_payload_bytes = 10;

	//============================================================================
	// warehouse (HB-0896; .claude/design/plans/warehouse_contracts.md sect. A)
	//============================================================================
	// Opened inside the NPC interaction (Howard's offering kind 10); every message is owner-only and immediate. A tab
	// changes by ONE snapshot of that tab, never a message per row.

	// The warehouse tab, on the wire and in hb_world warehouse_stages.tab. Wire enum: stable values.
	enum class warehouse_tab : std::uint8_t
	{
		character = 1, // this character's own storage (player_items.character_id = the character)
		shared = 2,    // the account's storage (player_items.character_id IS NULL)
	};
	[[nodiscard]] constexpr bool is_warehouse_tab(std::uint8_t value)
	{
		return value == static_cast<std::uint8_t>(warehouse_tab::character) ||
		       value == static_cast<std::uint8_t>(warehouse_tab::shared);
	}

	// The most stages one tab may define past stage 0 (the base); warehouse_stages.stage is 0..this.
	inline constexpr std::size_t warehouse_stages_max = 32;
	// One stage entry on the wire: u16 slots, u32 cost_item_id, u32 cost_quantity.
	inline constexpr std::size_t warehouse_stage_wire_size = 10;
	// One tab state's fixed part: u8 tab, u8 bought_stage, u8 stage count, u16 row count.
	inline constexpr std::size_t warehouse_tab_header_size = 5;
	// warehouse_open's fixed part: the u16 id and u32 offering_id.
	inline constexpr std::size_t warehouse_open_header_size = 6;
	// The most rows one tab may hold or send: warehouse_open carries both tabs, so two full tabs fit one frame. The
	// server refuses a stages table whose base and every stage add up past it (measured 2026-11-08: a 1000-row cap
	// would not fit max_payload_size; HB-0898: 600 rows stopped fitting once a row gained its u32 uiid).
	inline constexpr std::size_t warehouse_rows_max = 590;
	inline constexpr std::size_t warehouse_tab_max_bytes =
		warehouse_tab_header_size + (warehouse_stages_max + 1) * warehouse_stage_wire_size +
		warehouse_rows_max * inventory_item_wire_size;
	static_assert(warehouse_open_header_size + 2 * warehouse_tab_max_bytes <= max_payload_size,
	              "a warehouse_open with both tabs full must fit one frame");

	struct warehouse_stage_entry
	{
		std::uint16_t slots = 0;         // the rows this stage adds (stage 0: the base size)
		std::uint32_t cost_item_id = 0;  // hb_world items.id paid for it; 0 for stage 0
		std::uint32_t cost_quantity = 0; // how many; 0 for stage 0

		[[nodiscard]] bool operator==(const warehouse_stage_entry&) const = default;
	};

	// One tab as the client shows it. Layout: u8 tab, u8 bought_stage, u8 stage count (<= warehouse_stages_max + 1),
	// stage entries, u16 row count (<= warehouse_rows_max), then inventory_item rows (location 2, positions 0). Rows
	// go in the order the server's load returned them, a new row last; the client sorts its own view.
	struct warehouse_tab_state
	{
		warehouse_tab tab = warehouse_tab::character;
		std::uint8_t bought_stage = 0;               // 0 = base only
		std::vector<warehouse_stage_entry> stages;   // [0] = the base, then 1..N
		std::vector<inventory_item> rows;

		// Whether the lists are within their bounds; a sender checks it first.
		[[nodiscard]] bool fits() const
		{
			return stages.size() <= warehouse_stages_max + 1 && rows.size() <= warehouse_rows_max;
		}
	};

	// Client -> server: open the warehouse behind this offering of the NPC the player is talking to. Layout: u32
	// offering_id. Trailing bytes refused.
	struct warehouse_open_request
	{
		static constexpr message_id id = message_id::warehouse_open_request;

		std::uint32_t offering_id = 0; // npc_offerings.id (kind = warehouse)

		[[nodiscard]] bool operator==(const warehouse_open_request&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<warehouse_open_request> deserialize(const message& received);
	};

	// Server -> the OWNER ONLY: the warehouse is open. Layout: u32 offering_id, tab state character, tab state shared.
	// Trailing bytes refused.
	struct warehouse_open
	{
		static constexpr message_id id = message_id::warehouse_open;

		std::uint32_t offering_id = 0;
		warehouse_tab_state character{.tab = warehouse_tab::character};
		warehouse_tab_state shared{.tab = warehouse_tab::shared};

		[[nodiscard]] bool fits() const
		{
			return character.fits() && shared.fits();
		}
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<warehouse_open> deserialize(const message& received);
	};

	// Client -> server: move `quantity` of bag item `row_id` into tab `tab`. Layout: u64 row_id, u32 quantity (0 = the
	// whole stack; more than the stack is clamped), u8 tab. Trailing bytes and an unknown tab refused.
	struct warehouse_store_request
	{
		static constexpr message_id id = message_id::warehouse_store_request;

		std::uint64_t row_id = 0;
		std::uint32_t quantity = 0;
		warehouse_tab tab = warehouse_tab::character;

		[[nodiscard]] bool operator==(const warehouse_store_request&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<warehouse_store_request> deserialize(const message& received);
	};

	// Client -> server: move `quantity` of warehouse row `row_id` of tab `tab` into the bag; the server picks the bag
	// position. Layout: u64 row_id, u32 quantity (0 = the whole row), u8 tab. Trailing bytes and an unknown tab refused.
	struct warehouse_take_request
	{
		static constexpr message_id id = message_id::warehouse_take_request;

		std::uint64_t row_id = 0;
		std::uint32_t quantity = 0;
		warehouse_tab tab = warehouse_tab::character;

		[[nodiscard]] bool operator==(const warehouse_take_request&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<warehouse_take_request> deserialize(const message& received);
	};

	// Client -> server: buy stage `next_stage` of tab `tab`. Layout: u8 tab, u8 next_stage (must be bought_stage + 1: a
	// stale click is refused, never charged twice). Trailing bytes and an unknown tab refused.
	struct warehouse_expand_request
	{
		static constexpr message_id id = message_id::warehouse_expand_request;

		warehouse_tab tab = warehouse_tab::character;
		std::uint8_t next_stage = 0;

		[[nodiscard]] bool operator==(const warehouse_expand_request&) const = default;
		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<warehouse_expand_request> deserialize(const message& received);
	};

	// Server -> the OWNER ONLY: one tab's fresh snapshot after a store, take or expand (0x024E; the contract's A.2 named
	// it warehouse_tab, which the enum above holds). Layout: tab state, u8 stage_bought (0 = none; else the stage just
	// bought, which the client plays its Burst on). Trailing bytes refused.
	struct warehouse_tab_update
	{
		static constexpr message_id id = message_id::warehouse_tab_update;

		warehouse_tab_state state;
		std::uint8_t stage_bought = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<warehouse_tab_update> deserialize(const message& received);
	};

	// Server -> the OWNER ONLY: the interaction the warehouse lived in ended (walked away, conversation closed, another
	// window opened); close the dialog. Empty payload; trailing bytes refused.
	struct warehouse_closed
	{
		static constexpr message_id id = message_id::warehouse_closed;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<warehouse_closed> deserialize(const message& received);
	};

	// Why the world ended a session (HB-0900). Never renumber a value; new reasons append. A reader keeps an unknown
	// value as-is and shows its generic disconnect.
	enum class session_end_reason : std::uint8_t
	{
		unspecified = 0,         // never sent
		logged_in_elsewhere = 1, // another login of the account forced this character out
	};

	// Server -> the OWNER ONLY, queued just before the world closes the session; the close flushes it. 3 bytes: id +
	// u8 reason. Deserialize refuses trailing bytes.
	struct session_ended
	{
		static constexpr message_id id = message_id::session_ended;

		session_end_reason reason = session_end_reason::unspecified;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<session_ended> deserialize(const message& received);
	};

	// The server warped the player to another map: load it, reset world state and snap to (x, y). Coords are
	// already resolved and the object id is unchanged.
	struct world_warp
	{
		static constexpr message_id id = message_id::world_warp;

		std::string map_name; // <= map_name_size
		std::int16_t x = 0;
		std::int16_t y = 0;
		std::uint8_t direction = 0;
		std::uint8_t damage_allowed = 1; // 0 = the destination map is a no-combat safe zone (cursor suppression)
		// APPENDED (HB-0752), optional on read: the map whose .map file holds the tiles; empty = map_name's own file.
		std::string layout_name; // <= map_name_size
		// APPENDED (HB-0757), after layout_name, optional on read (absent = 0): the destination map's OWN hb_world id.
		std::uint32_t map_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<world_warp> deserialize(const message& received);
	};

	// A teleport tile entered the interest area, keyed by tile; the client only marks it
	struct teleport_tile_appeared
	{
		static constexpr message_id id = message_id::teleport_tile_appeared;

		std::int16_t x = 0;
		std::int16_t y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<teleport_tile_appeared> deserialize(const message& received);
	};

	// A known teleport tile left the client's interest area. The client drops it.
	struct teleport_tile_vanished
	{
		static constexpr message_id id = message_id::teleport_tile_vanished;

		std::int16_t x = 0;
		std::int16_t y = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<teleport_tile_vanished> deserialize(const message& received);
	};

	//============================================================================
	// spells (.claude/design/plans/partial/spells.md 4.32 - THE FROZEN WIRE CONTRACT)
	//============================================================================
	// "The client is the renderer, the server is the composer": no display text rides here. Only the ids moved
	// from 4.32's freeze; every field layout is as frozen.

	// cap on the beats one spell_cast_resolved carries (Blizzard's widest footprint fits with headroom); u16 count
	inline constexpr std::size_t max_spell_beats = 256;
	// upper bound on the statuses one entity_status_effects may carry. A handful is the realistic case; the
	// cap exists so a malformed payload cannot make the reader allocate. Count rides as a u16.
	inline constexpr std::size_t max_active_statuses = 32;

	// Client -> server: I selected <spell_id> - START THE WIND-UP, with no aim yet (spells.md 4.32, amended). A move
	// cancels the arm (4.35b), a second arm replaces it (4.35), and mana is spent only at resolution.
	struct spell_arm_request
	{
		static constexpr message_id id = message_id::spell_arm_request;

		std::uint16_t spell_id = 0; // hb_world spells(id), from the client's own cache row
		std::uint8_t direction = 0; // the caster's facing at ARM time (0-7); there is no aim to face yet

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_arm_request> deserialize(const message& received);
	};

	// Client -> server: FIRE THE WOUND-UP SPELL at this target. spell_id must match the arm (else dropped and
	// logged); the aim gates run now, and resolution still waits for the wind-up to finish.
	struct spell_release_request
	{
		static constexpr message_id id = message_id::spell_release_request;

		std::uint16_t spell_id = 0;  // must equal the armed spell; a mismatch is dropped
		std::uint32_t target_id = 0; // entity target; 0 when ground-aimed
		std::uint16_t tile_x = 0;    // the aimed tile; 0 when entity-targeted
		std::uint16_t tile_y = 0;
		std::uint8_t direction = 0;  // the caster's facing at release time (0-7)
		// attack_mode_* bits, as attack_request::attack_modes, sampled at the RELEASE (4.36); safe mode (spells.md
		// 4.58) is snapshot onto the cast and applies only to an offensive spell. Ctrl travels, unread by casts today.
		std::uint8_t attack_modes = attack_mode_safe;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_release_request> deserialize(const message& received);
	};

	// Client -> server: DROP MY ARMED CAST. No payload; with nothing armed it is a no-op. Answered by
	// spell_cast_cancelled to every observer and no action_notice (spells.md 4.35).
	struct spell_cancel_request
	{
		static constexpr message_id id = message_id::spell_cancel_request;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cancel_request> deserialize(const message& received);
	};

	// Server -> observers: a wind-up started - play the charge and the rune circle for the AUTHORITATIVE cast_ms.
	// Sent on the arm, before an aim exists: target_id is 0 and the tile is the caster's own.
	struct spell_cast_begin
	{
		static constexpr message_id id = message_id::spell_cast_begin;

		std::uint32_t caster_id = 0;
		std::uint16_t spell_id = 0;
		std::uint32_t target_id = 0; // always 0 here: the arm has no aim yet
		std::uint16_t tile_x = 0;    // the CASTER's tile (where the rune circle spawns), not an aim
		std::uint16_t tile_y = 0;
		std::uint8_t direction = 0;
		std::uint16_t cast_ms = 0;   // the authoritative wind-up length for THIS cast

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cast_begin> deserialize(const message& received);
	};

	// Server -> everyone who got the spell_cast_begin, the caster included: that wind-up ended without firing, on
	// every cancel route. Only the caster id rides - one arm per caster.
	struct spell_cast_cancelled
	{
		static constexpr message_id id = message_id::spell_cast_cancelled;

		std::uint32_t caster_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cast_cancelled> deserialize(const message& received);
	};

	// One beat of a resolved cast: WHERE a visual lands and WHEN after the resolve. No outcome ever attaches to a
	// beat - damage and status ride spell_hit / entity_status_effects with the same cast_id.
	struct spell_beat
	{
		std::uint16_t tile_x = 0;
		std::uint16_t tile_y = 0;
		std::uint16_t offset_ms = 0; // from the RESOLVE, not from the begin
		std::uint32_t target_id = 0; // 0 = a ground beat. An id the viewer does not know is drawn at its tile
		                             // with the id ignored - it is an ANCHOR, never a hit list.
	};

	// Server -> everyone who can see either end: the cast landed, with its whole beat schedule in ONE message so
	// cast_id ties every later outcome to it (spells.md 4.18).
	struct spell_cast_resolved
	{
		static constexpr message_id id = message_id::spell_cast_resolved;

		std::uint32_t cast_id = 0;   // ties every later spell_hit / status change to this cast
		std::uint32_t caster_id = 0;
		std::uint16_t spell_id = 0;
		std::uint16_t origin_x = 0;  // where the visuals launch from (the caster's tile at resolution)
		std::uint16_t origin_y = 0;
		std::uint8_t direction = 0;
		// THE RESOLVED AIM (after retarget_each_tick). It cannot be derived from the beats, which are the union of every
		// outcome's tiles, so it rides explicitly.
		std::uint16_t aim_x = 0;
		std::uint16_t aim_y = 0;
		std::vector<spell_beat> beats; // u16 count, then each beat (<= max_spell_beats)
		std::uint8_t set_bonus = 0;    // APPENDED (HB-0465): game::item_set_bonus the caster's worn set plays

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_cast_resolved> deserialize(const message& received);
	};

	// Server -> everyone who can see the target: <spell> struck <target>. A sibling of attack_event with no swing:
	// it drives only the flinch and the number.
	struct spell_hit
	{
		static constexpr message_id id = message_id::spell_hit;

		std::uint32_t cast_id = 0;   // the cast that caused it
		std::uint32_t caster_id = 0;
		std::uint32_t target_id = 0;
		std::uint16_t spell_id = 0;
		// hb::shared::game::damage_element (0 IS magic, spells.md 4.73b), the spell's derived display element. A status
		// tick sends spell_id 0, and then this field is unread.
		std::uint8_t element = 0;
		std::uint8_t result = 0;     // hb::shared::game::spell_hit_result (resisted / landed / immune / evaded)
		std::uint8_t killed = 0;
		// 0 = direct, 1 = splash (drawn smaller, beside the column). Per-application and not inferable from the beats,
		// so it rides despite cache-first (spells.md 4.52); a separate axis from `result`.
		std::uint8_t splash = 0;
		std::int32_t amount = 0;     // damage, or healing as a NEGATIVE

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_hit> deserialize(const message& received);
	};

	// Server -> owner: a spell was acquired. It NEVER revokes (spells.md 4.17): losing the INT only disables it.
	struct spell_learned
	{
		static constexpr message_id id = message_id::spell_learned;

		std::uint16_t spell_id = 0;
		std::uint8_t result = 0; // hb::shared::game::spell_learn_result (0 learned; 1-8 why a learn was refused)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_learned> deserialize(const message& received);
	};

	// The most spells one spell_forgotten names (the u16 count).
	inline constexpr std::size_t max_spells_forgotten = 0xffff;

	// Server -> owner (HB-0732, bundled by HB-0733): the GM /forgetspell took spells from the learned book - the one
	// revocation (spells.md 4.17 otherwise holds). Layout: u16 count (>= 1), count x u16 spell_id. Deserialize refuses
	// a count of 0 or above max_spells_forgotten, a short body and trailing bytes.
	struct spell_forgotten
	{
		static constexpr message_id id = message_id::spell_forgotten;

		std::vector<std::uint16_t> spell_ids;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_forgotten> deserialize(const message& received);
	};

	// The most masteries one character_masteries message may carry (a u8 count; the roster holds 16 today).
	inline constexpr std::size_t max_character_masteries = 64;
	// The top of a mastery value (percent).
	inline constexpr std::uint8_t mastery_max = 100;

	// One mastery a character holds (hb_player character_masteries).
	struct character_mastery_entry
	{
		std::uint8_t mastery_id = 0;
		std::uint8_t mastery = 0;   // 0..mastery_max
		std::uint32_t progress = 0; // the hidden counter toward the next point

		[[nodiscard]] bool operator==(const character_mastery_entry&) const = default;
	};

	// Server -> owner ONLY (HB-0489): the character's masteries, COMPLETE - sent after world entry and on any change.
	// A mastery absent from the list is 0. Layout: u16 id, u8 count (0..max_character_masteries), count x
	// {u8 mastery_id, u8 mastery, u32 progress}, sorted by mastery_id. Deserialize refuses a count over the cap, a
	// mastery over mastery_max, and any short or trailing byte.
	struct character_masteries
	{
		static constexpr message_id id = message_id::character_masteries;

		std::vector<character_mastery_entry> masteries;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_masteries> deserialize(const message& received);
	};

	// One live status on an entity. remaining_ms (64-bit, spells.md 4.41), magnitude and tick_ms (spells.md 4.78)
	// are DISPLAY HINTS - the next entity_status_effects and each tick's spell_hit are the truth.
	struct active_status_entry
	{
		std::uint16_t status_effect_id = 0; // hb_world status_effects(id)
		std::uint64_t remaining_ms = 0;     // milliseconds left; no saturation at any reachable duration
		std::uint8_t stacks = 1;
		std::int32_t magnitude = 0;         // applied and stat-scaled; 0 = none (spells.md 4.78)
		std::uint32_t tick_ms = 0;          // tick interval; 0 = not periodic (spells.md 4.78)
	};

	// Server -> observers: the entity's COMPLETE status set (empty = nothing on them); the client replaces its view.
	// Not entity_status_changed, which carries identity.
	struct entity_status_effects
	{
		static constexpr message_id id = message_id::entity_status_effects;

		std::uint32_t object_id = 0;
		std::vector<active_status_entry> statuses; // u16 count, then 19 bytes each (<= max_active_statuses)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<entity_status_effects> deserialize(const message& received);
	};

	// PERSISTENT GROUND FIELDS (.claude/design/plans/completed/ground_fields.md 8). Server -> client: ONE BURNING CELL, on
	// placement and on stream-in alike (hence age_ms); the client resolves display_id from spell_id.
	struct ground_field_appeared
	{
		static constexpr message_id id = message_id::ground_field_appeared;

		std::uint32_t field_cell_id = 0; // keys the client's live-instance registry; unique per CELL
		std::uint32_t field_id = 0;      // the placement all these cells belong to (shared by its cells)
		std::int16_t x = 0;              // tile position of this one cell
		std::int16_t y = 0;
		std::uint16_t spell_id = 0;      // hb_world spells(id) - the client resolves display_id from its cache
		// how long this cell has already burned: 0 = placed now (play the intro), else enter mid-loop at this offset
		std::uint32_t age_ms = 0;
		// A DISPLAY HINT, NEVER A TIMER: ground_field_vanished says when a cell dies. u32 on purpose (spells.md 4.41).
		std::uint32_t remaining_ms = 0;
		// PRESENTATION ONLY, and 0 when the caster is gone. A field outlives its caster - it keeps burning
		// and keeps ticking after they log out - so this can never be a lookup the client depends on.
		std::uint32_t caster_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_field_appeared> deserialize(const message& received);
	};

	// Server -> client: a known field cell is gone; `reason` separates a real end (play the outro) from leaving the
	// interest area (no outro).
	struct ground_field_vanished
	{
		static constexpr message_id id = message_id::ground_field_vanished;

		std::uint32_t field_cell_id = 0;
		std::uint8_t reason = 0; // hb::shared::game::field_vanish_reason: 0 expired, 1 removed, 2 left the AOI

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<ground_field_vanished> deserialize(const message& received);
	};

	//============================================================================
	// resurrection consent (.claude/design/plans/partial/spells.md 4.50 item 8; frozen with the client 2026-09-08)
	//============================================================================

	// Server -> the DEAD player ALONE: a resurrection QUESTION (the caster is told nothing). A second offer replaces
	// the first, so the client replaces the dialog.
	struct resurrect_offer
	{
		static constexpr message_id id = message_id::resurrect_offer;

		std::uint32_t caster_id = 0; // for the dialog line and for anchoring it to the caster's sprite
		// RAW, and that is the rule rather than an oversight: a character name is SERVER-AUTHORED content and
		// travels as the internal name, resolved (or shown raw) by the client. Never pre-localized here.
		std::string caster_name; // <= character_name_size
		// how long the offer stands - a DISPLAY HINT, since the server sweeps it; u32 on purpose (spells.md 4.41)
		std::uint32_t expires_ms = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<resurrect_offer> deserialize(const message& received);
	};

	// Client -> server: my answer; non-zero raises the player where they lie. It names no offer (one per dead
	// player); an answer with none standing is dropped and logged.
	struct resurrect_answer
	{
		static constexpr message_id id = message_id::resurrect_answer;

		std::uint8_t accept = 0; // 0 = no, 1 = yes (any non-zero is a yes)

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<resurrect_answer> deserialize(const message& received);
	};

	//============================================================================
	// the Scan answer (.claude/design/plans/partial/spells.md 4.60; frozen with the client 2026-09-08)
	//============================================================================

	// Server -> the CASTER ALONE: a SNAPSHOT of the target's pools, composed client-side from a lang.json template
	// (spells.md 4.60). target_name is variable-length and RAW - it may be a creature's internal name.
	struct spell_scan_result
	{
		static constexpr message_id id = message_id::spell_scan_result;

		std::uint32_t target_id = 0;
		std::string target_name;
		// signed, like every other vitals message on the wire
		std::int32_t hp = 0, max_hp = 0;
		std::int32_t mp = 0, max_mp = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<spell_scan_result> deserialize(const message& received);
	};

	//============================================================================
	// login <-> world server channel (internal; never sent by a client)
	//============================================================================

	// The login server asks the world to expect this character with a single-use ticket; the world validates the
	// stored position, reserves a slot and re-confirms ownership itself.
	struct preload_request
	{
		static constexpr message_id id = message_id::preload_request;

		std::string ticket;            // ticket_hex_size
		std::uint64_t account_id = 0;
		std::uint64_t character_id = 0;
		std::string character_name;    // <= character_name_size
		// HB-0886: the session's connection_ledger row; required (both servers ship in one server_release)
		std::uint64_t connection_id = 0;
		// HB-0900: u8 flags after connection_id, required; bit 0 = this. Any other bit set refuses the request.
		bool force_logout = false;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<preload_request> deserialize(const message& received);
	};

	// preload_request's flag bits (HB-0900).
	inline constexpr std::uint8_t preload_flag_force_logout = 0x01;
	inline constexpr std::uint8_t preload_flags_known = preload_flag_force_logout;

	enum class preload_result : std::uint8_t
	{
		ok = 0,
		position_invalid = 1,
		character_not_found = 2,
		world_full = 3,
		server_error = 4,
		// a character of the account is in the world, a reservation not counted (HB-0329; HB-0900: any of its characters)
		already_in_game = 5,
	};

	struct preload_response
	{
		static constexpr message_id id = message_id::preload_response;

		std::string ticket; // echoes the request ticket so the login server can correlate
		preload_result result = preload_result::server_error;
		// HB-0900: fixed after result, only with already_in_game: the character in the world, RAW
		std::string in_use_character; // <= character_name_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<preload_response> deserialize(const message& received);
	};

	// Frees a reservation the client will never claim (the login server saw the client drop
	// before it could be told to proceed). Fire-and-forget; the TTL sweep is the backstop.
	struct preload_cancel
	{
		static constexpr message_id id = message_id::preload_cancel;

		std::string ticket; // ticket_hex_size

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<preload_cancel> deserialize(const message& received);
	};

	// IS THIS CHARACTER IN THE WORLD? Asked by the login server before a delete; answered from world memory
	// (sessions and reservations), never the database. 22 bytes.
	struct character_presence_request
	{
		static constexpr message_id id = message_id::character_presence_request;

		std::uint32_t query_id = 0; // chosen by the login server; echoed so a stale reply is never matched
		std::uint64_t account_id = 0;
		std::uint64_t character_id = 0;

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_presence_request> deserialize(const message& received);
	};

	enum class character_presence : std::uint8_t
	{
		absent = 0,   // neither entered nor reserved - safe to delete
		in_world = 1, // an entered session holds this character
		entering = 2, // a preload reservation for this character has not been claimed or expired yet
	};

	// 7 bytes: id + u32 query_id + u8 presence.
	struct character_presence_response
	{
		static constexpr message_id id = message_id::character_presence_response;

		std::uint32_t query_id = 0; // echoes the request
		character_presence presence = character_presence::in_world; // the refusing value unless set

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<character_presence_response> deserialize(const message& received);
	};

	// True for exactly schema_library_hash_size lowercase hex digits.
	[[nodiscard]] bool is_schema_library_hash(std::string_view text);

	// Both servers must run one hb_schema build (P4): well-formed and equal, never one side's word alone.
	[[nodiscard]] bool schema_library_hashes_agree(std::string_view ours, std::string_view theirs);

	// The login server's FIRST message on every new link. 90 bytes: id + the fixed 64-byte hash + the build token
	// proving for interserver_hello (HB-0573; a truncated hello is refused).
	struct interserver_hello
	{
		static constexpr message_id id = message_id::interserver_hello;

		std::string schema_hash; // schema_library_hash_size
		client_build_token build{};

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<interserver_hello> deserialize(const message& received);
	};

	enum class interserver_verdict : std::uint8_t
	{
		accepted = 0,
		refused_schema_mismatch = 1,
		refused_build_mismatch = 2, // HB-0573
	};

	// The world's answer, carrying its own hash so the login server compares too. 91 bytes: id + u8 verdict +
	// the fixed 64-byte hash + the build token. A refusal is followed by the world closing the link. The token is
	// the world's proof for interserver_hello_response only on an accept; a refusal's is all zero.
	struct interserver_hello_response
	{
		static constexpr message_id id = message_id::interserver_hello_response;

		interserver_verdict verdict = interserver_verdict::refused_schema_mismatch; // refusing unless set
		std::string schema_hash;                                                   // schema_library_hash_size
		client_build_token build{};

		[[nodiscard]] message serialize() const;
		[[nodiscard]] static std::optional<interserver_hello_response> deserialize(const message& received);
	};

	// The world's verdict on a hello: accepted only when both hashes agree AND `login_check` (check_build_token on the
	// hello's token for interserver_hello) admits; always carries the world's own hash, and `world_token` (its proof
	// for interserver_hello_response) only on an accept.
	[[nodiscard]] interserver_hello_response answer_interserver_hello(const interserver_hello& hello,
	                                                                  std::string_view world_hash,
	                                                                  const build_check& login_check,
	                                                                  const client_build_token& world_token);

	// The login server's own check of the verdict: the world must accept AND echo a hash equal to ours AND
	// `world_check` (check_build_token on the response's token for interserver_hello_response) must admit.
	[[nodiscard]] bool interserver_hello_accepted(const interserver_hello_response& response, std::string_view login_hash,
	                                              const build_check& world_check);

	// A wire hash made safe to log: the hash itself when well-formed, else a note of its length.
	[[nodiscard]] std::string printable_schema_hash(std::string_view text);

} // namespace hb::shared::net
