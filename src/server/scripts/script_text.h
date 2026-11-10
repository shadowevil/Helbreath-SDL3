#pragma once

#include "server/scripts/script_layers.h"
#include "server/scripts/script_strings.h"
#include "server/scripts/script_types.h"

#include "shared/net/protocol.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

// THE TEXT SINK (HB-0395, plan creature_scripting sect. 2b): what scripts show players. Per creature up to three
// subtitle lines, one slot per script kind (entity, entity modifier, behavior - stacked in that order), each a
// script-strings id and an optional colour; and notices to one player or every player. Nothing here touches a
// socket: the world drains the changes once per sim tick, after the strings table is pushed, so a client always
// holds an id before a message names it.

namespace hb::server::scripts
{

	class script_text_layer final : public script_text_sink
	{
	public:
		using subtitle_lines = std::array<hb::shared::net::subtitle_line, hb::shared::net::subtitle_slot_count>;

		// One creature slot whose line changed since the last drain; its current value is read at the drain.
		struct line_change
		{
			std::uint32_t creature_ucid = 0;
			hb::shared::net::subtitle_slot slot = hb::shared::net::subtitle_slot::entity;
		};
		// One notice or announcement waiting for the drain.
		struct notice
		{
			std::uint32_t player_id = 0; // 0 for an announcement
			std::uint16_t string_id = 0;
			hb::shared::net::script_text_audience audience = hb::shared::net::script_text_audience::notify;
		};

		explicit script_text_layer(script_strings& strings) : m_strings(strings) {}

		// --- script_text_sink ---
		void set_subtitle(std::uint32_t creature_ucid, const script_entry& caller, std::string_view key,
		                  std::optional<subtitle_colour> colour) override;
		void clear_subtitle(std::uint32_t creature_ucid, const script_entry& caller) override;
		void notify(std::uint32_t player_id, const script_entry& caller, std::string_view key) override;
		void announce(const script_entry& caller, std::string_view key) override;
		void creature_removed(std::uint32_t creature_ucid) override;

		// --- the world's side ---
		// The lines an appear packet carries now: only ids already pushed to the clients; an unpushed line goes out
		// as a change notice at the next drain.
		[[nodiscard]] subtitle_lines appear_lines(std::uint32_t creature_ucid) const;
		// A slot's current line (zero when none).
		[[nodiscard]] hb::shared::net::subtitle_line line_of(std::uint32_t creature_ucid,
		                                                    hb::shared::net::subtitle_slot slot) const;
		[[nodiscard]] bool has_pending() const { return !m_changes.empty() || !m_notices.empty(); }
		[[nodiscard]] std::vector<line_change> take_line_changes();
		[[nodiscard]] std::vector<notice> take_notices();
		// Which slot a kind of script writes; nullopt for a kind that has no creature line.
		[[nodiscard]] static std::optional<hb::shared::net::subtitle_slot> slot_of(script_type type);

	private:
		void write_line(std::uint32_t creature_ucid, hb::shared::net::subtitle_slot slot,
		                const hb::shared::net::subtitle_line& line);

		script_strings& m_strings;
		std::unordered_map<std::uint32_t, subtitle_lines> m_lines; // creatures with at least one line set
		std::vector<line_change> m_changes;
		std::vector<notice> m_notices;
	};

} // namespace hb::server::scripts
