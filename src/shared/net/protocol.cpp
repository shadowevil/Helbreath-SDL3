#include "shared/net/protocol.h"

#include "shared/util/log.h"
#include "shared/util/password.h"
#include "shared/util/units.h"
#include "shared/util/unix_time.h"
#include "shared/util/version.h"

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <stdexcept>
#include <string>
#include <vector>

namespace hb::shared::net
{

	payload_writer::payload_writer(message_id id)
	{
		write_u16(static_cast<std::uint16_t>(id));
	}

	void payload_writer::write_u8(std::uint8_t value)
	{
		m_bytes.push_back(value);
	}

	void payload_writer::write_u16(std::uint16_t value)
	{
		m_bytes.push_back(static_cast<std::uint8_t>(value & 0xff));
		m_bytes.push_back(static_cast<std::uint8_t>(value >> units::bits_per_byte));
	}

	void payload_writer::write_u32(std::uint32_t value)
	{
		write_u16(static_cast<std::uint16_t>(value & 0xffff));
		write_u16(static_cast<std::uint16_t>(value >> bits_per_u16));
	}

	void payload_writer::write_i32(std::int32_t value)
	{
		write_u32(static_cast<std::uint32_t>(value));
	}

	void payload_writer::write_u64(std::uint64_t value)
	{
		write_u32(static_cast<std::uint32_t>(value & 0xffffffffu));
		write_u32(static_cast<std::uint32_t>(value >> bits_per_u32));
	}

	void payload_writer::write_fixed_string(std::string_view text, std::size_t field_size)
	{
		const std::size_t copied = std::min(text.size(), field_size);
		m_bytes.insert(m_bytes.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(copied));
		m_bytes.insert(m_bytes.end(), field_size - copied, 0);
	}

	void payload_writer::write_string(std::string_view text)
	{
		// A length-prefixed string carries its length in a u16, so it can hold at most this many bytes; a longer
		// string is clamped to fit the prefix.
		constexpr std::size_t max_length_prefixed_string = 0xffff;

		const std::size_t length = std::min(text.size(), max_length_prefixed_string);
		write_u16(static_cast<std::uint16_t>(length));
		m_bytes.insert(m_bytes.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(length));
	}

	void payload_writer::write_blob(std::span<const std::uint8_t> bytes)
	{
		const std::size_t length = std::min<std::size_t>(bytes.size(), max_cache_blob_size);
		write_u32(static_cast<std::uint32_t>(length));
		m_bytes.insert(m_bytes.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(length));
	}

	message payload_writer::take(delivery_class delivery)
	{
		message out;
		out.delivery = delivery;
		out.payload = std::move(m_bytes);
		return out;
	}

	std::vector<std::uint8_t> payload_writer::take_bytes()
	{
		return std::move(m_bytes);
	}

	payload_reader::payload_reader(std::span<const std::uint8_t> payload)
		: m_payload(payload)
	{
	}

	std::uint8_t payload_reader::read_u8()
	{
		if (m_position + 1 > m_payload.size())
		{
			m_valid = false;
			return 0;
		}
		return m_payload[m_position++];
	}

	std::uint16_t payload_reader::read_u16()
	{
		const std::uint16_t low = read_u8();
		const std::uint16_t high = read_u8();
		return static_cast<std::uint16_t>(low | (high << units::bits_per_byte));
	}

	std::uint32_t payload_reader::read_u32()
	{
		const std::uint32_t low = read_u16();
		const std::uint32_t high = read_u16();
		return low | (high << bits_per_u16);
	}

	std::int32_t payload_reader::read_i32()
	{
		return static_cast<std::int32_t>(read_u32());
	}

	std::uint64_t payload_reader::read_u64()
	{
		const std::uint64_t low = read_u32();
		const std::uint64_t high = read_u32();
		return low | (high << bits_per_u32);
	}

	std::string payload_reader::read_fixed_string(std::size_t field_size)
	{
		if (m_position + field_size > m_payload.size())
		{
			m_valid = false;
			return {};
		}
		const auto first = m_payload.begin() + static_cast<std::ptrdiff_t>(m_position);
		const auto last = first + static_cast<std::ptrdiff_t>(field_size);
		m_position += field_size;
		return std::string(first, std::find(first, last, std::uint8_t{0}));
	}

	std::string payload_reader::read_string()
	{
		const std::size_t length = read_u16();
		if (m_position + length > m_payload.size())
		{
			m_valid = false;
			return {};
		}
		const auto first = m_payload.begin() + static_cast<std::ptrdiff_t>(m_position);
		m_position += length;
		return std::string(first, first + static_cast<std::ptrdiff_t>(length));
	}

	std::vector<std::uint8_t> payload_reader::read_blob()
	{
		const std::size_t length = read_u32();
		if (length > max_cache_blob_size || m_position + length > m_payload.size())
		{
			m_valid = false;
			return {};
		}
		std::vector<std::uint8_t> out(m_payload.begin() + static_cast<std::ptrdiff_t>(m_position),
		                              m_payload.begin() + static_cast<std::ptrdiff_t>(m_position + length));
		m_position += length;
		return out;
	}

	std::optional<message_id> peek_message_id(const message& received)
	{
		if (received.payload.size() < message_id_size)
		{
			return std::nullopt;
		}
		return static_cast<message_id>(received.payload[0] | (received.payload[1] << units::bits_per_byte));
	}

	// The field readers and writers the serialize_/deserialize_ free functions share; no class owns them.
	namespace
	{

		// The deserialize frame every message shares: the id check, the caller's field reads, the validity check.
		template <typename message_type, typename read_fields_type>
		std::optional<message_type> read_message(const message& received, read_fields_type&& read_fields)
		{
			payload_reader reader(received.payload);
			if (static_cast<message_id>(reader.read_u16()) != message_type::id)
			{
				return std::nullopt;
			}
			message_type value;
			read_fields(reader, value);
			if (!reader.is_valid())
			{
				return std::nullopt;
			}
			return value;
		}

		// read_message for fields that can refuse what they read (a count past its cap): false refuses the message.
		template <typename message_type, typename read_fields_type>
		std::optional<message_type> read_checked_message(const message& received, read_fields_type&& read_fields)
		{
			bool well_formed = true;
			std::optional<message_type> value = read_message<message_type>(
				received, [&well_formed, &read_fields](payload_reader& reader, auto& fields)
			{
				well_formed = read_fields(reader, fields);
			});
			if (!well_formed)
			{
				return std::nullopt;
			}
			return value;
		}

		// The send side of a cache message: naming more resources than exist is a bug, never clipped.
		void require_cache_resource_count(std::size_t count, std::string_view what)
		{
			if (count > max_cache_resources)
			{
				throw std::length_error(std::string(what) + " names " + std::to_string(count) +
				                        " resources, more than the " + std::to_string(max_cache_resources) + " there are");
			}
		}

		// HB-0573: the build token rides LAST; a body too short for a whole v2 token (legacy, or a 12-byte v1 one) reads
		// as absent.
		void write_build_token_fields(payload_writer& writer, const client_build_token& build)
		{
			writer.write_u32(build.build_id);
			writer.write_u32(build.window);
			for (const std::uint8_t byte : build.proof)
			{
				writer.write_u8(byte);
			}
		}

		void write_build_token(payload_writer& writer, const std::optional<client_build_token>& build)
		{
			if (build.has_value())
			{
				write_build_token_fields(writer, *build);
			}
		}

		// The inter-server hellos always carry the token; a short body marks the reader invalid.
		client_build_token read_build_token_required(payload_reader& reader)
		{
			client_build_token build;
			build.build_id = reader.read_u32();
			build.window = reader.read_u32();
			for (std::uint8_t& byte : build.proof)
			{
				byte = reader.read_u8();
			}
			return build;
		}

		std::optional<client_build_token> read_build_token(payload_reader& reader)
		{
			if (reader.remaining() < client_build_token_size)
			{
				return std::nullopt;
			}
			return read_build_token_required(reader);
		}

		// HB-0573 v2: the seven gated responses end with our clock window, written only with clock_skew.
		void write_server_window(payload_writer& writer, bool clock_skew, std::uint32_t server_window)
		{
			if (clock_skew)
			{
				writer.write_u32(server_window);
			}
		}

		std::uint32_t read_server_window(payload_reader& reader)
		{
			if (reader.remaining() < sizeof(std::uint32_t))
			{
				return 0;
			}
			return reader.read_u32();
		}

		// HB-0886: the machine_profile block (machine_profile.h): u8 version, u8 part_count, u16 present_mask, u16
		// placeholder_mask, then part_count 32-byte digests.
		void write_machine_profile(payload_writer& writer, const machine_profile& profile)
		{
			writer.write_u8(machine_profile_version);
			writer.write_u8(static_cast<std::uint8_t>(machine_part_count));
			writer.write_u16(profile.present_mask);
			writer.write_u16(profile.placeholder_mask);
			for (const machine_part_digest& digest : profile.parts)
			{
				for (const std::uint8_t byte : digest)
				{
					writer.write_u8(byte);
				}
			}
		}

		// The block, or nullopt when it is short, of another version, claims fewer parts than this build knows or more
		// than the cap, or has a bad mask. A newer client's extra parts (part_count 9..16) are read past and dropped.
		// Checks remaining() before every read, so a bad block never marks the reader invalid (which would drop the
		// whole request unanswered).
		std::optional<machine_profile> read_machine_profile(payload_reader& reader)
		{
			if (reader.remaining() < machine_profile_header_size)
			{
				return std::nullopt;
			}
			const std::uint8_t version = reader.read_u8();
			const std::size_t part_count = reader.read_u8();
			const std::uint16_t present_mask = reader.read_u16();
			const std::uint16_t placeholder_mask = reader.read_u16();
			if (version != machine_profile_version || part_count > machine_profile_max_parts ||
			    part_count < machine_part_count || reader.remaining() < part_count * machine_part_digest_size)
			{
				return std::nullopt;
			}
			const std::uint32_t carried_bits = (1u << part_count) - 1u;
			if ((present_mask & ~carried_bits) != 0 || (placeholder_mask & ~carried_bits) != 0 ||
			    (present_mask & placeholder_mask) != 0)
			{
				return std::nullopt;
			}
			constexpr std::uint16_t known_bits = static_cast<std::uint16_t>((1u << machine_part_count) - 1u);
			machine_profile profile;
			profile.present_mask = present_mask & known_bits;
			profile.placeholder_mask = placeholder_mask & known_bits;
			for (machine_part_digest& digest : profile.parts)
			{
				for (std::uint8_t& byte : digest)
				{
					byte = reader.read_u8();
				}
			}
			for (std::size_t skipped = 0; skipped < (part_count - machine_part_count) * machine_part_digest_size; ++skipped)
			{
				static_cast<void>(reader.read_u8());
			}
			return profile;
		}

		// A signed 64-bit value (a Unix time) travels as its u64 two's-complement bits (mail, HB-0886).
		void write_i64(payload_writer& writer, std::int64_t value)
		{
			writer.write_u64(static_cast<std::uint64_t>(value));
		}

		[[nodiscard]] std::int64_t read_i64(payload_reader& reader)
		{
			return static_cast<std::int64_t>(reader.read_u64());
		}

		// A tile position on the wire: x then y, each a signed 16-bit.
		template <typename message_type>
		void read_tile_position(payload_reader& reader, message_type& value)
		{
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
		}

		// The npc_ucid + offering_id pair every offering request opens with.
		template <typename message_type>
		void read_npc_offering(payload_reader& reader, message_type& request)
		{
			request.npc_ucid = reader.read_u32();
			request.offering_id = reader.read_u32();
		}

		// appearance travels as its five raw bytes (protocol principles: no bit-packing)
		void write_appearance(payload_writer& writer, const hb::shared::game::appearance& look)
		{
			writer.write_u8(look.sex);
			writer.write_u8(look.skin);
			writer.write_u8(look.hair_style);
			writer.write_u8(look.hair_color);
			writer.write_u8(look.underwear_color);
		}

		void read_appearance(payload_reader& reader, hb::shared::game::appearance& look)
		{
			look.sex = reader.read_u8();
			look.skin = reader.read_u8();
			look.hair_style = reader.read_u8();
			look.hair_color = reader.read_u8();
			look.underwear_color = reader.read_u8();
		}

		// a player's visible worn equipment: a u8 count then {u16 display_id, u8 slot} per piece (plain values, no
		// packing). Clamped to max_worn_items on both ends. Shared by entity_appeared and entity_equipment_updated.
		void write_worn(payload_writer& writer, const std::vector<worn_item>& worn)
		{
			const std::size_t count = std::min(worn.size(), max_worn_items);
			writer.write_u8(static_cast<std::uint8_t>(count));
			for (std::size_t i = 0; i < count; ++i)
			{
				writer.write_u16(worn[i].display_id);
				writer.write_u8(worn[i].equip_position);
				writer.write_u16(worn[i].color_id);
			}
		}

		void read_worn(payload_reader& reader, std::vector<worn_item>& worn)
		{
			const std::size_t count = std::min<std::size_t>(reader.read_u8(), max_worn_items);
			worn.clear();
			worn.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				worn_item piece;
				piece.display_id = reader.read_u16();
				piece.equip_position = reader.read_u8();
				piece.color_id = reader.read_u16();
				worn.push_back(piece);
			}
		}

		// HB-0858 W.5: one game::item_glow per worn piece, a u8 count then u8 each; clamped to max_worn_items both ends.
		void write_worn_glow(payload_writer& writer, const std::vector<std::uint8_t>& glow)
		{
			const std::size_t count = std::min(glow.size(), max_worn_items);
			writer.write_u8(static_cast<std::uint8_t>(count));
			for (std::size_t i = 0; i < count; ++i)
			{
				writer.write_u8(glow[i]);
			}
		}

		void read_worn_glow(payload_reader& reader, std::vector<std::uint8_t>& glow)
		{
			const std::size_t count = std::min<std::size_t>(reader.read_u8(), max_worn_items);
			glow.clear();
			glow.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				glow.push_back(reader.read_u8());
			}
		}

		// One script subtitle line, 6 bytes (HB-0395): shared by entity_appeared and entity_subtitle_changed.
		void write_subtitle_line(payload_writer& writer, const subtitle_line& line)
		{
			writer.write_u16(line.subtitle_id);
			writer.write_u8(line.has_colour);
			writer.write_u8(line.r);
			writer.write_u8(line.g);
			writer.write_u8(line.b);
		}

		void read_subtitle_line(payload_reader& reader, subtitle_line& line)
		{
			line.subtitle_id = reader.read_u16();
			line.has_colour = reader.read_u8();
			line.r = reader.read_u8();
			line.g = reader.read_u8();
			line.b = reader.read_u8();
		}

		void write_character_list(payload_writer& writer, const std::vector<character_summary>& characters)
		{
			const std::size_t count = std::min(characters.size(), character_slot_count);
			writer.write_u8(static_cast<std::uint8_t>(count));
			for (std::size_t i = 0; i < count; ++i)
			{
				const character_summary& entry = characters[i];
				writer.write_fixed_string(entry.name, character_name_size);
				write_appearance(writer, entry.look);
				writer.write_u16(entry.level);
				write_worn(writer, entry.worn);
				writer.write_string(entry.map_name);
			}
		}

		std::vector<character_summary> read_character_list(payload_reader& reader)
		{
			std::vector<character_summary> characters;
			const std::size_t count = std::min<std::size_t>(reader.read_u8(), character_slot_count);
			characters.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				character_summary entry;
				entry.name = reader.read_fixed_string(character_name_size);
				read_appearance(reader, entry.look);
				entry.level = reader.read_u16();
				read_worn(reader, entry.worn);
				entry.map_name = reader.read_string();
				characters.push_back(std::move(entry));
			}
			return characters;
		}

		// HB-0840: a copy's affix block (item_affix_block)
		void write_affix_block(payload_writer& writer, const item_affix_block& affix)
		{
			writer.write_u16(affix.affix_id);
		}

		void read_affix_block(payload_reader& reader, item_affix_block& affix)
		{
			affix.affix_id = reader.read_u16();
		}

		// one owned item's per-instance state (the definition rides the items cache; see inventory_item)
		void write_inventory_item(payload_writer& writer, const inventory_item& item)
		{
			writer.write_u64(item.id);
			writer.write_u32(item.item_id);
			writer.write_u32(item.quantity);
			writer.write_u8(item.location);
			writer.write_u8(item.worn_slot);
			writer.write_u16(static_cast<std::uint16_t>(item.pos_x));
			writer.write_u16(static_cast<std::uint16_t>(item.pos_y));
			writer.write_u16(item.pos_z);
			writer.write_u16(item.current_durability);
			writer.write_u16(item.max_durability);
			writer.write_u8(item.is_soulbound); // appended (HB-0502)
			writer.write_u16(item.color_id); // appended (HB-0597)
			write_affix_block(writer, item.affix); // appended (HB-0840)
			writer.write_i32(item.unit_value);
			writer.write_u32(item.uiid); // appended (HB-0898)
		}

		void read_inventory_item(payload_reader& reader, inventory_item& item)
		{
			item.id = reader.read_u64();
			item.item_id = reader.read_u32();
			item.quantity = reader.read_u32();
			item.location = reader.read_u8();
			item.worn_slot = reader.read_u8();
			item.pos_x = static_cast<std::int16_t>(reader.read_u16());
			item.pos_y = static_cast<std::int16_t>(reader.read_u16());
			item.pos_z = reader.read_u16();
			item.current_durability = reader.read_u16();
			item.max_durability = reader.read_u16();
			item.is_soulbound = reader.read_u8();
			item.color_id = reader.read_u16();
			read_affix_block(reader, item.affix);
			item.unit_value = reader.read_i32();
			item.uiid = reader.read_u32();
		}

		// the buy-back pool list (shop_open and shop_state carry the identical shape)
		void write_shop_sold_rows(payload_writer& writer, const std::vector<shop_sold_row>& sold)
		{
			const std::size_t count = std::min(sold.size(), max_shop_sold);
			writer.write_u8(static_cast<std::uint8_t>(count));
			for (std::size_t i = 0; i < count; ++i)
			{
				writer.write_u64(sold[i].buyback_id);
				writer.write_u32(sold[i].item_id);
				writer.write_u32(sold[i].quantity);
				writer.write_i32(sold[i].sale_value);
				write_affix_block(writer, sold[i].affix); // appended (HB-0840)
				writer.write_u32(sold[i].uiid);           // appended (HB-0898)
			}
		}

		std::vector<shop_sold_row> read_shop_sold_rows(payload_reader& reader)
		{
			std::vector<shop_sold_row> sold;
			const std::size_t count = std::min<std::size_t>(reader.read_u8(), max_shop_sold);
			sold.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				shop_sold_row row;
				row.buyback_id = reader.read_u64();
				row.item_id = reader.read_u32();
				row.quantity = reader.read_u32();
				row.sale_value = reader.read_i32();
				read_affix_block(reader, row.affix);
				row.uiid = reader.read_u32();
				sold.push_back(row);
			}
			return sold;
		}

		// ONE magnitude_band: three i32 inputs, the stat as u16, the floor as i32, and the rate as the u64 bit pattern
		// of its double, so the client reads back the exact value the server rolls with
		void write_magnitude_band(payload_writer& writer, const hb::shared::game::magnitude_band& band)
		{
			writer.write_i32(band.magnitude_min);
			writer.write_i32(band.magnitude_max);
			writer.write_i32(band.magnitude_bonus);
			writer.write_u16(static_cast<std::uint16_t>(band.scale_stat));
			writer.write_i32(band.scale_floor);
			writer.write_u64(std::bit_cast<std::uint64_t>(band.scale_percent_per));
		}

		[[nodiscard]] hb::shared::game::magnitude_band read_magnitude_band(payload_reader& reader)
		{
			hb::shared::game::magnitude_band band;
			band.magnitude_min = reader.read_i32();
			band.magnitude_max = reader.read_i32();
			band.magnitude_bonus = reader.read_i32();
			// an unknown code is carried as-is: primary_stat_of answers 0 for it, which scales nothing
			band.scale_stat = static_cast<hb::shared::game::stat_code>(reader.read_u16());
			band.scale_floor = reader.read_i32();
			band.scale_percent_per = std::bit_cast<double>(reader.read_u64());
			return band;
		}

		// HB-0563: the social messages' shared pieces.
		void write_friend_presence_entry(payload_writer& writer, const friend_presence_entry& entry)
		{
			writer.write_fixed_string(entry.name, character_name_size);
			writer.write_u8(entry.online);
			writer.write_u16(entry.level);
			writer.write_fixed_string(entry.map_name, map_name_size);
		}

		[[nodiscard]] friend_presence_entry read_friend_presence_entry(payload_reader& reader)
		{
			friend_presence_entry entry;
			entry.name = reader.read_fixed_string(character_name_size);
			entry.online = reader.read_u8();
			entry.level = reader.read_u16();
			entry.map_name = reader.read_fixed_string(map_name_size);
			return entry;
		}

		[[nodiscard]] bool is_social_kind(std::uint8_t raw)
		{
			return raw == static_cast<std::uint8_t>(social_kind::friends) ||
			       raw == static_cast<std::uint8_t>(social_kind::ignores);
		}

		[[nodiscard]] bool is_social_visibility(std::uint8_t raw)
		{
			return raw <= static_cast<std::uint8_t>(social_visibility::anyone);
		}

		// The add and remove requests share one layout: a kind, then a name.
		template <typename request_type>
		[[nodiscard]] message write_social_name_request(const request_type& request)
		{
			payload_writer writer(request_type::id);
			writer.write_u8(static_cast<std::uint8_t>(request.kind));
			writer.write_fixed_string(request.name, character_name_size);
			return writer.take();
		}

		template <typename request_type>
		[[nodiscard]] std::optional<request_type> read_social_name_request(const message& received)
		{
			bool well_formed = true;
			std::optional<request_type> request =
				read_message<request_type>(received, [&well_formed](payload_reader& reader, auto& value)
			{
				const std::uint8_t kind = reader.read_u8();
				well_formed = is_social_kind(kind);
				value.kind = static_cast<social_kind>(kind);
				value.name = reader.read_fixed_string(character_name_size);
				well_formed = well_formed && reader.remaining() == 0;
			});
			if (!well_formed)
			{
				return std::nullopt;
			}
			return request;
		}
	} // namespace

	//============================================================================
	// build gate (HB-0573)
	//============================================================================

	namespace
	{
		// The Build ID rides as (high << 16) | low.
		constexpr unsigned build_id_half_bits = 16;
		constexpr std::uint32_t build_id_half_mask = 0xffffu;

		// Appends `value` little-endian, `byte_count` bytes of it.
		void append_le(std::vector<std::uint8_t>& out, std::uint64_t value, std::size_t byte_count)
		{
			for (std::size_t index = 0; index < byte_count; ++index)
			{
				out.push_back(static_cast<std::uint8_t>(value >> (index * units::bits_per_byte)));
			}
		}

		// Equal-time compare: the loop never stops early, so a forger learns nothing from how long a refusal took.
		bool proofs_equal(const build_proof& first, const build_proof& second)
		{
			std::uint8_t difference = 0;
			for (std::size_t index = 0; index < build_proof_bytes; ++index)
			{
				difference |= static_cast<std::uint8_t>(first[index] ^ second[index]);
			}
			return difference == 0;
		}
	} // namespace

	build_identity local_build_identity()
	{
		return build_identity{
			.build_id = (hb::shared::build_id_high() << build_id_half_bits) | hb::shared::build_id_low(),
			.seed = hb::shared::release_seed()};
	}

	std::uint32_t current_build_window()
	{
		const std::int64_t seconds = hb::shared::util::now_unix_seconds().time_since_epoch().count();
		return static_cast<std::uint32_t>(seconds / build_proof_window_seconds);
	}

	build_proof compute_build_proof(std::uint64_t seed, std::uint32_t build_id, std::uint32_t window, message_id request)
	{
		std::vector<std::uint8_t> key;
		append_le(key, seed, sizeof(seed));
		std::vector<std::uint8_t> text(build_proof_domain_tag.begin(), build_proof_domain_tag.end());
		append_le(text, build_id, sizeof(build_id));
		append_le(text, window, sizeof(window));
		append_le(text, static_cast<std::uint16_t>(request), sizeof(std::uint16_t));
		const hb::shared::password::sha256_digest digest = hb::shared::password::hmac_sha256(key, text);
		build_proof proof{};
		std::copy_n(digest.begin(), build_proof_bytes, proof.begin());
		return proof;
	}

	client_build_token make_build_token(const build_identity& identity, std::uint32_t window, message_id request)
	{
		return client_build_token{.build_id = identity.build_id,
		                          .window = window,
		                          .proof = compute_build_proof(identity.seed, identity.build_id, window, request)};
	}

	client_build_token make_build_token(message_id request, std::int32_t window_offset)
	{
		const std::uint32_t window = current_build_window() + static_cast<std::uint32_t>(window_offset);
		return make_build_token(local_build_identity(), window, request);
	}

	build_check check_build_token(const std::optional<client_build_token>& theirs, message_id request,
	                              const build_identity& ours, std::uint32_t our_window, bool enforced)
	{
		build_check check;
		if (theirs.has_value())
		{
			check.window_delta = static_cast<std::int64_t>(theirs->window) - static_cast<std::int64_t>(our_window);
		}
		if (!enforced)
		{
			return check;
		}
		if (!theirs.has_value())
		{
			check.result = build_check_result::absent;
		}
		else if (theirs->build_id != ours.build_id)
		{
			check.result = build_check_result::build_differs;
		}
		else if (check.window_delta > build_proof_window_tolerance || check.window_delta < -build_proof_window_tolerance)
		{
			check.result = build_check_result::window_skew;
		}
		else if (!proofs_equal(theirs->proof, compute_build_proof(ours.seed, ours.build_id, theirs->window, request)))
		{
			check.result = build_check_result::proof_differs;
		}
		return check;
	}

	std::string describe_build_refusal(const std::optional<client_build_token>& theirs, const build_check& check)
	{
		switch (check.result)
		{
		case build_check_result::absent:
			return "build check: no token sent (a legacy or v1 client)";
		case build_check_result::build_differs:
			// only a DIFFERENT id is named, since an equal one would state ours
			return std::format("build check: their Build ID {}+{} differs (window delta {})",
			                   theirs->build_id >> build_id_half_bits, theirs->build_id & build_id_half_mask,
			                   check.window_delta);
		case build_check_result::window_skew:
			return std::format("window check: window delta {} is past the tolerance of {}", check.window_delta,
			                   build_proof_window_tolerance);
		case build_check_result::proof_differs:
			return std::format("proof check: the proof does not verify (window delta {})", check.window_delta);
		case build_check_result::admitted:
		default:
			return "admitted";
		}
	}

	//============================================================================
	// account creation
	//============================================================================

	message account_create_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(name, account_name_size);
		writer.write_fixed_string(password, account_password_size);
		writer.write_fixed_string(email, account_email_size);
		write_build_token(writer, build);
		return writer.take();
	}

	std::optional<account_create_request> account_create_request::deserialize(const message& received)
	{
		return read_message<account_create_request>(received, [](payload_reader& reader, auto& request)
		{
			request.name = reader.read_fixed_string(account_name_size);
			request.password = reader.read_fixed_string(account_password_size);
			request.email = reader.read_fixed_string(account_email_size);
			request.build = read_build_token(reader);
		});
	}

	message account_create_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		write_server_window(writer, result == account_create_result::clock_skew, server_window);
		return writer.take();
	}

	std::optional<account_create_response> account_create_response::deserialize(const message& received)
	{
		return read_message<account_create_response>(received, [](payload_reader& reader, auto& response)
		{
			response.result = static_cast<account_create_result>(reader.read_u8());
			response.server_window = read_server_window(reader);
		});
	}

	//============================================================================
	// login and the character list
	//============================================================================

	message login_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(name, account_name_size);
		writer.write_fixed_string(password, account_password_size);
		write_build_token(writer, build);
		if (build.has_value() && profile.has_value())
		{
			write_machine_profile(writer, *profile);
		}
		return writer.take();
	}

	std::optional<login_request> login_request::deserialize(const message& received)
	{
		return read_message<login_request>(received, [](payload_reader& reader, auto& request)
		{
			request.name = reader.read_fixed_string(account_name_size);
			request.password = reader.read_fixed_string(account_password_size);
			request.build = read_build_token(reader);
			if (request.build.has_value())
			{
				request.profile = read_machine_profile(reader);
			}
		});
	}

	message login_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		write_character_list(writer, characters);
		switch (result)
		{
		case login_result::clock_skew:
			writer.write_u32(server_window);
			break;
		case login_result::ok:
			writer.write_u64(ledger_id);
			break;
		case login_result::account_suspended:
			write_i64(writer, suspended_until);
			break;
		default:
			break;
		}
		return writer.take();
	}

	std::optional<login_response> login_response::deserialize(const message& received)
	{
		return read_message<login_response>(received, [](payload_reader& reader, auto& response)
		{
			response.result = static_cast<login_result>(reader.read_u8());
			response.characters = read_character_list(reader);
			switch (response.result)
			{
			case login_result::clock_skew:
				response.server_window = read_server_window(reader);
				break;
			case login_result::ok:
				response.ledger_id = reader.read_u64();
				break;
			case login_result::account_suspended:
				response.suspended_until = read_i64(reader);
				break;
			default:
				break;
			}
		});
	}

	//============================================================================
	// character creation
	//============================================================================

	message character_create_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(account, account_name_size);
		writer.write_fixed_string(password, account_password_size);
		writer.write_fixed_string(name, character_name_size);
		write_appearance(writer, look);
		for (const std::uint8_t stat : stats)
		{
			writer.write_u8(stat);
		}
		write_build_token(writer, build);
		return writer.take();
	}

	std::optional<character_create_request> character_create_request::deserialize(const message& received)
	{
		return read_message<character_create_request>(received, [](payload_reader& reader, auto& request)
		{
			request.account = reader.read_fixed_string(account_name_size);
			request.password = reader.read_fixed_string(account_password_size);
			request.name = reader.read_fixed_string(character_name_size);
			read_appearance(reader, request.look);
			for (std::uint8_t& stat : request.stats)
			{
				stat = reader.read_u8();
			}
			request.build = read_build_token(reader);
		});
	}

	message character_create_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		write_character_list(writer, characters);
		write_server_window(writer, result == character_create_result::clock_skew, server_window);
		return writer.take();
	}

	std::optional<character_create_response>
	character_create_response::deserialize(const message& received)
	{
		return read_message<character_create_response>(received, [](payload_reader& reader, auto& response)
		{
			response.result = static_cast<character_create_result>(reader.read_u8());
			response.characters = read_character_list(reader);
			response.server_window = read_server_window(reader);
		});
	}

	//============================================================================
	// password change
	//============================================================================

	message change_password_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(account, account_name_size);
		writer.write_fixed_string(old_password, account_password_size);
		writer.write_fixed_string(new_password, account_password_size);
		write_build_token(writer, build);
		return writer.take();
	}

	std::optional<change_password_request> change_password_request::deserialize(const message& received)
	{
		return read_message<change_password_request>(received, [](payload_reader& reader, auto& request)
		{
			request.account = reader.read_fixed_string(account_name_size);
			request.old_password = reader.read_fixed_string(account_password_size);
			request.new_password = reader.read_fixed_string(account_password_size);
			request.build = read_build_token(reader);
		});
	}

	message change_password_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		write_server_window(writer, result == change_password_result::clock_skew, server_window);
		return writer.take();
	}

	std::optional<change_password_response>
	change_password_response::deserialize(const message& received)
	{
		return read_message<change_password_response>(received, [](payload_reader& reader, auto& response)
		{
			response.result = static_cast<change_password_result>(reader.read_u8());
			response.server_window = read_server_window(reader);
		});
	}

	//============================================================================
	// character deletion
	//============================================================================

	message delete_character_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(account, account_name_size);
		writer.write_fixed_string(password, account_password_size);
		writer.write_fixed_string(name, character_name_size);
		write_build_token(writer, build);
		return writer.take();
	}

	std::optional<delete_character_request> delete_character_request::deserialize(const message& received)
	{
		return read_message<delete_character_request>(received, [](payload_reader& reader, auto& request)
		{
			request.account = reader.read_fixed_string(account_name_size);
			request.password = reader.read_fixed_string(account_password_size);
			request.name = reader.read_fixed_string(character_name_size);
			request.build = read_build_token(reader);
		});
	}

	message delete_character_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		write_character_list(writer, characters);
		write_server_window(writer, result == delete_character_result::clock_skew, server_window);
		return writer.take();
	}

	std::optional<delete_character_response>
	delete_character_response::deserialize(const message& received)
	{
		return read_message<delete_character_response>(received, [](payload_reader& reader, auto& response)
		{
			response.result = static_cast<delete_character_result>(reader.read_u8());
			response.characters = read_character_list(reader);
			response.server_window = read_server_window(reader);
		});
	}

	//============================================================================
	// enter game
	//============================================================================

	message enter_game_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(account, account_name_size);
		writer.write_fixed_string(password, account_password_size);
		writer.write_fixed_string(character, character_name_size);
		write_build_token(writer, build);
		if (build.has_value() && ledger_id.has_value())
		{
			writer.write_u64(*ledger_id);
			writer.write_u8(force_logout ? enter_force_logout_on : enter_force_logout_off);
		}
		return writer.take();
	}

	std::optional<enter_game_request> enter_game_request::deserialize(const message& received)
	{
		return read_checked_message<enter_game_request>(received, [](payload_reader& reader, auto& request)
		{
			request.account = reader.read_fixed_string(account_name_size);
			request.password = reader.read_fixed_string(account_password_size);
			request.character = reader.read_fixed_string(character_name_size);
			request.build = read_build_token(reader);
			if (request.build.has_value() && reader.remaining() >= sizeof(std::uint64_t))
			{
				request.ledger_id = reader.read_u64();
				if (reader.remaining() >= sizeof(std::uint8_t))
				{
					const std::uint8_t force = reader.read_u8();
					if (force != enter_force_logout_off && force != enter_force_logout_on)
					{
						return false; // HB-0900: no third value
					}
					request.force_logout = force == enter_force_logout_on;
				}
			}
			return true;
		});
	}

	message enter_game_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		writer.write_fixed_string(world_host, host_name_size);
		writer.write_u16(world_port);
		writer.write_fixed_string(ticket, ticket_hex_size);
		switch (result)
		{
		case enter_game_result::clock_skew:
			writer.write_u32(server_window);
			break;
		case enter_game_result::account_suspended:
			write_i64(writer, suspended_until);
			break;
		case enter_game_result::already_in_game:
			writer.write_fixed_string(in_use_character, character_name_size);
			break;
		default:
			break;
		}
		return writer.take();
	}

	std::optional<enter_game_response> enter_game_response::deserialize(const message& received)
	{
		return read_message<enter_game_response>(received, [](payload_reader& reader, auto& response)
		{
			response.result = static_cast<enter_game_result>(reader.read_u8());
			response.world_host = reader.read_fixed_string(host_name_size);
			response.world_port = reader.read_u16();
			response.ticket = reader.read_fixed_string(ticket_hex_size);
			switch (response.result)
			{
			case enter_game_result::clock_skew:
				response.server_window = read_server_window(reader);
				break;
			case enter_game_result::account_suspended:
				response.suspended_until = read_i64(reader);
				break;
			case enter_game_result::already_in_game:
				response.in_use_character = reader.read_fixed_string(character_name_size);
				break;
			default:
				break;
			}
		});
	}

	//============================================================================
	// world entry
	//============================================================================

	message world_enter_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(character, character_name_size);
		writer.write_fixed_string(ticket, ticket_hex_size);
		write_build_token(writer, build);
		return writer.take();
	}

	std::optional<world_enter_request> world_enter_request::deserialize(const message& received)
	{
		return read_message<world_enter_request>(received, [](payload_reader& reader, auto& request)
		{
			request.character = reader.read_fixed_string(character_name_size);
			request.ticket = reader.read_fixed_string(ticket_hex_size);
			request.build = read_build_token(reader);
		});
	}

	message world_enter_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		writer.write_u32(object_id);
		writer.write_fixed_string(map_name, map_name_size);
		writer.write_i32(x);
		writer.write_i32(y);
		writer.write_u8(direction);
		write_appearance(writer, look);
		writer.write_fixed_string(name, character_name_size);
		writer.write_u16(level);
		writer.write_u64(experience);
		writer.write_u64(experience_next);
		for (const std::uint16_t stat : stats)
		{
			writer.write_u16(stat);
		}
		writer.write_u16(unspent_stat_points);
		writer.write_i32(hp);
		writer.write_i32(max_hp);
		writer.write_i32(mp);
		writer.write_i32(max_mp);
		writer.write_i32(sp);
		writer.write_i32(max_sp);
		writer.write_i32(hunger);
		writer.write_i32(max_hunger);
		writer.write_u8(faction);
		writer.write_u8(engagement);
		writer.write_i32(criminal_count);
		writer.write_u8(damage_allowed);
		writer.write_u8(critical_strikes); // appended (HB-0424)
		writer.write_u8(max_critical_strikes);
		writer.write_u8(archetype_id); // appended (HB-0629, HB-0633)
		writer.write_u32(character_id);
		write_server_window(writer, result == world_enter_result::clock_skew, server_window);
		writer.write_u8(holiday); // appended (HB-0751), after the optional window so older payloads still parse
		writer.write_fixed_string(layout_name, map_name_size); // appended (HB-0752)
		writer.write_u32(map_id); // appended (HB-0757)
		return writer.take();
	}

	std::optional<world_enter_response> world_enter_response::deserialize(const message& received)
	{
		return read_message<world_enter_response>(received, [](payload_reader& reader, auto& response)
		{
			response.result = static_cast<world_enter_result>(reader.read_u8());
			response.object_id = reader.read_u32();
			response.map_name = reader.read_fixed_string(map_name_size);
			response.x = reader.read_i32();
			response.y = reader.read_i32();
			response.direction = reader.read_u8();
			read_appearance(reader, response.look);
			response.name = reader.read_fixed_string(character_name_size);
			response.level = reader.read_u16();
			response.experience = reader.read_u64();
			response.experience_next = reader.read_u64();
			for (std::uint16_t& stat : response.stats)
			{
				stat = reader.read_u16();
			}
			response.unspent_stat_points = reader.read_u16();
			response.hp = reader.read_i32();
			response.max_hp = reader.read_i32();
			response.mp = reader.read_i32();
			response.max_mp = reader.read_i32();
			response.sp = reader.read_i32();
			response.max_sp = reader.read_i32();
			response.hunger = reader.read_i32();
			response.max_hunger = reader.read_i32();
			response.faction = reader.read_u8();
			response.engagement = reader.read_u8();
			response.criminal_count = reader.read_i32();
			response.damage_allowed = reader.read_u8();
			response.critical_strikes = reader.read_u8();
			response.max_critical_strikes = reader.read_u8();
			// the trailing pair is optional: absent on a server without it, so both stay 0
			constexpr std::size_t identity_tail_bytes = sizeof(std::uint8_t) + sizeof(std::uint32_t);
			if (reader.remaining() >= identity_tail_bytes)
			{
				response.archetype_id = reader.read_u8();
				response.character_id = reader.read_u32();
			}
			// only a clock-skew refusal carries the window (as the writer decides); bytes that follow belong to later fields
			if (response.result == world_enter_result::clock_skew)
			{
				response.server_window = read_server_window(reader);
			}
			// the holiday is the last byte, absent on an older server (stays none)
			if (reader.remaining() >= sizeof(std::uint8_t))
			{
				response.holiday = reader.read_u8();
			}
			// HB-0752: the layout name follows the holiday; absent on an older server (stays empty)
			if (reader.remaining() >= map_name_size)
			{
				response.layout_name = reader.read_fixed_string(map_name_size);
			}
			// HB-0757: the map's own id follows the layout name; absent on an older server (stays 0)
			if (reader.remaining() >= sizeof(std::uint32_t))
			{
				response.map_id = reader.read_u32();
			}
		});
	}

	message world_rules::serialize() const
	{
		payload_writer writer(id);
		writer.write_i32(stat_cap_per);
		writer.write_i32(stat_total_max);
		writer.write_i32(attack_swing_ms);
		writer.write_i32(crit_attack_range);
		writer.write_i32(hand_damage_floor);
		writer.write_i32(hand_str_per_damage_side);
		writer.write_i32(str_damage_ppm_per_point);
		writer.write_i32(shop_repair_rate_per_mille);
		writer.write_i32(ranged_max_range_tiles);
		writer.write_u8(spell_int_requirement_ignored);
		writer.write_i32(agi_damage_bonus_per_mille); // appended (HB-0775)
		writer.write_u8(full_swing_slowest_pct);
		writer.write_u16(attack_swing_floor_ms); // appended (HB-0840)
		writer.write_u32(weapon_poison_tick_ms); // appended (HB-0840 G.5)
		return writer.take();
	}

	std::optional<world_rules> world_rules::deserialize(const message& received)
	{
		return read_message<world_rules>(received, [](payload_reader& reader, auto& rules)
		{
			rules.stat_cap_per = reader.read_i32();
			rules.stat_total_max = reader.read_i32();
			rules.attack_swing_ms = reader.read_i32();
			rules.crit_attack_range = reader.read_i32();
			rules.hand_damage_floor = reader.read_i32();
			rules.hand_str_per_damage_side = reader.read_i32();
			rules.str_damage_ppm_per_point = reader.read_i32();
			rules.shop_repair_rate_per_mille = reader.read_i32();
			rules.ranged_max_range_tiles = reader.read_i32();
			rules.spell_int_requirement_ignored = reader.read_u8();
			// HB-0775: appended; absent on an older server (both stay 0)
			if (reader.remaining() >= sizeof(std::int32_t) + sizeof(std::uint8_t))
			{
				rules.agi_damage_bonus_per_mille = reader.read_i32();
				rules.full_swing_slowest_pct = reader.read_u8();
			}
			// HB-0840: appended; absent on an older server (stays 0: no haste floor)
			if (reader.remaining() >= sizeof(std::uint16_t))
			{
				rules.attack_swing_floor_ms = reader.read_u16();
			}
			// HB-0840 G.5: appended; absent on an older server (stays 0: the tooltip names no interval)
			if (reader.remaining() >= sizeof(std::uint32_t))
			{
				rules.weapon_poison_tick_ms = reader.read_u32();
			}
		});
	}

	//============================================================================
	// in-world movement
	//============================================================================

	message move_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(sequence);
		writer.write_u16(static_cast<std::uint16_t>(from_x));
		writer.write_u16(static_cast<std::uint16_t>(from_y));
		writer.write_u16(static_cast<std::uint16_t>(to_x));
		writer.write_u16(static_cast<std::uint16_t>(to_y));
		writer.write_u8(direction);
		writer.write_u8(running);
		return writer.take();
	}

	std::optional<move_request> move_request::deserialize(const message& received)
	{
		return read_message<move_request>(received, [](payload_reader& reader, auto& request)
		{
			request.sequence = reader.read_u16();
			request.from_x = static_cast<std::int16_t>(reader.read_u16());
			request.from_y = static_cast<std::int16_t>(reader.read_u16());
			request.to_x = static_cast<std::int16_t>(reader.read_u16());
			request.to_y = static_cast<std::int16_t>(reader.read_u16());
			request.direction = reader.read_u8();
			request.running = reader.read_u8();
		});
	}

	message move_confirm::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(sequence);
		return writer.take();
	}

	std::optional<move_confirm> move_confirm::deserialize(const message& received)
	{
		return read_message<move_confirm>(received, [](payload_reader& reader, auto& response)
		{
			response.sequence = reader.read_u16();
		});
	}

	message move_reject::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(sequence);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u8(direction);
		writer.write_u8(static_cast<std::uint8_t>(reason));
		return writer.take();
	}

	std::optional<move_reject> move_reject::deserialize(const message& received)
	{
		return read_message<move_reject>(received, [](payload_reader& reader, auto& response)
		{
			response.sequence = reader.read_u16();
			response.x = static_cast<std::int16_t>(reader.read_u16());
			response.y = static_cast<std::int16_t>(reader.read_u16());
			response.direction = reader.read_u8();
			response.reason = static_cast<move_reject_reason>(reader.read_u8());
		});
	}

	message stance_change_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(combat_stance);
		return writer.take();
	}

	std::optional<stance_change_request> stance_change_request::deserialize(const message& received)
	{
		return read_message<stance_change_request>(received, [](payload_reader& reader, auto& response)
		{
			response.combat_stance = reader.read_u8();
		});
	}

	message facing_change_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(direction);
		return writer.take();
	}

	std::optional<facing_change_request> facing_change_request::deserialize(const message& received)
	{
		return read_message<facing_change_request>(received, [](payload_reader& reader, auto& response)
		{
			response.direction = reader.read_u8();
		});
	}

	message entity_facing_changed::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u8(direction);
		return writer.take();
	}

	std::optional<entity_facing_changed> entity_facing_changed::deserialize(const message& received)
	{
		return read_message<entity_facing_changed>(received, [](payload_reader& reader, auto& response)
		{
			response.object_id = reader.read_u32();
			response.direction = reader.read_u8();
		});
	}

	message entity_status_changed::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u8(faction);
		writer.write_u8(engagement);
		writer.write_u32(static_cast<std::uint32_t>(criminal_count));
		writer.write_u8(combat_stance);
		writer.write_u8(dead);
		return writer.take();
	}

	std::optional<entity_status_changed> entity_status_changed::deserialize(const message& received)
	{
		return read_message<entity_status_changed>(received, [](payload_reader& reader, auto& response)
		{
			response.object_id = reader.read_u32();
			response.faction = reader.read_u8();
			response.engagement = reader.read_u8();
			response.criminal_count = static_cast<std::int32_t>(reader.read_u32());
			response.combat_stance = reader.read_u8();
			response.dead = reader.read_u8();
		});
	}

	message server_time_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(client_token);
		return writer.take();
	}

	std::optional<server_time_request> server_time_request::deserialize(const message& received)
	{
		return read_message<server_time_request>(received, [](payload_reader& reader, auto& request)
		{
			request.client_token = reader.read_u32();
		});
	}

	message revive_request::serialize() const
	{
		// no payload: the identity is the connection it arrives on
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<revive_request> revive_request::deserialize(const message& received)
	{
		return read_message<revive_request>(received, [](payload_reader& reader, auto& request)
		{
			static_cast<void>(reader);
			static_cast<void>(request);
		});
	}

	message allocate_stats_request::serialize() const
	{
		payload_writer writer(id);
		for (const std::int16_t delta : deltas)
		{
			writer.write_u16(static_cast<std::uint16_t>(delta));
		}
		return writer.take();
	}

	std::optional<allocate_stats_request> allocate_stats_request::deserialize(const message& received)
	{
		return read_message<allocate_stats_request>(received, [](payload_reader& reader, auto& request)
		{
			for (std::int16_t& delta : request.deltas)
			{
				delta = static_cast<std::int16_t>(reader.read_u16());
			}
		});
	}

	message stats_updated::serialize() const
	{
		payload_writer writer(id);
		for (const std::uint16_t stat : stats)
		{
			writer.write_u16(stat);
		}
		writer.write_u16(unspent_stat_points);
		writer.write_i32(hp);
		writer.write_i32(max_hp);
		writer.write_i32(mp);
		writer.write_i32(max_mp);
		writer.write_i32(sp);
		writer.write_i32(max_sp);
		return writer.take();
	}

	std::optional<stats_updated> stats_updated::deserialize(const message& received)
	{
		return read_message<stats_updated>(received, [](payload_reader& reader, auto& response)
		{
			for (std::uint16_t& stat : response.stats)
			{
				stat = reader.read_u16();
			}
			response.unspent_stat_points = reader.read_u16();
			response.hp = reader.read_i32();
			response.max_hp = reader.read_i32();
			response.mp = reader.read_i32();
			response.max_mp = reader.read_i32();
			response.sp = reader.read_i32();
			response.max_sp = reader.read_i32();
		});
	}

	//============================================================================
	// NPC dialogue (working/reference/historical/docs/plans/npc-dialogue.md) - id-only conversation flow
	//============================================================================

	message npc_interact_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		return writer.take();
	}

	std::optional<npc_interact_request> npc_interact_request::deserialize(const message& received)
	{
		return read_message<npc_interact_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
		});
	}

	message npc_interact_open::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(greeting_id);
		return writer.take();
	}

	std::optional<npc_interact_open> npc_interact_open::deserialize(const message& received)
	{
		return read_message<npc_interact_open>(received, [](payload_reader& reader, auto& open)
		{
			open.npc_ucid = reader.read_u32();
			open.greeting_id = reader.read_u32();
		});
	}

	message npc_offering_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(offering_id);
		return writer.take();
	}

	std::optional<npc_offering_request> npc_offering_request::deserialize(const message& received)
	{
		return read_message<npc_offering_request>(received, read_npc_offering<npc_offering_request>);
	}

	message npc_talk_state::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(node_id);
		return writer.take();
	}

	std::optional<npc_talk_state> npc_talk_state::deserialize(const message& received)
	{
		return read_message<npc_talk_state>(received, [](payload_reader& reader, auto& state)
		{
			state.npc_ucid = reader.read_u32();
			state.node_id = reader.read_u32();
		});
	}

	message npc_choice_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(choice_id);
		return writer.take();
	}

	std::optional<npc_choice_request> npc_choice_request::deserialize(const message& received)
	{
		return read_message<npc_choice_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
			request.choice_id = reader.read_u32();
		});
	}

	message npc_leave_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		return writer.take();
	}

	std::optional<npc_leave_request> npc_leave_request::deserialize(const message& received)
	{
		return read_message<npc_leave_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
		});
	}

	message npc_interact_end::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		return writer.take();
	}

	std::optional<npc_interact_end> npc_interact_end::deserialize(const message& received)
	{
		return read_message<npc_interact_end>(received, [](payload_reader& reader, auto& end)
		{
			end.npc_ucid = reader.read_u32();
		});
	}

	//============================================================================
	// shops (.claude/design/plans/completed/shop-dialog.md) - ids + prices only; display data is cached
	//============================================================================

	message shop_open_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(offering_id);
		return writer.take();
	}

	std::optional<shop_open_request> shop_open_request::deserialize(const message& received)
	{
		return read_message<shop_open_request>(received, read_npc_offering<shop_open_request>);
	}

	message shop_open::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(shop_id);
		writer.write_u8(can_buy);
		writer.write_u8(can_sell);
		writer.write_u8(can_repair);
		const std::size_t stock_count = std::min(stock.size(), max_shop_stock);
		writer.write_u16(static_cast<std::uint16_t>(stock_count));
		for (std::size_t i = 0; i < stock_count; ++i)
		{
			writer.write_u32(stock[i].item_id);
			writer.write_i32(stock[i].buy_price);
			const std::size_t cost_count = std::min(stock[i].costs.size(), max_shop_costs);
			writer.write_u8(static_cast<std::uint8_t>(cost_count));
			for (std::size_t c = 0; c < cost_count; ++c)
			{
				writer.write_u32(stock[i].costs[c].currency_item_id);
				writer.write_u32(stock[i].costs[c].amount);
			}
		}
		write_shop_sold_rows(writer, sold);
		return writer.take();
	}

	std::optional<shop_open> shop_open::deserialize(const message& received)
	{
		return read_message<shop_open>(received, [](payload_reader& reader, auto& open)
		{
			open.npc_ucid = reader.read_u32();
			open.shop_id = reader.read_u32();
			open.can_buy = reader.read_u8();
			open.can_sell = reader.read_u8();
			open.can_repair = reader.read_u8();
			const std::size_t stock_count = std::min<std::size_t>(reader.read_u16(), max_shop_stock);
			open.stock.reserve(stock_count);
			for (std::size_t i = 0; i < stock_count; ++i)
			{
				shop_stock_row row;
				row.item_id = reader.read_u32();
				row.buy_price = reader.read_i32();
				// every sent cost is read, so a malformed count never shifts the rows after it; past the cap is dropped
				const std::size_t cost_count = reader.read_u8();
				for (std::size_t c = 0; c < cost_count; ++c)
				{
					shop_cost_row cost;
					cost.currency_item_id = reader.read_u32();
					cost.amount = reader.read_u32();
					if (row.costs.size() < max_shop_costs)
					{
						row.costs.push_back(cost);
					}
				}
				open.stock.push_back(std::move(row));
			}
			open.sold = read_shop_sold_rows(reader);
		});
	}

	message shop_buy_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(item_id);
		writer.write_u32(quantity);
		return writer.take();
	}

	std::optional<shop_buy_request> shop_buy_request::deserialize(const message& received)
	{
		return read_message<shop_buy_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
			request.item_id = reader.read_u32();
			request.quantity = reader.read_u32();
		});
	}

	message shop_sell_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u64(row_id);
		writer.write_u32(quantity);
		return writer.take();
	}

	std::optional<shop_sell_request> shop_sell_request::deserialize(const message& received)
	{
		return read_message<shop_sell_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
			request.row_id = reader.read_u64();
			request.quantity = reader.read_u32();
		});
	}

	message shop_buyback_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u64(buyback_id);
		return writer.take();
	}

	std::optional<shop_buyback_request> shop_buyback_request::deserialize(const message& received)
	{
		return read_message<shop_buyback_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
			request.buyback_id = reader.read_u64();
		});
	}

	message shop_repair_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u64(row_id);
		writer.write_u8(repair_all);
		return writer.take();
	}

	std::optional<shop_repair_request> shop_repair_request::deserialize(const message& received)
	{
		return read_message<shop_repair_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
			request.row_id = reader.read_u64();
			request.repair_all = reader.read_u8();
		});
	}

	message shop_state::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		write_shop_sold_rows(writer, sold);
		return writer.take();
	}

	std::optional<shop_state> shop_state::deserialize(const message& received)
	{
		return read_message<shop_state>(received, [](payload_reader& reader, auto& state)
		{
			state.npc_ucid = reader.read_u32();
			state.sold = read_shop_sold_rows(reader);
		});
	}

	message shop_sell_offers::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		// the caller checked fits(); every row is written, so an oversize list fails at the frame, never quietly
		writer.write_u16(static_cast<std::uint16_t>(offers.size()));
		for (const shop_sell_offer_row& row : offers)
		{
			writer.write_u64(row.row_id);
			writer.write_i32(row.unit_offer);
			writer.write_u8(row.sellable);
		}
		return writer.take();
	}

	std::optional<shop_sell_offers> shop_sell_offers::deserialize(const message& received)
	{
		bool within_bound = true;
		std::optional<shop_sell_offers> value =
			read_message<shop_sell_offers>(received, [&within_bound](payload_reader& reader, auto& offers_message)
		{
			offers_message.npc_ucid = reader.read_u32();
			const std::size_t count = reader.read_u16();
			if (count > max_shop_sell_offers)
			{
				within_bound = false; // refused, never clamped
				return;
			}
			offers_message.offers.reserve(count);
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				shop_sell_offer_row row;
				row.row_id = reader.read_u64();
				row.unit_offer = reader.read_i32();
				row.sellable = reader.read_u8();
				offers_message.offers.push_back(row);
			}
		});
		if (!within_bound)
		{
			return std::nullopt;
		}
		return value;
	}
	//============================================================================
	// chat (.claude/design/plans/completed/chat_system.md)
	//============================================================================

	// chat text is variable-length (a padded field would waste bytes on every recipient); the name stays fixed

	message chat_send_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(channel));
		writer.write_string(text);
		return writer.take();
	}

	std::optional<chat_send_request> chat_send_request::deserialize(const message& received)
	{
		return read_message<chat_send_request>(received, [](payload_reader& reader, auto& request)
		{
			request.channel = static_cast<chat_channel>(reader.read_u8());
			request.text = reader.read_string();
		});
	}

	message chat_rejected::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(reason));
		return writer.take();
	}

	std::optional<chat_rejected> chat_rejected::deserialize(const message& received)
	{
		return read_message<chat_rejected>(received, [](payload_reader& reader, auto& notice)
		{
			notice.reason = static_cast<chat_reject>(reader.read_u8());
		});
	}

	//----------------------------------------------------------------------------
	// whispers (HB-0562)
	//----------------------------------------------------------------------------

	message whisper_send_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(target_name, character_name_size);
		writer.write_string(text);
		return writer.take();
	}

	std::optional<whisper_send_request> whisper_send_request::deserialize(const message& received)
	{
		return read_message<whisper_send_request>(received, [](payload_reader& reader, auto& request)
		{
			request.target_name = reader.read_fixed_string(character_name_size);
			request.text = reader.read_string();
		});
	}

	message whisper_message::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(direction));
		writer.write_fixed_string(correspondent_name, character_name_size);
		writer.write_u8(correspondent_side);
		writer.write_u8(correspondent_gm);
		writer.write_string(text);
		return writer.take();
	}

	std::optional<whisper_message> whisper_message::deserialize(const message& received)
	{
		return read_message<whisper_message>(received, [](payload_reader& reader, auto& line)
		{
			line.direction = static_cast<whisper_direction>(reader.read_u8());
			line.correspondent_name = reader.read_fixed_string(character_name_size);
			line.correspondent_side = reader.read_u8();
			line.correspondent_gm = reader.read_u8();
			line.text = reader.read_string();
		});
	}

	message whisper_undelivered::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(target_name, character_name_size);
		writer.write_u8(static_cast<std::uint8_t>(reason));
		return writer.take();
	}

	std::optional<whisper_undelivered> whisper_undelivered::deserialize(const message& received)
	{
		return read_message<whisper_undelivered>(received, [](payload_reader& reader, auto& notice)
		{
			notice.target_name = reader.read_fixed_string(character_name_size);
			notice.reason = static_cast<whisper_undelivered_reason>(reader.read_u8());
		});
	}

	message whisper_presence_query::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(names.size(), max_whisper_presence_names);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t index = 0; index < count; ++index)
		{
			writer.write_fixed_string(names[index], character_name_size);
		}
		return writer.take();
	}

	std::optional<whisper_presence_query> whisper_presence_query::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<whisper_presence_query> query =
			read_message<whisper_presence_query>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			if (count > max_whisper_presence_names)
			{
				well_formed = false;
				return;
			}
			value.names.reserve(count);
			for (std::size_t index = 0; index < count; ++index)
			{
				value.names.push_back(reader.read_fixed_string(character_name_size));
			}
			well_formed = reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return query;
	}

	message whisper_presence::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(entries.size(), max_whisper_presence_names);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t index = 0; index < count; ++index)
		{
			writer.write_fixed_string(entries[index].name, character_name_size);
			writer.write_u8(entries[index].online);
		}
		return writer.take();
	}

	std::optional<whisper_presence> whisper_presence::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<whisper_presence> presence =
			read_message<whisper_presence>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			if (count > max_whisper_presence_names)
			{
				well_formed = false;
				return;
			}
			value.entries.reserve(count);
			for (std::size_t index = 0; index < count; ++index)
			{
				whisper_presence_entry entry;
				entry.name = reader.read_fixed_string(character_name_size);
				entry.online = reader.read_u8();
				value.entries.push_back(std::move(entry));
			}
			well_formed = reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return presence;
	}

	//----------------------------------------------------------------------------
	// chat item links (HB-0844)
	//----------------------------------------------------------------------------

	message chat_item_lookup_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(uiid);
		return writer.take();
	}

	std::optional<chat_item_lookup_request> chat_item_lookup_request::deserialize(const message& received)
	{
		return read_checked_message<chat_item_lookup_request>(received, [](payload_reader& reader, auto& request)
		{
			request.uiid = reader.read_u32();
			return reader.remaining() == 0;
		});
	}

	message chat_item_lookup_result::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(uiid);
		writer.write_u8(static_cast<std::uint8_t>(status));
		writer.write_u32(item_id);
		writer.write_u16(affix_id);
		writer.write_u16(color_id);
		writer.write_u16(current_durability);
		writer.write_u16(max_durability);
		writer.write_i32(unit_value);
		writer.write_u8(is_soulbound);
		return writer.take();
	}

	std::optional<chat_item_lookup_result> chat_item_lookup_result::deserialize(const message& received)
	{
		return read_checked_message<chat_item_lookup_result>(received, [](payload_reader& reader, auto& result)
		{
			result.uiid = reader.read_u32();
			result.status = static_cast<chat_item_lookup_status>(reader.read_u8());
			result.item_id = reader.read_u32();
			result.affix_id = reader.read_u16();
			result.color_id = reader.read_u16();
			result.current_durability = reader.read_u16();
			result.max_durability = reader.read_u16();
			result.unit_value = reader.read_i32();
			result.is_soulbound = reader.read_u8();
			return reader.remaining() == 0;
		});
	}

	//----------------------------------------------------------------------------
	// friends and ignores (HB-0563)
	//----------------------------------------------------------------------------

	message social_list::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(visibility.size()));
		for (const social_visibility value : visibility)
		{
			writer.write_u8(static_cast<std::uint8_t>(value));
		}
		const std::size_t friend_count = std::min(friends.size(), max_social_friends);
		writer.write_u8(static_cast<std::uint8_t>(friend_count));
		for (std::size_t index = 0; index < friend_count; ++index)
		{
			write_friend_presence_entry(writer, friends[index]);
		}
		const std::size_t ignore_count = std::min(ignores.size(), max_social_ignores);
		writer.write_u8(static_cast<std::uint8_t>(ignore_count));
		for (std::size_t index = 0; index < ignore_count; ++index)
		{
			writer.write_fixed_string(ignores[index], character_name_size);
		}
		return writer.take();
	}

	std::optional<social_list> social_list::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<social_list> list =
			read_message<social_list>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			if (reader.read_u8() != social_visibility_field_count)
			{
				well_formed = false;
				return;
			}
			for (social_visibility& field : value.visibility)
			{
				const std::uint8_t raw = reader.read_u8();
				if (!is_social_visibility(raw))
				{
					well_formed = false;
					return;
				}
				field = static_cast<social_visibility>(raw);
			}
			const std::size_t friend_count = reader.read_u8();
			if (friend_count > max_social_friends)
			{
				well_formed = false;
				return;
			}
			value.friends.reserve(friend_count);
			for (std::size_t index = 0; index < friend_count; ++index)
			{
				value.friends.push_back(read_friend_presence_entry(reader));
			}
			const std::size_t ignore_count = reader.read_u8();
			if (ignore_count > max_social_ignores)
			{
				well_formed = false;
				return;
			}
			value.ignores.reserve(ignore_count);
			for (std::size_t index = 0; index < ignore_count; ++index)
			{
				value.ignores.push_back(reader.read_fixed_string(character_name_size));
			}
			well_formed = reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return list;
	}

	message social_add_request::serialize() const
	{
		return write_social_name_request(*this);
	}

	std::optional<social_add_request> social_add_request::deserialize(const message& received)
	{
		return read_social_name_request<social_add_request>(received);
	}

	message social_remove_request::serialize() const
	{
		return write_social_name_request(*this);
	}

	std::optional<social_remove_request> social_remove_request::deserialize(const message& received)
	{
		return read_social_name_request<social_remove_request>(received);
	}

	message social_result::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(kind));
		writer.write_u8(static_cast<std::uint8_t>(operation));
		writer.write_u8(static_cast<std::uint8_t>(reason));
		writer.write_fixed_string(name, character_name_size);
		return writer.take();
	}

	std::optional<social_result> social_result::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<social_result> result =
			read_message<social_result>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			const std::uint8_t kind = reader.read_u8();
			const std::uint8_t operation = reader.read_u8();
			const std::uint8_t reason = reader.read_u8();
			value.name = reader.read_fixed_string(character_name_size);
			// the reason passes unchecked: a client older than a new reason falls back on it rather than hearing nothing
			well_formed = is_social_kind(kind) &&
			              operation <= static_cast<std::uint8_t>(social_operation::set_visibility) &&
			              reader.remaining() == 0;
			value.kind = static_cast<social_kind>(kind);
			value.operation = static_cast<social_operation>(operation);
			value.reason = static_cast<social_reason>(reason);
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return result;
	}

	message friend_presence::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(entries.size(), max_social_friends);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t index = 0; index < count; ++index)
		{
			write_friend_presence_entry(writer, entries[index]);
		}
		return writer.take();
	}

	std::optional<friend_presence> friend_presence::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<friend_presence> presence =
			read_message<friend_presence>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			if (count == 0 || count > max_social_friends)
			{
				well_formed = false; // a push always carries at least one changed friend
				return;
			}
			value.entries.reserve(count);
			for (std::size_t index = 0; index < count; ++index)
			{
				value.entries.push_back(read_friend_presence_entry(reader));
			}
			well_formed = reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return presence;
	}

	message social_visibility_set::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(field);
		writer.write_u8(value);
		return writer.take();
	}

	std::optional<social_visibility_set> social_visibility_set::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<social_visibility_set> request =
			read_message<social_visibility_set>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			value.field = reader.read_u8();
			value.value = reader.read_u8();
			well_formed = reader.remaining() == 0; // the values stay raw: the server answers them with bad_value
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return request;
	}

	//----------------------------------------------------------------------------
	// mail (HB-0605)
	//----------------------------------------------------------------------------

	namespace
	{
		// read_message, then nullopt when the fields called the payload bad or bytes trail them.
		template <typename message_type, typename read_fields_type>
		[[nodiscard]] std::optional<message_type> read_exact_message(const message& received,
		                                                            read_fields_type&& read_fields)
		{
			bool well_formed = true;
			std::optional<message_type> value = read_message<message_type>(
				received, [&well_formed, &read_fields](payload_reader& reader, auto& fields)
			{
				well_formed = read_fields(reader, fields) && reader.remaining() == 0;
			});
			if (!well_formed)
			{
				return std::nullopt;
			}
			return value;
		}
	} // namespace

	message mail_inbox_request::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<mail_inbox_request> mail_inbox_request::deserialize(const message& received)
	{
		return read_exact_message<mail_inbox_request>(received, [](payload_reader&, auto&) { return true; });
	}

	message mail_inbox::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(total_count);
		const std::size_t count = std::min(letters.size(), max_mail_shown);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t index = 0; index < count; ++index)
		{
			const mail_inbox_entry& entry = letters[index];
			writer.write_u64(entry.letter_id);
			writer.write_u8(static_cast<std::uint8_t>(entry.sender_kind));
			writer.write_fixed_string(entry.sender_name, character_name_size);
			writer.write_string(std::string_view(entry.subject).substr(0, mail_subject_wire_size));
			write_i64(writer, entry.sent_at);
			write_i64(writer, entry.expires_at);
			writer.write_u8(entry.flags);
			writer.write_u8(entry.attachment_count);
			write_i64(writer, entry.gold);
		}
		return writer.take();
	}

	std::optional<mail_inbox> mail_inbox::deserialize(const message& received)
	{
		return read_exact_message<mail_inbox>(received, [](payload_reader& reader, auto& value)
		{
			value.total_count = reader.read_u16();
			const std::size_t count = reader.read_u8();
			if (count > max_mail_shown)
			{
				return false;
			}
			value.letters.reserve(count);
			for (std::size_t index = 0; index < count; ++index)
			{
				mail_inbox_entry entry;
				entry.letter_id = reader.read_u64();
				const std::uint8_t kind = reader.read_u8();
				if (kind > static_cast<std::uint8_t>(mail_sender_kind::system))
				{
					return false;
				}
				entry.sender_kind = static_cast<mail_sender_kind>(kind);
				entry.sender_name = reader.read_fixed_string(character_name_size);
				entry.subject = reader.read_string();
				if (entry.subject.size() > mail_subject_wire_size)
				{
					return false;
				}
				entry.sent_at = read_i64(reader);
				entry.expires_at = read_i64(reader);
				entry.flags = reader.read_u8();
				entry.attachment_count = reader.read_u8();
				entry.gold = read_i64(reader);
				value.letters.push_back(std::move(entry));
			}
			return true;
		});
	}

	message mail_open_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(letter_id);
		return writer.take();
	}

	std::optional<mail_open_request> mail_open_request::deserialize(const message& received)
	{
		return read_exact_message<mail_open_request>(received, [](payload_reader& reader, auto& value)
		{
			value.letter_id = reader.read_u64();
			return true;
		});
	}

	message mail_letter::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(letter_id);
		writer.write_string(std::string_view(body).substr(0, mail_body_wire_size));
		write_i64(writer, gold);
		const std::size_t count = std::min(items.size(), max_mail_attachments);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t index = 0; index < count; ++index)
		{
			write_inventory_item(writer, items[index]);
		}
		return writer.take();
	}

	std::optional<mail_letter> mail_letter::deserialize(const message& received)
	{
		return read_exact_message<mail_letter>(received, [](payload_reader& reader, auto& value)
		{
			value.letter_id = reader.read_u64();
			value.body = reader.read_string();
			value.gold = read_i64(reader);
			const std::size_t count = reader.read_u8();
			if (value.body.size() > mail_body_wire_size || count > max_mail_attachments)
			{
				return false;
			}
			value.items.resize(count);
			for (inventory_item& item : value.items)
			{
				read_inventory_item(reader, item);
			}
			return true;
		});
	}

	message mail_take_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(letter_id);
		writer.write_u64(item_row_id);
		return writer.take();
	}

	std::optional<mail_take_request> mail_take_request::deserialize(const message& received)
	{
		return read_exact_message<mail_take_request>(received, [](payload_reader& reader, auto& value)
		{
			value.letter_id = reader.read_u64();
			value.item_row_id = reader.read_u64();
			return true;
		});
	}

	message mail_delete_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(letter_id);
		return writer.take();
	}

	std::optional<mail_delete_request> mail_delete_request::deserialize(const message& received)
	{
		return read_exact_message<mail_delete_request>(received, [](payload_reader& reader, auto& value)
		{
			value.letter_id = reader.read_u64();
			return true;
		});
	}

	message mail_send_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(recipient_name, character_name_size);
		writer.write_string(subject);
		writer.write_string(body);
		write_i64(writer, gold);
		const std::size_t count = std::min(item_row_ids.size(), max_mail_attachments);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t index = 0; index < count; ++index)
		{
			writer.write_u64(item_row_ids[index]);
		}
		writer.write_u8(as_gm);
		return writer.take();
	}

	std::optional<mail_send_request> mail_send_request::deserialize(const message& received)
	{
		return read_exact_message<mail_send_request>(received, [](payload_reader& reader, auto& value)
		{
			value.recipient_name = reader.read_fixed_string(character_name_size);
			value.subject = reader.read_string();
			value.body = reader.read_string();
			value.gold = read_i64(reader);
			const std::size_t count = reader.read_u8();
			if (count > max_mail_attachments)
			{
				return false;
			}
			value.item_row_ids.reserve(count);
			for (std::size_t index = 0; index < count; ++index)
			{
				value.item_row_ids.push_back(reader.read_u64());
			}
			value.as_gm = reader.read_u8();
			return value.as_gm <= 1;
		});
	}

	message mail_result::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(operation));
		writer.write_u8(static_cast<std::uint8_t>(reason));
		writer.write_u64(letter_id);
		writer.write_fixed_string(recipient_name, character_name_size);
		return writer.take();
	}

	std::optional<mail_result> mail_result::deserialize(const message& received)
	{
		return read_exact_message<mail_result>(received, [](payload_reader& reader, auto& value)
		{
			const std::uint8_t operation = reader.read_u8();
			// the reason passes unchecked: a client older than a new reason falls back on it rather than hearing nothing
			value.reason = static_cast<mail_reason>(reader.read_u8());
			value.letter_id = reader.read_u64();
			value.recipient_name = reader.read_fixed_string(character_name_size);
			value.operation = static_cast<mail_operation>(operation);
			return operation <= static_cast<std::uint8_t>(mail_operation::open);
		});
	}

	message path_choice_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u8(archetype_id);
		return writer.take();
	}

	std::optional<path_choice_request> path_choice_request::deserialize(const message& received)
	{
		return read_exact_message<path_choice_request>(received, [](payload_reader& reader, auto& value)
		{
			value.npc_ucid = reader.read_u32();
			value.archetype_id = reader.read_u8();
			return true;
		});
	}

	message path_choice_result::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(result));
		writer.write_u8(archetype_id);
		const std::size_t count = std::min(spell_ids.size(), max_path_choice_spells);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(spell_ids[i]);
		}
		return writer.take();
	}

	std::optional<path_choice_result> path_choice_result::deserialize(const message& received)
	{
		return read_exact_message<path_choice_result>(received, [](payload_reader& reader, auto& value)
		{
			// the result passes unchecked: a client older than a new result falls back on it rather than hearing nothing
			value.result = static_cast<path_choice_outcome>(reader.read_u8());
			value.archetype_id = reader.read_u8();
			const std::size_t count = reader.read_u8();
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				value.spell_ids.push_back(reader.read_u16());
			}
			return true;
		});
	}

	message spell_grants::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(spell_ids.size(), max_spell_grants);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(spell_ids[i]);
		}
		return writer.take();
	}

	std::optional<spell_grants> spell_grants::deserialize(const message& received)
	{
		return read_exact_message<spell_grants>(received, [](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			if (count > max_spell_grants)
			{
				return false;
			}
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				value.spell_ids.push_back(reader.read_u16());
			}
			return true;
		});
	}

	message profession_skills::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(professions.size(), max_profession_skills);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(professions[i].profession_id);
			writer.write_u16(professions[i].skill);
			writer.write_u32(professions[i].progress);
			writer.write_u32(professions[i].step_cost);
		}
		return writer.take();
	}

	std::optional<profession_skills> profession_skills::deserialize(const message& received)
	{
		return read_exact_message<profession_skills>(received, [](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			if (count > max_profession_skills)
			{
				return false;
			}
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				profession_skill_entry entry;
				entry.profession_id = reader.read_u16();
				entry.skill = reader.read_u16();
				entry.progress = reader.read_u32();
				entry.step_cost = reader.read_u32();
				value.professions.push_back(entry);
			}
			return true;
		});
	}

	message profession_learn_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u16(profession_id);
		return writer.take();
	}

	std::optional<profession_learn_request> profession_learn_request::deserialize(const message& received)
	{
		return read_exact_message<profession_learn_request>(received, [](payload_reader& reader, auto& value)
		{
			value.npc_ucid = reader.read_u32();
			value.profession_id = reader.read_u16();
			return true;
		});
	}

	message profession_unlearn_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(profession_id);
		return writer.take();
	}

	std::optional<profession_unlearn_request> profession_unlearn_request::deserialize(const message& received)
	{
		return read_exact_message<profession_unlearn_request>(received, [](payload_reader& reader, auto& value)
		{
			value.profession_id = reader.read_u16();
			return true;
		});
	}

	namespace
	{
		// The shared {u8 result, u16 profession_id} body of the learn and unlearn results.
		void write_profession_outcome(payload_writer& writer, profession_outcome result, std::uint16_t profession_id)
		{
			writer.write_u8(static_cast<std::uint8_t>(result));
			writer.write_u16(profession_id);
		}

		template <typename result_type>
		[[nodiscard]] std::optional<result_type> read_profession_outcome(const message& received)
		{
			return read_exact_message<result_type>(received, [](payload_reader& reader, auto& value)
			{
				// the result passes unchecked: a client older than a new result falls back on it rather than hearing nothing
				value.result = static_cast<profession_outcome>(reader.read_u8());
				value.profession_id = reader.read_u16();
				return true;
			});
		}
	} // namespace

	message profession_learn_result::serialize() const
	{
		payload_writer writer(id);
		write_profession_outcome(writer, result, profession_id);
		return writer.take();
	}

	std::optional<profession_learn_result> profession_learn_result::deserialize(const message& received)
	{
		return read_profession_outcome<profession_learn_result>(received);
	}

	message profession_unlearn_result::serialize() const
	{
		payload_writer writer(id);
		write_profession_outcome(writer, result, profession_id);
		return writer.take();
	}

	std::optional<profession_unlearn_result> profession_unlearn_result::deserialize(const message& received)
	{
		return read_profession_outcome<profession_unlearn_result>(received);
	}

	message place_gameobject_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(item_row_id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		return writer.take();
	}

	std::optional<place_gameobject_request> place_gameobject_request::deserialize(const message& received)
	{
		return read_exact_message<place_gameobject_request>(received, [](payload_reader& reader, auto& value)
		{
			value.item_row_id = reader.read_u64();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			return true;
		});
	}

	message placed_object_lifetimes::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(entries.size(), max_placed_object_lifetimes);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u32(entries[i].object_id);
			writer.write_u32(entries[i].remaining_ms);
			writer.write_u8(entries[i].flags);
		}
		return writer.take();
	}

	std::optional<placed_object_lifetimes> placed_object_lifetimes::deserialize(const message& received)
	{
		return read_exact_message<placed_object_lifetimes>(received, [](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				placed_object_lifetime_entry entry;
				entry.object_id = reader.read_u32();
				entry.remaining_ms = reader.read_u32();
				entry.flags = reader.read_u8();
				value.entries.push_back(entry);
			}
			return true;
		});
	}

	message gm_teleport_visual::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(mover_id);
		writer.write_u16(from_x);
		writer.write_u16(from_y);
		writer.write_u16(to_x);
		writer.write_u16(to_y);
		writer.write_u8(direction);
		return writer.take();
	}

	std::optional<gm_teleport_visual> gm_teleport_visual::deserialize(const message& received)
	{
		return read_exact_message<gm_teleport_visual>(received, [](payload_reader& reader, auto& value)
		{
			value.mover_id = reader.read_u32();
			value.from_x = reader.read_u16();
			value.from_y = reader.read_u16();
			value.to_x = reader.read_u16();
			value.to_y = reader.read_u16();
			value.direction = reader.read_u8();
			return true;
		});
	}

#ifdef DEF_CLAUDE_TESTING
	message agent_flags::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(flags);
		return writer.take();
	}

	std::optional<agent_flags> agent_flags::deserialize(const message& received)
	{
		return read_exact_message<agent_flags>(received, [](payload_reader& reader, auto& value)
		{
			value.flags = reader.read_u8();
			return true;
		});
	}

	message debug_teleport_query::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<debug_teleport_query> debug_teleport_query::deserialize(const message& received)
	{
		return read_exact_message<debug_teleport_query>(received, [](payload_reader&, auto&) { return true; });
	}

	message debug_teleport_table::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(map_id);
		const std::size_t row_count = std::min(rows.size(), max_debug_teleport_rows);
		writer.write_u16(static_cast<std::uint16_t>(row_count));
		for (std::size_t at = 0; at < row_count; ++at)
		{
			writer.write_u16(static_cast<std::uint16_t>(rows[at].x));
			writer.write_u16(static_cast<std::uint16_t>(rows[at].y));
			writer.write_u32(rows[at].dest_map_id);
			writer.write_u16(static_cast<std::uint16_t>(rows[at].dest_x));
			writer.write_u16(static_cast<std::uint16_t>(rows[at].dest_y));
		}
		const std::size_t map_count = std::min(maps.size(), max_debug_teleport_maps);
		writer.write_u16(static_cast<std::uint16_t>(map_count));
		for (std::size_t at = 0; at < map_count; ++at)
		{
			writer.write_u32(maps[at].map_id);
			writer.write_string(std::string_view(maps[at].name).substr(0, map_name_size));
			writer.write_u16(maps[at].width);
			writer.write_u16(maps[at].height);
		}
		return writer.take();
	}

	std::optional<debug_teleport_table> debug_teleport_table::deserialize(const message& received)
	{
		return read_exact_message<debug_teleport_table>(received, [](payload_reader& reader, auto& value)
		{
			value.map_id = reader.read_u32();
			const std::size_t row_count = reader.read_u16();
			if (row_count > max_debug_teleport_rows)
			{
				return false; // refused, never clamped
			}
			value.rows.reserve(row_count);
			for (std::size_t at = 0; at < row_count && reader.is_valid(); ++at)
			{
				debug_teleport_row row;
				row.x = static_cast<std::int16_t>(reader.read_u16());
				row.y = static_cast<std::int16_t>(reader.read_u16());
				row.dest_map_id = reader.read_u32();
				row.dest_x = static_cast<std::int16_t>(reader.read_u16());
				row.dest_y = static_cast<std::int16_t>(reader.read_u16());
				value.rows.push_back(row);
			}
			const std::size_t map_count = reader.read_u16();
			if (map_count > max_debug_teleport_maps)
			{
				return false;
			}
			value.maps.reserve(map_count);
			for (std::size_t at = 0; at < map_count && reader.is_valid(); ++at)
			{
				debug_map_entry entry;
				entry.map_id = reader.read_u32();
				entry.name = reader.read_string();
				entry.width = reader.read_u16();
				entry.height = reader.read_u16();
				if (entry.name.size() > map_name_size)
				{
					return false;
				}
				value.maps.push_back(std::move(entry));
			}
			return true;
		});
	}
#endif

	message gm_teleport_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(tile_x);
		writer.write_u16(tile_y);
		return writer.take();
	}

	std::optional<gm_teleport_request> gm_teleport_request::deserialize(const message& received)
	{
		return read_exact_message<gm_teleport_request>(received, [](payload_reader& reader, auto& value)
		{
			value.tile_x = reader.read_u16();
			value.tile_y = reader.read_u16();
			return true;
		});
	}

	message despawn_placed_object_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		return writer.take();
	}

	std::optional<despawn_placed_object_request> despawn_placed_object_request::deserialize(const message& received)
	{
		return read_exact_message<despawn_placed_object_request>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			return true;
		});
	}

	message cook_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u32(recipe_id);
		writer.write_u16(count);
		return writer.take();
	}

	std::optional<cook_request> cook_request::deserialize(const message& received)
	{
		return read_exact_message<cook_request>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.recipe_id = reader.read_u32();
			value.count = reader.read_u16();
			return value.count >= 1 && value.count <= cook_count_max;
		});
	}

	message cook_cancel_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		return writer.take();
	}

	std::optional<cook_cancel_request> cook_cancel_request::deserialize(const message& received)
	{
		return read_exact_message<cook_cancel_request>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			return true;
		});
	}

	message cook_progress::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(state));
		writer.write_u32(recipe_id);
		writer.write_u16(remaining);
		writer.write_u16(cook_ms);
		return writer.take();
	}

	std::optional<cook_progress> cook_progress::deserialize(const message& received)
	{
		return read_exact_message<cook_progress>(received, [](payload_reader& reader, auto& value)
		{
			value.state = static_cast<cook_state>(reader.read_u8());
			value.recipe_id = reader.read_u32();
			value.remaining = reader.read_u16();
			value.cook_ms = reader.read_u16();
			return true;
		});
	}

	message fishing_cast_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(rod_row_id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		return writer.take();
	}

	std::optional<fishing_cast_request> fishing_cast_request::deserialize(const message& received)
	{
		return read_exact_message<fishing_cast_request>(received, [](payload_reader& reader, auto& value)
		{
			value.rod_row_id = reader.read_u64();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			return true;
		});
	}

	message fishing_strike_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(event_seq);
		return writer.take();
	}

	std::optional<fishing_strike_request> fishing_strike_request::deserialize(const message& received)
	{
		return read_exact_message<fishing_strike_request>(received, [](payload_reader& reader, auto& value)
		{
			value.event_seq = reader.read_u16();
			return true;
		});
	}

	message fishing_cancel_request::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<fishing_cancel_request> fishing_cancel_request::deserialize(const message& received)
	{
		return read_exact_message<fishing_cancel_request>(received, [](payload_reader&, auto&) { return true; });
	}

	message fishing_state::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(state));
		writer.write_u8(static_cast<std::uint8_t>(reason));
		writer.write_u16(event_seq);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u16(window_ms);
		writer.write_u32(item_id);
		return writer.take();
	}

	std::optional<fishing_state> fishing_state::deserialize(const message& received)
	{
		return read_exact_message<fishing_state>(received, [](payload_reader& reader, auto& value)
		{
			value.state = static_cast<fishing_line_state>(reader.read_u8());
			value.reason = static_cast<fishing_end_reason>(reader.read_u8());
			value.event_seq = reader.read_u16();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			value.window_ms = reader.read_u16();
			value.item_id = reader.read_u32();
			return true;
		});
	}

	message fishing_bobbers::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(entries.size(), max_fishing_bobbers);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u32(entries[i].owner_id);
			writer.write_u16(static_cast<std::uint16_t>(entries[i].x));
			writer.write_u16(static_cast<std::uint16_t>(entries[i].y));
			writer.write_u8(static_cast<std::uint8_t>(entries[i].state));
		}
		return writer.take();
	}

	std::optional<fishing_bobbers> fishing_bobbers::deserialize(const message& received)
	{
		return read_exact_message<fishing_bobbers>(received, [](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				fishing_bobber_entry entry;
				entry.owner_id = reader.read_u32();
				entry.x = static_cast<std::int16_t>(reader.read_u16());
				entry.y = static_cast<std::int16_t>(reader.read_u16());
				entry.state = static_cast<fishing_bobber_state>(reader.read_u8());
				value.entries.push_back(entry);
			}
			return true;
		});
	}

	message herb_gather_cancel_request::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<herb_gather_cancel_request> herb_gather_cancel_request::deserialize(const message& received)
	{
		return read_exact_message<herb_gather_cancel_request>(received, [](payload_reader&, auto&) { return true; });
	}

	message herb_gather_state::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(state));
		writer.write_u8(static_cast<std::uint8_t>(reason));
		writer.write_u32(object_id);
		writer.write_u32(item_id);
		writer.write_u16(qty);
		writer.write_u16(gather_ms);
		return writer.take();
	}

	std::optional<herb_gather_state> herb_gather_state::deserialize(const message& received)
	{
		return read_exact_message<herb_gather_state>(received, [](payload_reader& reader, auto& value)
		{
			value.state = static_cast<herb_gather_phase>(reader.read_u8());
			value.reason = static_cast<herb_gather_end_reason>(reader.read_u8());
			value.object_id = reader.read_u32();
			value.item_id = reader.read_u32();
			value.qty = reader.read_u16();
			value.gather_ms = reader.read_u16();
			return true;
		});
	}

	message herb_gather_motions::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(entries.size(), max_herb_gather_motions);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u32(entries[i].entity_id);
			writer.write_u8(static_cast<std::uint8_t>(entries[i].phase));
			writer.write_u8(entries[i].direction);
		}
		return writer.take();
	}

	std::optional<herb_gather_motions> herb_gather_motions::deserialize(const message& received)
	{
		return read_exact_message<herb_gather_motions>(received, [](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u8();
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				herb_gather_motion_entry entry;
				entry.entity_id = reader.read_u32();
				entry.phase = static_cast<herb_motion_phase>(reader.read_u8());
				entry.direction = reader.read_u8();
				value.entries.push_back(entry);
			}
			return true;
		});
	}

	message alchemy_open::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(bowl_row_id);
		return writer.take();
	}

	std::optional<alchemy_open> alchemy_open::deserialize(const message& received)
	{
		return read_exact_message<alchemy_open>(received, [](payload_reader& reader, auto& value)
		{
			value.bowl_row_id = reader.read_u64();
			return true;
		});
	}

	namespace
	{
		constexpr std::size_t known_recipes_count_max = 0xff;    // known_count and unknown_count are u8
		constexpr std::size_t known_recipes_reagent_max = 0xffff; // reagent_count is a u16

		// True when the same item_id appears twice in the (at most brew_slot_count_max) list.
		template <typename list_type, typename id_of>
		[[nodiscard]] bool has_repeated_item(const list_type& list, id_of&& id_of_entry)
		{
			for (std::size_t i = 0; i < list.size(); ++i)
			{
				for (std::size_t j = i + 1; j < list.size(); ++j)
				{
					if (id_of_entry(list[i]) == id_of_entry(list[j]))
					{
						return true;
					}
				}
			}
			return false;
		}
	} // namespace

	message known_recipes::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(profession_id);
		writer.write_u8(static_cast<std::uint8_t>(learned_how));
		writer.write_u32(learned_recipe_id);
		// An entry with no inputs would make the receiver refuse the whole book, so it is skipped; so is any entry past
		// the u8 count. Both are loud: the book is then incomplete.
		std::vector<const known_recipe_entry*> sendable;
		for (const known_recipe_entry& entry : known)
		{
			if (entry.inputs.empty())
			{
				log::error("known_recipes: recipe {} has no inputs and is left out of the snapshot", entry.recipe_id);
			}
			else if (sendable.size() >= known_recipes_count_max)
			{
				log::error("known_recipes: more than {} known recipes; recipe {} is left out of the snapshot",
				           known_recipes_count_max, entry.recipe_id);
			}
			else
			{
				sendable.push_back(&entry);
			}
		}
		writer.write_u8(static_cast<std::uint8_t>(sendable.size()));
		for (const known_recipe_entry* sent : sendable)
		{
			const known_recipe_entry& entry = *sent;
			const std::size_t input_count = std::min(entry.inputs.size(), brew_slot_count_max);
			writer.write_u32(entry.recipe_id);
			writer.write_u16(entry.required_skill);
			writer.write_u16(entry.brew_ms);
			writer.write_u8(static_cast<std::uint8_t>(input_count));
			for (std::size_t input = 0; input < input_count; ++input)
			{
				writer.write_u32(entry.inputs[input].item_id);
				writer.write_u16(entry.inputs[input].qty);
			}
			writer.write_u32(entry.output.item_id);
			writer.write_u16(entry.output.qty);
		}
		const std::size_t unknown_count = std::min(unknown_required_skills.size(), known_recipes_count_max);
		writer.write_u8(static_cast<std::uint8_t>(unknown_count));
		for (std::size_t i = 0; i < unknown_count; ++i)
		{
			writer.write_u16(unknown_required_skills[i]);
		}
		const std::size_t reagent_count = std::min(reagent_item_ids.size(), known_recipes_reagent_max);
		writer.write_u16(static_cast<std::uint16_t>(reagent_count));
		for (std::size_t i = 0; i < reagent_count; ++i)
		{
			writer.write_u32(reagent_item_ids[i]);
		}
		return writer.take();
	}

	std::optional<known_recipes> known_recipes::deserialize(const message& received)
	{
		return read_exact_message<known_recipes>(received, [](payload_reader& reader, auto& value)
		{
			value.profession_id = reader.read_u16();
			value.learned_how = static_cast<recipe_learned_how>(reader.read_u8());
			value.learned_recipe_id = reader.read_u32();
			const std::size_t known_count = reader.read_u8();
			for (std::size_t i = 0; i < known_count && reader.is_valid(); ++i)
			{
				known_recipe_entry entry;
				entry.recipe_id = reader.read_u32();
				entry.required_skill = reader.read_u16();
				entry.brew_ms = reader.read_u16();
				const std::size_t input_count = reader.read_u8();
				if (input_count == 0 || input_count > brew_slot_count_max)
				{
					return false;
				}
				for (std::size_t input = 0; input < input_count && reader.is_valid(); ++input)
				{
					recipe_item_cache_row line;
					line.item_id = reader.read_u32();
					line.qty = reader.read_u16();
					entry.inputs.push_back(line);
				}
				entry.output.item_id = reader.read_u32();
				entry.output.qty = reader.read_u16();
				value.known.push_back(std::move(entry));
			}
			const std::size_t unknown_count = reader.read_u8();
			for (std::size_t i = 0; i < unknown_count && reader.is_valid(); ++i)
			{
				value.unknown_required_skills.push_back(reader.read_u16());
			}
			const std::size_t reagent_count = reader.read_u16();
			for (std::size_t i = 0; i < reagent_count && reader.is_valid(); ++i)
			{
				value.reagent_item_ids.push_back(reader.read_u32());
			}
			return true;
		});
	}

	message brew_probe_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(seq);
		writer.write_u64(bowl_row_id);
		const std::size_t count = std::min(item_ids.size(), brew_slot_count_max);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u32(item_ids[i]);
		}
		return writer.take();
	}

	std::optional<brew_probe_request> brew_probe_request::deserialize(const message& received)
	{
		return read_exact_message<brew_probe_request>(received, [](payload_reader& reader, auto& value)
		{
			value.seq = reader.read_u8();
			value.bowl_row_id = reader.read_u64();
			const std::size_t count = reader.read_u8();
			if (count > brew_slot_count_max)
			{
				return false;
			}
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				value.item_ids.push_back(reader.read_u32());
			}
			return !has_repeated_item(value.item_ids, [](std::uint32_t item_id) { return item_id; });
		});
	}

	message brew_probe_result::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(seq);
		writer.write_u8(static_cast<std::uint8_t>(answer));
		writer.write_u32(recipe_id);
		return writer.take();
	}

	std::optional<brew_probe_result> brew_probe_result::deserialize(const message& received)
	{
		return read_exact_message<brew_probe_result>(received, [](payload_reader& reader, auto& value)
		{
			value.seq = reader.read_u8();
			value.answer = static_cast<brew_probe_answer>(reader.read_u8());
			value.recipe_id = reader.read_u32();
			return true;
		});
	}

	message brew_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(bowl_row_id);
		writer.write_u16(count);
		const std::size_t slot_count = std::min(slots.size(), brew_slot_count_max);
		writer.write_u8(static_cast<std::uint8_t>(slot_count));
		for (std::size_t i = 0; i < slot_count; ++i)
		{
			writer.write_u32(slots[i].item_id);
			writer.write_u16(slots[i].qty);
		}
		return writer.take();
	}

	std::optional<brew_request> brew_request::deserialize(const message& received)
	{
		return read_exact_message<brew_request>(received, [](payload_reader& reader, auto& value)
		{
			value.bowl_row_id = reader.read_u64();
			const std::uint16_t batch_count = reader.read_u16();
			value.count = batch_count;
			const std::size_t slot_count = reader.read_u8();
			if (batch_count < 1 || batch_count > cook_count_max || slot_count < 1 || slot_count > brew_slot_count_max)
			{
				return false;
			}
			for (std::size_t i = 0; i < slot_count && reader.is_valid(); ++i)
			{
				brew_slot slot;
				slot.item_id = reader.read_u32();
				slot.qty = reader.read_u16();
				if (slot.qty < 1 || slot.qty > brew_slot_qty_max)
				{
					return false;
				}
				value.slots.push_back(slot);
			}
			return !has_repeated_item(value.slots, [](const brew_slot& slot) { return slot.item_id; });
		});
	}

	message brew_cancel_request::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<brew_cancel_request> brew_cancel_request::deserialize(const message& received)
	{
		return read_exact_message<brew_cancel_request>(received, [](payload_reader&, auto&) { return true; });
	}

	message brew_progress::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(state));
		writer.write_u8(static_cast<std::uint8_t>(reason));
		writer.write_u32(recipe_id);
		writer.write_u32(output_item_id);
		writer.write_u16(output_qty);
		writer.write_u16(remaining);
		writer.write_u16(brew_ms);
		return writer.take();
	}

	std::optional<brew_progress> brew_progress::deserialize(const message& received)
	{
		return read_exact_message<brew_progress>(received, [](payload_reader& reader, auto& value)
		{
			value.state = static_cast<brew_state>(reader.read_u8());
			value.reason = static_cast<brew_end_reason>(reader.read_u8());
			value.recipe_id = reader.read_u32();
			value.output_item_id = reader.read_u32();
			value.output_qty = reader.read_u16();
			value.remaining = reader.read_u16();
			value.brew_ms = reader.read_u16();
			return true;
		});
	}

	message special_ability_request::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<special_ability_request> special_ability_request::deserialize(const message& received)
	{
		return read_exact_message<special_ability_request>(received, [](payload_reader&, auto&) { return true; });
	}

	message special_ability_state::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(phase));
		writer.write_u8(static_cast<std::uint8_t>(cause));
		writer.write_u16(effect_id);
		writer.write_u16(item_id);
		writer.write_u32(remaining_ms);
		return writer.take();
	}

	std::optional<special_ability_state> special_ability_state::deserialize(const message& received)
	{
		return read_exact_message<special_ability_state>(received, [](payload_reader& reader, auto& value)
		{
			value.phase = static_cast<special_ability_phase>(reader.read_u8());
			value.cause = static_cast<special_ability_cause>(reader.read_u8());
			value.effect_id = reader.read_u16();
			value.item_id = reader.read_u16();
			value.remaining_ms = reader.read_u32();
			return true;
		});
	}

	//----------------------------------------------------------------------------
	// warehouse (HB-0896)
	//----------------------------------------------------------------------------

	namespace
	{
		// A tab state as warehouse_tab_state lays it out; the caller checked fits(), so every entry is written.
		void write_warehouse_tab_state(payload_writer& writer, const warehouse_tab_state& state)
		{
			writer.write_u8(static_cast<std::uint8_t>(state.tab));
			writer.write_u8(state.bought_stage);
			writer.write_u8(static_cast<std::uint8_t>(state.stages.size()));
			for (const warehouse_stage_entry& stage : state.stages)
			{
				writer.write_u16(stage.slots);
				writer.write_u32(stage.cost_item_id);
				writer.write_u32(stage.cost_quantity);
			}
			writer.write_u16(static_cast<std::uint16_t>(state.rows.size()));
			for (const inventory_item& row : state.rows)
			{
				write_inventory_item(writer, row);
			}
		}

		// False for an unknown tab or a list past its bound: refused, never clamped.
		[[nodiscard]] bool read_warehouse_tab_state(payload_reader& reader, warehouse_tab_state& state)
		{
			const std::uint8_t tab = reader.read_u8();
			if (!is_warehouse_tab(tab))
			{
				return false;
			}
			state.tab = static_cast<warehouse_tab>(tab);
			state.bought_stage = reader.read_u8();
			const std::size_t stage_count = reader.read_u8();
			if (stage_count > warehouse_stages_max + 1)
			{
				return false;
			}
			state.stages.reserve(stage_count);
			for (std::size_t i = 0; i < stage_count && reader.is_valid(); ++i)
			{
				warehouse_stage_entry stage;
				stage.slots = reader.read_u16();
				stage.cost_item_id = reader.read_u32();
				stage.cost_quantity = reader.read_u32();
				state.stages.push_back(stage);
			}
			const std::size_t row_count = reader.read_u16();
			if (row_count > warehouse_rows_max)
			{
				return false;
			}
			state.rows.reserve(row_count);
			for (std::size_t i = 0; i < row_count && reader.is_valid(); ++i)
			{
				inventory_item row;
				read_inventory_item(reader, row);
				state.rows.push_back(row);
			}
			return true;
		}

		// The u64 row_id, u32 quantity, u8 tab body store and take share.
		template <typename request_type>
		[[nodiscard]] bool read_warehouse_move(payload_reader& reader, request_type& request)
		{
			request.row_id = reader.read_u64();
			request.quantity = reader.read_u32();
			const std::uint8_t tab = reader.read_u8();
			request.tab = static_cast<warehouse_tab>(tab);
			return is_warehouse_tab(tab);
		}
	} // namespace

	message warehouse_open_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(offering_id);
		return writer.take();
	}

	std::optional<warehouse_open_request> warehouse_open_request::deserialize(const message& received)
	{
		return read_exact_message<warehouse_open_request>(received, [](payload_reader& reader, auto& value)
		{
			value.offering_id = reader.read_u32();
			return true;
		});
	}

	message warehouse_open::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(offering_id);
		write_warehouse_tab_state(writer, character);
		write_warehouse_tab_state(writer, shared);
		return writer.take();
	}

	std::optional<warehouse_open> warehouse_open::deserialize(const message& received)
	{
		return read_exact_message<warehouse_open>(received, [](payload_reader& reader, auto& value)
		{
			value.offering_id = reader.read_u32();
			return read_warehouse_tab_state(reader, value.character) && read_warehouse_tab_state(reader, value.shared);
		});
	}

	message warehouse_store_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(row_id);
		writer.write_u32(quantity);
		writer.write_u8(static_cast<std::uint8_t>(tab));
		return writer.take();
	}

	std::optional<warehouse_store_request> warehouse_store_request::deserialize(const message& received)
	{
		return read_exact_message<warehouse_store_request>(
			received, [](payload_reader& reader, auto& value) { return read_warehouse_move(reader, value); });
	}

	message warehouse_take_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(row_id);
		writer.write_u32(quantity);
		writer.write_u8(static_cast<std::uint8_t>(tab));
		return writer.take();
	}

	std::optional<warehouse_take_request> warehouse_take_request::deserialize(const message& received)
	{
		return read_exact_message<warehouse_take_request>(
			received, [](payload_reader& reader, auto& value) { return read_warehouse_move(reader, value); });
	}

	message warehouse_expand_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(tab));
		writer.write_u8(next_stage);
		return writer.take();
	}

	std::optional<warehouse_expand_request> warehouse_expand_request::deserialize(const message& received)
	{
		return read_exact_message<warehouse_expand_request>(received, [](payload_reader& reader, auto& value)
		{
			const std::uint8_t tab = reader.read_u8();
			value.tab = static_cast<warehouse_tab>(tab);
			value.next_stage = reader.read_u8();
			return is_warehouse_tab(tab);
		});
	}

	message warehouse_tab_update::serialize() const
	{
		payload_writer writer(id);
		write_warehouse_tab_state(writer, state);
		writer.write_u8(stage_bought);
		return writer.take();
	}

	std::optional<warehouse_tab_update> warehouse_tab_update::deserialize(const message& received)
	{
		return read_exact_message<warehouse_tab_update>(received, [](payload_reader& reader, auto& value)
		{
			if (!read_warehouse_tab_state(reader, value.state))
			{
				return false;
			}
			value.stage_bought = reader.read_u8();
			return true;
		});
	}

	message warehouse_closed::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<warehouse_closed> warehouse_closed::deserialize(const message& received)
	{
		return read_exact_message<warehouse_closed>(received, [](payload_reader&, auto&) { return true; });
	}

	message session_ended::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(reason));
		return writer.take();
	}

	std::optional<session_ended> session_ended::deserialize(const message& received)
	{
		return read_exact_message<session_ended>(received, [](payload_reader& reader, auto& value)
		{
			value.reason = static_cast<session_end_reason>(reader.read_u8());
			return true;
		});
	}

	message mail_unread::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(unread_count);
		return writer.take();
	}

	std::optional<mail_unread> mail_unread::deserialize(const message& received)
	{
		return read_exact_message<mail_unread>(received, [](payload_reader& reader, auto& value)
		{
			value.unread_count = reader.read_u16();
			return true;
		});
	}

	//----------------------------------------------------------------------------
	// chat commands (HB-0478)
	//----------------------------------------------------------------------------

	namespace
	{
		// u8 count, then per argument u8 length + bytes; each over-long argument is truncated to `max_size`.
		void write_short_strings(payload_writer& writer, const std::vector<std::string>& values, std::size_t max_count,
		                         std::size_t max_size)
		{
			const std::size_t count = std::min(values.size(), max_count);
			writer.write_u8(static_cast<std::uint8_t>(count));
			for (std::size_t at = 0; at < count; ++at)
			{
				const std::size_t size = std::min(values[at].size(), max_size);
				writer.write_u8(static_cast<std::uint8_t>(size));
				for (std::size_t byte = 0; byte < size; ++byte)
				{
					writer.write_u8(static_cast<std::uint8_t>(values[at][byte]));
				}
			}
		}

		// The reader half; false on a count over `max_count` (the reader's own validity covers a short payload).
		[[nodiscard]] bool read_short_strings(payload_reader& reader, std::vector<std::string>& values,
		                                      std::size_t max_count)
		{
			const std::size_t count = reader.read_u8();
			if (count > max_count)
			{
				return false;
			}
			for (std::size_t at = 0; at < count && reader.is_valid(); ++at)
			{
				const std::size_t size = reader.read_u8();
				if (size > reader.remaining())
				{
					return false;
				}
				std::string value(size, char{});
				for (std::size_t byte = 0; byte < size; ++byte)
				{
					value[byte] = static_cast<char>(reader.read_u8());
				}
				values.push_back(std::move(value));
			}
			return true;
		}
	} // namespace

	message chat_command_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(command_id);
		writer.write_u16(request_id);
		write_short_strings(writer, arguments, max_arguments, max_argument_size);
		return writer.take();
	}

	std::optional<chat_command_request> chat_command_request::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<chat_command_request> request =
			read_message<chat_command_request>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			value.command_id = reader.read_u16();
			value.request_id = reader.read_u16();
			well_formed = read_short_strings(reader, value.arguments, max_arguments) && reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return request;
	}

	message chat_command_result::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(command_id);
		writer.write_u16(request_id);
		writer.write_u16(static_cast<std::uint16_t>(code));
		write_short_strings(writer, arguments, max_arguments, max_argument_size);
		return writer.take();
	}

	std::optional<chat_command_result> chat_command_result::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<chat_command_result> result =
			read_message<chat_command_result>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			value.command_id = reader.read_u16();
			value.request_id = reader.read_u16();
			value.code = static_cast<chat_command_notice>(reader.read_u16());
			well_formed = read_short_strings(reader, value.arguments, max_arguments) && reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return result;
	}

	message chat_value_query::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(command_id);
		writer.write_u8(position);
		writer.write_u16(query_id);
		const std::size_t size = std::min(player_name.size(), character_name_size);
		writer.write_u8(static_cast<std::uint8_t>(size));
		for (std::size_t byte = 0; byte < size; ++byte)
		{
			writer.write_u8(static_cast<std::uint8_t>(player_name[byte]));
		}
		return writer.take();
	}

	std::optional<chat_value_query> chat_value_query::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<chat_value_query> query =
			read_message<chat_value_query>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			value.command_id = reader.read_u16();
			value.position = reader.read_u8();
			value.query_id = reader.read_u16();
			const std::size_t size = reader.read_u8();
			if (size == 0 || size > character_name_size || size > reader.remaining())
			{
				well_formed = false;
				return;
			}
			value.player_name.assign(size, char{});
			for (std::size_t byte = 0; byte < size; ++byte)
			{
				value.player_name[byte] = static_cast<char>(reader.read_u8());
			}
			well_formed = reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return query;
	}

	message chat_value_options::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(query_id);
		writer.write_u8(static_cast<std::uint8_t>(status));
		// never over the bound: the server builds one entry per distinct item held
		const std::size_t count = std::min(entries.size(), max_chat_value_entries);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t at = 0; at < count; ++at)
		{
			writer.write_u32(entries[at].item_id);
			writer.write_u32(entries[at].quantity);
			writer.write_u8(entries[at].flags);
			writer.write_u16(entries[at].affix_id); // appended (HB-0840)
		}
		return writer.take();
	}

	std::optional<chat_value_options> chat_value_options::deserialize(const message& received)
	{
		bool well_formed = true;
		std::optional<chat_value_options> options =
			read_message<chat_value_options>(received, [&well_formed](payload_reader& reader, auto& value)
		{
			value.query_id = reader.read_u16();
			value.status = static_cast<chat_value_status>(reader.read_u8());
			const std::size_t count = reader.read_u16();
			if (count > max_chat_value_entries)
			{
				well_formed = false; // refused, never clamped
				return;
			}
			value.entries.reserve(count);
			for (std::size_t at = 0; at < count && reader.is_valid(); ++at)
			{
				chat_value_entry entry;
				entry.item_id = reader.read_u32();
				entry.quantity = reader.read_u32();
				entry.flags = reader.read_u8();
				entry.affix_id = reader.read_u16();
				value.entries.push_back(entry);
			}
			well_formed = reader.remaining() == 0;
		});
		if (!well_formed)
		{
			return std::nullopt;
		}
		return options;
	}

	message debug_kill_request::serialize() const
	{
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<debug_kill_request> debug_kill_request::deserialize(const message& received)
	{
		return read_message<debug_kill_request>(received, [](payload_reader&, auto&) {});
	}

#ifdef DEF_CLAUDE_TESTING
	message debug_status_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(status_effect_id);
		writer.write_u32(duration_ms);
		writer.write_u32(target_object_id);
		return writer.take();
	}

	std::optional<debug_status_request> debug_status_request::deserialize(const message& received)
	{
		return read_message<debug_status_request>(received, [](payload_reader& reader, auto& request)
		{
			request.status_effect_id = reader.read_u16();
			request.duration_ms = reader.read_u32();
			request.target_object_id = reader.read_u32();
		});
	}
#endif // DEF_CLAUDE_TESTING

	//----------------------------------------------------------------------------
	// spells (.claude/design/plans/partial/spells.md 4.32)
	//----------------------------------------------------------------------------

	message spell_arm_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(spell_id);
		writer.write_u8(direction);
		return writer.take();
	}

	std::optional<spell_arm_request> spell_arm_request::deserialize(const message& received)
	{
		return read_message<spell_arm_request>(received, [](payload_reader& reader, auto& value)
		{
			value.spell_id = reader.read_u16();
			value.direction = reader.read_u8();
		});
	}

	message spell_release_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(spell_id);
		writer.write_u32(target_id);
		writer.write_u16(tile_x);
		writer.write_u16(tile_y);
		writer.write_u8(direction);
		writer.write_u8(attack_modes);
		return writer.take();
	}

	std::optional<spell_release_request> spell_release_request::deserialize(const message& received)
	{
		return read_message<spell_release_request>(received, [](payload_reader& reader, auto& value)
		{
			value.spell_id = reader.read_u16();
			value.target_id = reader.read_u32();
			value.tile_x = reader.read_u16();
			value.tile_y = reader.read_u16();
			value.direction = reader.read_u8();
			value.attack_modes = reader.read_u8();
		});
	}

	message spell_cancel_request::serialize() const
	{
		// no payload: the session identifies the caster, and the server cancels whatever that caster has armed
		payload_writer writer(id);
		return writer.take();
	}

	std::optional<spell_cancel_request> spell_cancel_request::deserialize(const message& received)
	{
		return read_message<spell_cancel_request>(received, [](payload_reader& reader, auto& value)
		{
			static_cast<void>(reader);
			static_cast<void>(value);
		});
	}

	message spell_cast_begin::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(caster_id);
		writer.write_u16(spell_id);
		writer.write_u32(target_id);
		writer.write_u16(tile_x);
		writer.write_u16(tile_y);
		writer.write_u8(direction);
		writer.write_u16(cast_ms);
		return writer.take();
	}

	std::optional<spell_cast_begin> spell_cast_begin::deserialize(const message& received)
	{
		return read_message<spell_cast_begin>(received, [](payload_reader& reader, auto& value)
		{
			value.caster_id = reader.read_u32();
			value.spell_id = reader.read_u16();
			value.target_id = reader.read_u32();
			value.tile_x = reader.read_u16();
			value.tile_y = reader.read_u16();
			value.direction = reader.read_u8();
			value.cast_ms = reader.read_u16();
		});
	}

	message spell_cast_cancelled::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(caster_id);
		return writer.take();
	}

	std::optional<spell_cast_cancelled> spell_cast_cancelled::deserialize(const message& received)
	{
		return read_message<spell_cast_cancelled>(received, [](payload_reader& reader, auto& value)
		{
			value.caster_id = reader.read_u32();
		});
	}

	message spell_cast_resolved::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(cast_id);
		writer.write_u32(caster_id);
		writer.write_u16(spell_id);
		writer.write_u16(origin_x);
		writer.write_u16(origin_y);
		writer.write_u8(direction);
		writer.write_u16(aim_x);
		writer.write_u16(aim_y);
		// the variable-length tail: a u16 count clamped to the same cap on both sides, then each beat in order
		const std::size_t count = std::min(beats.size(), max_spell_beats);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(beats[i].tile_x);
			writer.write_u16(beats[i].tile_y);
			writer.write_u16(beats[i].offset_ms);
			writer.write_u32(beats[i].target_id);
		}
		writer.write_u8(set_bonus); // appended (HB-0465)
		return writer.take();
	}

	std::optional<spell_cast_resolved> spell_cast_resolved::deserialize(const message& received)
	{
		return read_message<spell_cast_resolved>(received, [](payload_reader& reader, auto& value)
		{
			value.cast_id = reader.read_u32();
			value.caster_id = reader.read_u32();
			value.spell_id = reader.read_u16();
			value.origin_x = reader.read_u16();
			value.origin_y = reader.read_u16();
			value.direction = reader.read_u8();
			value.aim_x = reader.read_u16();
			value.aim_y = reader.read_u16();
			const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_spell_beats);
			value.beats.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				spell_beat beat;
				beat.tile_x = reader.read_u16();
				beat.tile_y = reader.read_u16();
				beat.offset_ms = reader.read_u16();
				beat.target_id = reader.read_u32();
				value.beats.push_back(beat);
			}
			value.set_bonus = reader.read_u8();
		});
	}

	message spell_hit::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(cast_id);
		writer.write_u32(caster_id);
		writer.write_u32(target_id);
		writer.write_u16(spell_id);
		writer.write_u8(element);
		writer.write_u8(result);
		writer.write_u8(killed);
		// AFTER `killed` AND BEFORE `amount`, so the four u8 flags stay one contiguous run and the i32 keeps
		// its natural place at the end of the payload (spell_outcomes.splash_damage_pct; user, 2026-09-07).
		writer.write_u8(splash);
		writer.write_i32(amount);
		return writer.take();
	}

	std::optional<spell_hit> spell_hit::deserialize(const message& received)
	{
		return read_message<spell_hit>(received, [](payload_reader& reader, auto& value)
		{
			value.cast_id = reader.read_u32();
			value.caster_id = reader.read_u32();
			value.target_id = reader.read_u32();
			value.spell_id = reader.read_u16();
			value.element = reader.read_u8();
			value.result = reader.read_u8();
			value.killed = reader.read_u8();
			value.splash = reader.read_u8();
			value.amount = reader.read_i32();
		});
	}

	//============================================================================
	// the Wizard Tower magic shop (.claude/design/plans/completed/magic-shop.md sect. 7)
	//============================================================================

	message spell_shop_open_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(offering_id);
		return writer.take();
	}

	std::optional<spell_shop_open_request> spell_shop_open_request::deserialize(const message& received)
	{
		return read_message<spell_shop_open_request>(received, read_npc_offering<spell_shop_open_request>);
	}

	message spell_shop_open::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u32(spell_shop_id);
		const std::size_t row_count = std::min(spells.size(), max_spell_shop_rows);
		writer.write_u16(static_cast<std::uint16_t>(row_count));
		for (std::size_t i = 0; i < row_count; ++i)
		{
			writer.write_u16(spells[i].spell_id);
			writer.write_i32(spells[i].price);
		}
		return writer.take();
	}

	std::optional<spell_shop_open> spell_shop_open::deserialize(const message& received)
	{
		return read_message<spell_shop_open>(received, [](payload_reader& reader, auto& open)
		{
			open.npc_ucid = reader.read_u32();
			open.spell_shop_id = reader.read_u32();
			const std::size_t row_count = std::min<std::size_t>(reader.read_u16(), max_spell_shop_rows);
			open.spells.reserve(row_count);
			for (std::size_t i = 0; i < row_count; ++i)
			{
				spell_shop_row row;
				row.spell_id = reader.read_u16();
				row.price = reader.read_i32();
				open.spells.push_back(row);
			}
		});
	}

	message spell_learn_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(npc_ucid);
		writer.write_u16(spell_id);
		return writer.take();
	}

	std::optional<spell_learn_request> spell_learn_request::deserialize(const message& received)
	{
		return read_message<spell_learn_request>(received, [](payload_reader& reader, auto& request)
		{
			request.npc_ucid = reader.read_u32();
			request.spell_id = reader.read_u16();
		});
	}

	message spell_learned::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(spell_id);
		writer.write_u8(result);
		return writer.take();
	}

	std::optional<spell_learned> spell_learned::deserialize(const message& received)
	{
		return read_message<spell_learned>(received, [](payload_reader& reader, auto& value)
		{
			value.spell_id = reader.read_u16();
			value.result = reader.read_u8();
		});
	}

	message spell_forgotten::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(spell_ids.size(), max_spells_forgotten);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(spell_ids[i]);
		}
		return writer.take();
	}

	std::optional<spell_forgotten> spell_forgotten::deserialize(const message& received)
	{
		return read_exact_message<spell_forgotten>(received, [](payload_reader& reader, auto& value)
		{
			const std::size_t count = reader.read_u16();
			if (count == 0 || count > max_spells_forgotten)
			{
				return false;
			}
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				value.spell_ids.push_back(reader.read_u16());
			}
			return true;
		});
	}

	message jail_status::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(remaining_seconds);
		writer.write_u8(phase);
		return writer.take();
	}

	std::optional<jail_status> jail_status::deserialize(const message& received)
	{
		return read_exact_message<jail_status>(received, [](payload_reader& reader, auto& value)
		{
			value.remaining_seconds = reader.read_u32();
			value.phase = reader.read_u8();
			return true;
		});
	}

	message combat_stats::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(hit_ratio);
		writer.write_u16(dodge);
		for (const std::uint16_t cut : defense)
		{
			writer.write_u16(cut);
		}
		writer.write_u8(physical_absorb_pct);
		writer.write_u8(block_chance_pct);
		writer.write_u16(critical_flat);
		writer.write_u16(critical_damage_pct);
		writer.write_u16(defense_average);
		writer.write_u8(defense_roll_min_pct);
		writer.write_u8(defense_flat_cap_pct);
		return writer.take();
	}

	std::optional<combat_stats> combat_stats::deserialize(const message& received)
	{
		return read_exact_message<combat_stats>(received, [](payload_reader& reader, auto& value)
		{
			value.hit_ratio = reader.read_u16();
			value.dodge = reader.read_u16();
			for (std::uint16_t& cut : value.defense)
			{
				cut = reader.read_u16();
			}
			value.physical_absorb_pct = reader.read_u8();
			value.block_chance_pct = reader.read_u8();
			value.critical_flat = reader.read_u16();
			value.critical_damage_pct = reader.read_u16();
			value.defense_average = reader.read_u16();
			value.defense_roll_min_pct = reader.read_u8();
			value.defense_flat_cap_pct = reader.read_u8();
			return true;
		});
	}

	//----------------------------------------------------------------------------
	// player statistics (HB-0794)
	//----------------------------------------------------------------------------

	namespace
	{
		// The block layout both directions share; counts past the caps are the caller's to refuse (serialize trims none).
		void write_statistics_block(payload_writer& writer, const statistics_block& block)
		{
			writer.write_u8(static_cast<std::uint8_t>(block.stats.size()));
			for (const statistics_stat_entry& stat : block.stats)
			{
				writer.write_u8(stat.id);
				writer.write_u64(stat.value);
			}
			writer.write_u8(static_cast<std::uint8_t>(block.tables.size()));
			for (const statistics_table_entry& table : block.tables)
			{
				writer.write_u8(table.table_id);
				writer.write_u16(static_cast<std::uint16_t>(table.rows.size()));
				for (const statistics_row& row : table.rows)
				{
					writer.write_u32(row.key);
					writer.write_u64(row.value);
				}
			}
		}

		[[nodiscard]] bool read_statistics_block(payload_reader& reader, statistics_block& block)
		{
			const std::size_t stat_count = reader.read_u8();
			if (stat_count > max_statistics_stats_per_block)
			{
				return false;
			}
			for (std::size_t i = 0; i < stat_count && reader.is_valid(); ++i)
			{
				statistics_stat_entry& stat = block.stats.emplace_back();
				stat.id = reader.read_u8();
				stat.value = reader.read_u64();
			}
			const std::size_t table_count = reader.read_u8();
			if (table_count > max_statistics_tables_per_block)
			{
				return false;
			}
			for (std::size_t i = 0; i < table_count && reader.is_valid(); ++i)
			{
				statistics_table_entry& table = block.tables.emplace_back();
				table.table_id = reader.read_u8();
				const std::size_t row_count = reader.read_u16();
				if (row_count > max_statistics_rows_per_table)
				{
					return false;
				}
				for (std::size_t row = 0; row < row_count && reader.is_valid(); ++row)
				{
					statistics_row& entry = table.rows.emplace_back();
					entry.key = reader.read_u32();
					entry.value = reader.read_u64();
				}
			}
			return reader.is_valid();
		}
	} // namespace

	message statistics_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(subscribe);
		return writer.take();
	}

	std::optional<statistics_request> statistics_request::deserialize(const message& received)
	{
		return read_exact_message<statistics_request>(received, [](payload_reader& reader, auto& value)
		{
			value.subscribe = reader.read_u8();
			return true;
		});
	}

	message statistics_snapshot::serialize() const
	{
		payload_writer writer(id);
		write_statistics_block(writer, session);
		write_statistics_block(writer, lifetime);
		return writer.take();
	}

	std::optional<statistics_snapshot> statistics_snapshot::deserialize(const message& received)
	{
		return read_exact_message<statistics_snapshot>(received, [](payload_reader& reader, auto& value)
		{
			return read_statistics_block(reader, value.session) && read_statistics_block(reader, value.lifetime);
		});
	}

	message holiday_changed::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(holiday);
		return writer.take();
	}

	std::optional<holiday_changed> holiday_changed::deserialize(const message& received)
	{
		return read_exact_message<holiday_changed>(received, [](payload_reader& reader, auto& value)
		{
			value.holiday = reader.read_u8();
			return true;
		});
	}

	// ONE ENTRY IS 6 BYTES: u8 mastery_id, u8 mastery, u32 progress (HB-0489).
	message character_masteries::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(masteries.size(), max_character_masteries);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u8(masteries[i].mastery_id);
			writer.write_u8(masteries[i].mastery);
			writer.write_u32(masteries[i].progress);
		}
		return writer.take();
	}

	std::optional<character_masteries> character_masteries::deserialize(const message& received)
	{
		payload_reader reader(received.payload);
		if (static_cast<message_id>(reader.read_u16()) != id)
		{
			return std::nullopt;
		}
		const std::size_t count = reader.read_u8();
		if (count > max_character_masteries)
		{
			return std::nullopt;
		}
		character_masteries value;
		value.masteries.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			character_mastery_entry entry;
			entry.mastery_id = reader.read_u8();
			entry.mastery = reader.read_u8();
			entry.progress = reader.read_u32();
			if (entry.mastery > mastery_max)
			{
				return std::nullopt;
			}
			value.masteries.push_back(entry);
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return std::nullopt; // short, or trailing bytes past the last entry
		}
		return value;
	}

	// ONE ENTRY IS 19 BYTES: u16 status_effect_id, u64 remaining_ms, u8 stacks, i32 magnitude, u32 tick_ms (the
	// last two appended by spells.md 4.78); reader order matches writer order.
	message entity_status_effects::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		const std::size_t count = std::min(statuses.size(), max_active_statuses);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(statuses[i].status_effect_id);
			writer.write_u64(statuses[i].remaining_ms);
			writer.write_u8(statuses[i].stacks);
			writer.write_i32(statuses[i].magnitude);
			writer.write_u32(statuses[i].tick_ms);
		}
		return writer.take();
	}

	std::optional<entity_status_effects> entity_status_effects::deserialize(const message& received)
	{
		return read_message<entity_status_effects>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_active_statuses);
			value.statuses.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				active_status_entry entry;
				entry.status_effect_id = reader.read_u16();
				entry.remaining_ms = reader.read_u64();
				entry.stacks = reader.read_u8();
				entry.magnitude = reader.read_i32();
				entry.tick_ms = reader.read_u32();
				value.statuses.push_back(entry);
			}
		});
	}

	// PERSISTENT GROUND FIELDS (.claude/design/plans/completed/ground_fields.md 8): the byte order is the frozen contract,
	// reader order matching writer order; 26 bytes appeared, 5 vanished.
	message ground_field_appeared::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(field_cell_id);
		writer.write_u32(field_id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u16(spell_id);
		writer.write_u32(age_ms);
		writer.write_u32(remaining_ms);
		writer.write_u32(caster_id);
		return writer.take();
	}

	std::optional<ground_field_appeared> ground_field_appeared::deserialize(const message& received)
	{
		return read_message<ground_field_appeared>(received, [](payload_reader& reader, auto& value)
		{
			value.field_cell_id = reader.read_u32();
			value.field_id = reader.read_u32();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			value.spell_id = reader.read_u16();
			value.age_ms = reader.read_u32();
			value.remaining_ms = reader.read_u32();
			value.caster_id = reader.read_u32();
		});
	}

	message ground_field_vanished::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(field_cell_id);
		writer.write_u8(reason);
		return writer.take();
	}

	std::optional<ground_field_vanished> ground_field_vanished::deserialize(const message& received)
	{
		return read_message<ground_field_vanished>(received, [](payload_reader& reader, auto& value)
		{
			value.field_cell_id = reader.read_u32();
			value.reason = reader.read_u8();
		});
	}

	//----------------------------------------------------------------------------
	// resurrection consent + the Scan answer (spells.md 4.50 item 8 and 4.60)
	//----------------------------------------------------------------------------

	message resurrect_offer::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(caster_id);
		writer.write_fixed_string(caster_name, character_name_size);
		writer.write_u32(expires_ms);
		return writer.take();
	}

	std::optional<resurrect_offer> resurrect_offer::deserialize(const message& received)
	{
		return read_message<resurrect_offer>(received, [](payload_reader& reader, auto& value)
		{
			value.caster_id = reader.read_u32();
			value.caster_name = reader.read_fixed_string(character_name_size);
			value.expires_ms = reader.read_u32();
		});
	}

	message resurrect_answer::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(accept);
		return writer.take();
	}

	std::optional<resurrect_answer> resurrect_answer::deserialize(const message& received)
	{
		return read_message<resurrect_answer>(received, [](payload_reader& reader, auto& value)
		{
			value.accept = reader.read_u8();
		});
	}

	message spell_scan_result::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(target_id);
		writer.write_string(target_name);
		writer.write_i32(hp);
		writer.write_i32(max_hp);
		writer.write_i32(mp);
		writer.write_i32(max_mp);
		return writer.take();
	}

	std::optional<spell_scan_result> spell_scan_result::deserialize(const message& received)
	{
		return read_message<spell_scan_result>(received, [](payload_reader& reader, auto& value)
		{
			value.target_id = reader.read_u32();
			value.target_name = reader.read_string();
			value.hp = reader.read_i32();
			value.max_hp = reader.read_i32();
			value.mp = reader.read_i32();
			value.max_mp = reader.read_i32();
		});
	}

	message chat_message::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(speaker_id);
		writer.write_fixed_string(speaker_name, character_name_size);
		writer.write_u8(static_cast<std::uint8_t>(channel));
		writer.write_u8(speaker_side);
		writer.write_string(text);
		writer.write_u8(speaker_gm); // appended (HB-0479)
		return writer.take();
	}

	std::optional<chat_message> chat_message::deserialize(const message& received)
	{
		return read_message<chat_message>(received, [](payload_reader& reader, auto& line)
		{
			line.speaker_id = reader.read_u32();
			line.speaker_name = reader.read_fixed_string(character_name_size);
			line.channel = static_cast<chat_channel>(reader.read_u8());
			line.speaker_side = reader.read_u8();
			line.text = reader.read_string();
			line.speaker_gm = reader.read_u8();
		});
	}


	//============================================================================
	// client cache (.claude/design/plans/partial/cache-system.md)
	//============================================================================

	std::vector<std::uint8_t> serialize_localization_blob(const std::vector<localization_row>& rows)
	{
		payload_writer writer; // framing-free: these bytes are hashed + stored, not a message
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_string(rows[i].key);
			writer.write_string(rows[i].text);
		}
		return writer.take_bytes();
	}

	std::vector<localization_row> parse_localization_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<localization_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			localization_row entry;
			entry.key = reader.read_string();
			entry.text = reader.read_string();
			rows.push_back(std::move(entry));
		}
		if (!reader.is_valid())
		{
			return {}; // a corrupt blob localizes nothing (the client shows raw internal names)
		}
		return rows;
	}

	std::vector<std::uint8_t> serialize_archetype_blob(const std::vector<archetype_preset>& presets)
	{
		payload_writer writer; // framing-free (mirrors write_archetype_list, minus the message frame)
		const std::size_t count = std::min(presets.size(), max_archetype_presets);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_string(presets[i].name);
			for (const std::uint16_t stat : presets[i].stats)
			{
				writer.write_u16(stat);
			}
		}
		return writer.take_bytes();
	}

	std::vector<archetype_preset> parse_archetype_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<archetype_preset> presets;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u8(), max_archetype_presets);
		presets.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			archetype_preset entry;
			entry.name = reader.read_string();
			for (std::uint16_t& stat : entry.stats)
			{
				stat = reader.read_u16();
			}
			presets.push_back(std::move(entry));
		}
		if (!reader.is_valid())
		{
			return {}; // a corrupt blob -> no presets (the creation screen shows none and stats are allocated by hand)
		}
		return presets;
	}

	std::vector<std::uint8_t> serialize_items_blob(const item_catalog_cache& catalog)
	{
		payload_writer writer; // framing-free (hashed + stored, not a message)
		const std::size_t effect_count = std::min(catalog.effects.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(effect_count));
		for (std::size_t i = 0; i < effect_count; ++i)
		{
			const item_effect_cache_row& row = catalog.effects[i];
			writer.write_u16(row.id);
			writer.write_u8(row.kind);
			writer.write_u8(row.trigger);
			writer.write_i32(row.value_min);
			writer.write_i32(row.value_max);
			writer.write_u16(row.proc_chance); // appended (HB-0840 F.9)
			writer.write_i32(row.lifetime_seconds);
			writer.write_u16(row.status_effect_id);
			writer.write_u32(row.cooldown_ms); // appended (HB-0857 W.3)
			writer.write_u16(row.creature_category_id);
			writer.write_u16(row.unique_group_id); // appended (HB-0843)
		}
		const std::size_t count = std::min(catalog.items.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			const item_cache_row& row = catalog.items[i];
			writer.write_u16(row.id);
			writer.write_string(row.item_name);
			writer.write_u16(row.display_id);
			writer.write_u16(row.equip_position);
			writer.write_u16(row.material_type);
			writer.write_u16(row.item_type);
			writer.write_u16(row.item_sub_type);
			for (const std::uint16_t effect_id : row.effect_ids)
			{
				writer.write_u16(effect_id);
			}
			writer.write_u16(static_cast<std::uint16_t>(row.max_stack));
			writer.write_u16(row.damage_min);
			writer.write_u16(row.damage_max);
			writer.write_u16(row.defense);
			writer.write_u8(row.sex_restriction);
			writer.write_i32(row.sell_price);
			writer.write_u8(row.is_sellable);
			writer.write_u16(row.max_durability);
			writer.write_u8(row.ammo_sub_type);
			writer.write_u16(row.color_id); // appended (HB-0450)
			writer.write_u8(row.faction_restriction); // appended (HB-0463)
			writer.write_u8(static_cast<std::uint8_t>(row.mastery_id)); // appended (HB-0493): i8, two's complement
			writer.write_u8(row.unique_equipped_limit); // appended (HB-0502)
			writer.write_u8(row.is_unique);
			writer.write_u8(row.bind_type);
			writer.write_u8(row.is_dyable); // appended (HB-0597)
			writer.write_u16(row.profession_id); // appended (HB-0750)
			writer.write_u8(row.block_chance);   // appended (HB-0770)
			writer.write_u8(row.required_level); // appended (HB-0775)
			writer.write_u8(row.required_str);
			writer.write_u8(row.required_dex);
			writer.write_u8(row.required_spi);
			writer.write_u8(row.required_agi);
			writer.write_u8(row.required_vit); // appended (HB-0775 round 2)
			writer.write_u8(row.required_int);
			writer.write_u8(row.required_mag);
			writer.write_u8(row.damage_dice); // appended (HB-0840 G.6)
			writer.write_u8(row.glow);        // appended (HB-0858 W.4)
			writer.write_u16(row.unique_group_id); // appended (HB-0843)
		}
		const std::size_t set_count = std::min(catalog.sets.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(set_count));
		for (std::size_t i = 0; i < set_count; ++i)
		{
			const item_set_cache_row& row = catalog.sets[i];
			writer.write_u16(row.id);
			writer.write_string(row.set_name);
			writer.write_u8(row.pieces_required);
			writer.write_u8(row.physical_damage_bonus_pct);
			writer.write_u8(row.magic_damage_bonus_pct);
			writer.write_u8(row.bonus_kind);
			const std::size_t piece_count = std::min<std::size_t>(row.item_ids.size(), max_item_set_pieces);
			writer.write_u8(static_cast<std::uint8_t>(piece_count));
			for (std::size_t piece = 0; piece < piece_count; ++piece)
			{
				writer.write_u16(row.item_ids[piece]);
			}
		}
		const std::size_t group_count = std::min(catalog.unique_groups.size(), max_cache_rows); // appended (HB-0843)
		writer.write_u16(static_cast<std::uint16_t>(group_count));
		for (std::size_t i = 0; i < group_count; ++i)
		{
			const unique_group_cache_row& row = catalog.unique_groups[i];
			writer.write_u16(row.id);
			writer.write_string(row.internal_name);
			writer.write_u8(row.scope);
			writer.write_u8(row.max_count);
		}
		return writer.take_bytes();
	}

	item_catalog_cache parse_items_blob(std::span<const std::uint8_t> bytes)
	{
		item_catalog_cache catalog;
		payload_reader reader(bytes);
		const std::size_t effect_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		catalog.effects.reserve(effect_count);
		for (std::size_t i = 0; i < effect_count; ++i)
		{
			item_effect_cache_row row;
			row.id = reader.read_u16();
			row.kind = reader.read_u8();
			row.trigger = reader.read_u8();
			row.value_min = reader.read_i32();
			row.value_max = reader.read_i32();
			row.proc_chance = reader.read_u16(); // appended (HB-0840 F.9)
			row.lifetime_seconds = reader.read_i32();
			row.status_effect_id = reader.read_u16();
			row.cooldown_ms = reader.read_u32(); // appended (HB-0857 W.3)
			row.creature_category_id = reader.read_u16();
			row.unique_group_id = reader.read_u16(); // appended (HB-0843)
			catalog.effects.push_back(row);
		}
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		catalog.items.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			item_cache_row row;
			row.id = reader.read_u16();
			row.item_name = reader.read_string();
			row.display_id = reader.read_u16();
			row.equip_position = reader.read_u16();
			row.material_type = reader.read_u16();
			row.item_type = reader.read_u16();
			row.item_sub_type = reader.read_u16();
			for (std::uint16_t& effect_id : row.effect_ids)
			{
				effect_id = reader.read_u16();
			}
			row.max_stack = static_cast<std::int16_t>(reader.read_u16());
			row.damage_min = reader.read_u16();
			row.damage_max = reader.read_u16();
			row.defense = reader.read_u16();
			row.sex_restriction = reader.read_u8();
			row.sell_price = reader.read_i32();
			row.is_sellable = reader.read_u8();
			row.max_durability = reader.read_u16();
			row.ammo_sub_type = reader.read_u8();
			row.color_id = reader.read_u16();
			row.faction_restriction = reader.read_u8();
			row.mastery_id = static_cast<std::int8_t>(reader.read_u8());
			row.unique_equipped_limit = reader.read_u8();
			row.is_unique = reader.read_u8();
			row.bind_type = reader.read_u8();
			row.is_dyable = reader.read_u8();
			row.profession_id = reader.read_u16(); // HB-0750
			row.block_chance = reader.read_u8();   // HB-0770
			row.required_level = reader.read_u8(); // HB-0775
			row.required_str = reader.read_u8();
			row.required_dex = reader.read_u8();
			row.required_spi = reader.read_u8();
			row.required_agi = reader.read_u8();
			row.required_vit = reader.read_u8(); // HB-0775 round 2
			row.required_int = reader.read_u8();
			row.required_mag = reader.read_u8();
			row.damage_dice = reader.read_u8(); // HB-0840 G.6
			row.glow = reader.read_u8();        // HB-0858 W.4
			row.unique_group_id = reader.read_u16(); // HB-0843
			catalog.items.push_back(std::move(row));
		}
		const std::size_t set_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		catalog.sets.reserve(set_count);
		for (std::size_t i = 0; i < set_count; ++i)
		{
			item_set_cache_row row;
			row.id = reader.read_u16();
			row.set_name = reader.read_string();
			row.pieces_required = reader.read_u8();
			row.physical_damage_bonus_pct = reader.read_u8();
			row.magic_damage_bonus_pct = reader.read_u8();
			row.bonus_kind = reader.read_u8();
			const std::size_t piece_count = reader.read_u8();
			row.item_ids.reserve(piece_count);
			for (std::size_t piece = 0; piece < piece_count; ++piece)
			{
				row.item_ids.push_back(reader.read_u16());
			}
			catalog.sets.push_back(std::move(row));
		}
		const std::size_t group_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows); // HB-0843
		catalog.unique_groups.reserve(group_count);
		for (std::size_t i = 0; i < group_count && reader.is_valid(); ++i)
		{
			unique_group_cache_row row;
			row.id = reader.read_u16();
			row.internal_name = reader.read_string();
			row.scope = reader.read_u8();
			row.max_count = reader.read_u8();
			catalog.unique_groups.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no item defs (items render as placeholders until the next fetch)
		}
		return catalog;
	}

	std::vector<std::uint8_t> serialize_creatures_blob(const std::vector<creature_cache_row>& rows,
	                                                   const std::vector<creature_category_cache_row>& categories)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(rows[i].id);
			writer.write_u16(rows[i].display_id);
			writer.write_string(rows[i].internal_name);
			writer.write_u16(rows[i].walk_ms);
		}
		const std::size_t category_count = std::min(categories.size(), max_cache_rows); // appended (HB-0862 W.6)
		writer.write_u16(static_cast<std::uint16_t>(category_count));
		for (std::size_t i = 0; i < category_count; ++i)
		{
			writer.write_u16(categories[i].id);
			writer.write_string(categories[i].internal_name);
		}
		return writer.take_bytes();
	}

	namespace
	{
		// The creatures blob's template section, shared by both parses (the category section follows it).
		std::vector<creature_cache_row> read_creature_rows(payload_reader& reader)
		{
			std::vector<creature_cache_row> rows;
			const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
			rows.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				creature_cache_row row;
				row.id = reader.read_u16();
				row.display_id = reader.read_u16();
				row.internal_name = reader.read_string();
				row.walk_ms = reader.read_u16();
				rows.push_back(std::move(row));
			}
			return rows;
		}
	}

	std::vector<creature_cache_row> parse_creatures_blob(std::span<const std::uint8_t> bytes)
	{
		payload_reader reader(bytes);
		std::vector<creature_cache_row> rows = read_creature_rows(reader);
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no creature defs (creatures fall back to display_id-only resolution)
		}
		return rows;
	}

	std::vector<creature_category_cache_row> parse_creature_categories_blob(std::span<const std::uint8_t> bytes)
	{
		payload_reader reader(bytes);
		static_cast<void>(read_creature_rows(reader));
		std::vector<creature_category_cache_row> categories;
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		categories.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			creature_category_cache_row row;
			row.id = reader.read_u16();
			row.internal_name = reader.read_string();
			categories.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no categories (a kind 41 tooltip shows the raw placeholder)
		}
		return categories;
	}

	std::vector<std::uint8_t> serialize_map_roster_blob(const std::vector<map_roster_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u32(rows[i].map_id);
			writer.write_string(rows[i].map_name);
		}
		return writer.take_bytes();
	}

	std::vector<map_roster_cache_row> parse_map_roster_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<map_roster_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			map_roster_cache_row row;
			row.map_id = reader.read_u32();
			row.map_name = reader.read_string();
			if (row.map_name.size() > map_name_size)
			{
				return {}; // never sent by the loader: the blob is not ours
			}
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no roster (a map known only by id shows no name)
		}
		return rows;
	}

	std::vector<std::uint8_t> serialize_npc_dialogue_blob(const npc_dialogue_cache& data)
	{
		payload_writer writer; // framing-free (hashed + stored, not a message)
		// four row lists back to back, each u16-count-prefixed; the caller pre-sorts every list by id for a
		// stable hash (the four tables are one consistent snapshot, so one blob carries them all)
		const std::size_t offering_count = std::min(data.offerings.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(offering_count));
		for (std::size_t i = 0; i < offering_count; ++i)
		{
			const npc_offering_row& row = data.offerings[i];
			writer.write_u32(row.id);
			writer.write_u16(row.creature_id);
			writer.write_u8(row.kind);
			writer.write_u32(row.ref_id);
			writer.write_u16(row.sort_order);
		}
		const std::size_t greeting_count = std::min(data.greetings.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(greeting_count));
		for (std::size_t i = 0; i < greeting_count; ++i)
		{
			const npc_greeting_row& row = data.greetings[i];
			writer.write_u32(row.id);
			writer.write_u16(row.creature_id);
			writer.write_string(row.internal_name);
		}
		const std::size_t node_count = std::min(data.nodes.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(node_count));
		for (std::size_t i = 0; i < node_count; ++i)
		{
			const npc_talk_node_row& row = data.nodes[i];
			writer.write_u32(row.id);
			writer.write_string(row.internal_name);
		}
		const std::size_t choice_count = std::min(data.choices.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(choice_count));
		for (std::size_t i = 0; i < choice_count; ++i)
		{
			const npc_talk_choice_row& row = data.choices[i];
			writer.write_u32(row.id);
			writer.write_u32(row.node_id);
			writer.write_string(row.internal_name);
			writer.write_u8(row.action);
			writer.write_u32(row.next_node_id);
			writer.write_u16(row.sort_order);
		}
		return writer.take_bytes();
	}

	npc_dialogue_cache parse_npc_dialogue_blob(std::span<const std::uint8_t> bytes)
	{
		npc_dialogue_cache data;
		payload_reader reader(bytes);
		const std::size_t offering_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		data.offerings.reserve(offering_count);
		for (std::size_t i = 0; i < offering_count; ++i)
		{
			npc_offering_row row;
			row.id = reader.read_u32();
			row.creature_id = reader.read_u16();
			row.kind = reader.read_u8();
			row.ref_id = reader.read_u32();
			row.sort_order = reader.read_u16();
			data.offerings.push_back(row);
		}
		const std::size_t greeting_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		data.greetings.reserve(greeting_count);
		for (std::size_t i = 0; i < greeting_count; ++i)
		{
			npc_greeting_row row;
			row.id = reader.read_u32();
			row.creature_id = reader.read_u16();
			row.internal_name = reader.read_string();
			data.greetings.push_back(std::move(row));
		}
		const std::size_t node_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		data.nodes.reserve(node_count);
		for (std::size_t i = 0; i < node_count; ++i)
		{
			npc_talk_node_row row;
			row.id = reader.read_u32();
			row.internal_name = reader.read_string();
			data.nodes.push_back(std::move(row));
		}
		const std::size_t choice_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		data.choices.reserve(choice_count);
		for (std::size_t i = 0; i < choice_count; ++i)
		{
			npc_talk_choice_row row;
			row.id = reader.read_u32();
			row.node_id = reader.read_u32();
			row.internal_name = reader.read_string();
			row.action = reader.read_u8();
			row.next_node_id = reader.read_u32();
			row.sort_order = reader.read_u16();
			data.choices.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no dialogue (interactable NPCs simply have nothing to show yet)
		}
		return data;
	}

	std::vector<std::uint8_t> serialize_spells_blob(const std::vector<spell_cache_row>& rows)
	{
		payload_writer writer; // framing-free (hashed + stored, not a message)
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			const spell_cache_row& row = rows[i];
			writer.write_u16(row.id);
			writer.write_string(row.spell_name);
			writer.write_string(row.display_id);
			writer.write_u16(row.behaviour);
			writer.write_u16(row.target_kind);
			writer.write_u16(row.area_shape);
			writer.write_u16(row.element);
			writer.write_u16(row.category);
			writer.write_u16(row.required_int);
			writer.write_u16(row.required_level);
			writer.write_u16(row.required_spirit);
			writer.write_i32(row.mana_cost);
			writer.write_i32(row.learn_cost);
			writer.write_u16(row.circle);
			writer.write_u16(row.cast_ms);
			writer.write_u16(row.cooldown_ms);
			writer.write_u16(row.cast_range_tiles);
			writer.write_u16(row.area_x_tiles);
			writer.write_u16(row.area_y_tiles);
			writer.write_u16(row.line_start_tiles);
			writer.write_u16(row.line_length_tiles);
			writer.write_u16(row.line_width_tiles);
			writer.write_u16(row.tick_count);
			writer.write_u16(row.tick_interval_ms);
			// the tooltip bands, rewritten 2026-09-10: the world server and the client must ship from one source state
			write_magnitude_band(writer, row.tooltip_magnitude);
			writer.write_u16(row.tooltip_status_ms);
			write_magnitude_band(writer, row.tooltip_status_tick);
			writer.write_u32(row.tooltip_field_duration_ms);
			write_magnitude_band(writer, row.tooltip_field_magnitude);
			writer.write_u16(row.tooltip_field_status_ms);
			write_magnitude_band(writer, row.tooltip_field_status_tick);
			writer.write_u16(row.required_item_id);
			writer.write_u8(row.requires_wand);
		}
		return writer.take_bytes();
	}

	std::vector<spell_cache_row> parse_spells_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<spell_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			spell_cache_row row;
			row.id = reader.read_u16();
			row.spell_name = reader.read_string();
			row.display_id = reader.read_string();
			row.behaviour = reader.read_u16();
			row.target_kind = reader.read_u16();
			row.area_shape = reader.read_u16();
			row.element = reader.read_u16();
			row.category = reader.read_u16();
			row.required_int = reader.read_u16();
			row.required_level = reader.read_u16();
			row.required_spirit = reader.read_u16();
			row.mana_cost = reader.read_i32();
			row.learn_cost = reader.read_i32();
			row.circle = reader.read_u16();
			row.cast_ms = reader.read_u16();
			row.cooldown_ms = reader.read_u16();
			row.cast_range_tiles = reader.read_u16();
			row.area_x_tiles = reader.read_u16();
			row.area_y_tiles = reader.read_u16();
			row.line_start_tiles = reader.read_u16();
			row.line_length_tiles = reader.read_u16();
			row.line_width_tiles = reader.read_u16();
			row.tick_count = reader.read_u16();
			row.tick_interval_ms = reader.read_u16();
			row.tooltip_magnitude = read_magnitude_band(reader);
			row.tooltip_status_ms = reader.read_u16();
			row.tooltip_status_tick = read_magnitude_band(reader);
			row.tooltip_field_duration_ms = reader.read_u32();
			row.tooltip_field_magnitude = read_magnitude_band(reader);
			row.tooltip_field_status_ms = reader.read_u16();
			row.tooltip_field_status_tick = read_magnitude_band(reader);
			row.required_item_id = reader.read_u16();
			row.requires_wand = reader.read_u8();
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no spell defs (the book is empty until the next fetch)
		}
		return rows;
	}

	std::vector<std::uint8_t> serialize_status_effects_blob(const std::vector<status_effect_cache_row>& rows)
	{
		payload_writer writer; // framing-free (hashed + stored, not a message)
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			const status_effect_cache_row& row = rows[i];
			writer.write_u16(row.id);
			writer.write_string(row.internal_name);
			writer.write_string(row.display_id);
			writer.write_u8(row.positive);
			writer.write_i32(row.physical_absorb_pct);
			writer.write_u16(row.magic_protection_pct);
			// appended, so every field above keeps its offset
			writer.write_u8(row.disguises_factions);
			writer.write_u8(row.inverts_movement);
			// the third flag appended too (legacy world 0106): this row links into the world server, so both binaries must come
			// from one source state or the catalogue silently empties
			writer.write_u8(row.masks_identity);
			writer.write_u16(row.arrow_protection_pct); // appended (HB-0380)
			writer.write_string(row.icon_frame_name);   // appended last (HB-0542)
			writer.write_string(row.hp_bar_fill_frame_name);
			writer.write_u32(row.hp_bar_tint);
		}
		return writer.take_bytes();
	}

	std::vector<status_effect_cache_row> parse_status_effects_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<status_effect_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			status_effect_cache_row row;
			row.id = reader.read_u16();
			row.internal_name = reader.read_string();
			row.display_id = reader.read_string();
			row.positive = reader.read_u8();
			row.physical_absorb_pct = reader.read_i32();
			row.magic_protection_pct = reader.read_u16();
			row.disguises_factions = reader.read_u8();
			row.inverts_movement = reader.read_u8();
			row.masks_identity = reader.read_u8();
			row.arrow_protection_pct = reader.read_u16();
			row.icon_frame_name = reader.read_string();
			row.hp_bar_fill_frame_name = reader.read_string();
			row.hp_bar_tint = reader.read_u32();
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			// corrupt or old-layout blob -> no status defs. The gameplay effect is unchanged (the server applies statuses
			// either way); the client simply has no name and no aura to draw until the next fetch.
			return {};
		}
		return rows;
	}

	std::vector<std::uint8_t> serialize_gameobject_interactions_blob(
		const std::vector<gameobject_interaction_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u32(rows[i].gameobject_id);
			writer.write_u8(rows[i].use_range);
			writer.write_u8(rows[i].action);
			writer.write_u8(rows[i].action_kind);
			writer.write_u8(rows[i].required_item_type);
			writer.write_u8(rows[i].required_item_sub_type);
			writer.write_u16(rows[i].required_skill);
			writer.write_u16(rows[i].display_id);
			writer.write_u16(rows[i].color_id);
		}
		return writer.take_bytes();
	}

	// one pass over the blob; `with_display` reads the trailing display_id (HB-0660), `with_color` the color_id after it
	static std::vector<gameobject_interaction_cache_row> parse_gameobject_interactions_pass(
		std::span<const std::uint8_t> bytes, bool with_display, bool with_color)
	{
		std::vector<gameobject_interaction_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			gameobject_interaction_cache_row row;
			row.gameobject_id = reader.read_u32();
			row.use_range = reader.read_u8();
			row.action = reader.read_u8();
			row.action_kind = reader.read_u8();
			row.required_item_type = reader.read_u8();
			row.required_item_sub_type = reader.read_u8();
			row.required_skill = reader.read_u16();
			row.display_id = with_display ? reader.read_u16() : 0;
			row.color_id = with_color ? reader.read_u16() : 0;
			rows.push_back(row);
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return {}; // wrong layout or corrupt: the caller tries the other layout
		}
		return rows;
	}

	std::vector<gameobject_interaction_cache_row> parse_gameobject_interactions_blob(std::span<const std::uint8_t> bytes)
	{
		// the colour_id layout first, then the display_id one; a blob from before HB-0660 has no such field, so its rows read 0. An empty blob
		// (zero types) parses the same either way.
		std::vector<gameobject_interaction_cache_row> rows = parse_gameobject_interactions_pass(bytes, true, true);
		if (rows.empty())
		{
			rows = parse_gameobject_interactions_pass(bytes, true, false);
		}
		if (rows.empty())
		{
			rows = parse_gameobject_interactions_pass(bytes, false, false);
		}
		return rows; // corrupt blob -> no object is clickable until the next fetch (the server still validates)
	}

	std::vector<std::uint8_t> serialize_object_footprints_blob(const std::vector<object_footprint_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			const object_footprint_cache_row& row = rows[i];
			const std::size_t tile_count = std::min(row.tiles.size(), max_cache_rows);
			writer.write_u32(row.gameobject_id);
			writer.write_u16(static_cast<std::uint16_t>(tile_count));
			for (std::size_t tile = 0; tile < tile_count; ++tile)
			{
				// i8 rides as its two's-complement byte
				writer.write_u8(static_cast<std::uint8_t>(row.tiles[tile].dx));
				writer.write_u8(static_cast<std::uint8_t>(row.tiles[tile].dy));
			}
			writer.write_u8(row.no_see_through);
		}
		return writer.take_bytes();
	}

	std::vector<std::uint8_t> serialize_appearance_colors_blob(const std::vector<appearance_color_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u8(rows[i].usage);
			writer.write_u16(rows[i].id);
			writer.write_u8(rows[i].blend_mode);
			writer.write_u16(static_cast<std::uint16_t>(rows[i].red));
			writer.write_u16(static_cast<std::uint16_t>(rows[i].green));
			writer.write_u16(static_cast<std::uint16_t>(rows[i].blue));
		}
		return writer.take_bytes();
	}

	std::vector<appearance_color_cache_row> parse_appearance_colors_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<appearance_color_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			appearance_color_cache_row row;
			row.usage = reader.read_u8();
			row.id = reader.read_u16();
			row.blend_mode = reader.read_u8();
			row.red = static_cast<std::int16_t>(reader.read_u16());
			row.green = static_cast<std::int16_t>(reader.read_u16());
			row.blue = static_cast<std::int16_t>(reader.read_u16());
			rows.push_back(row);
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return {}; // corrupt blob -> every colour falls back until the next fetch
		}
		return rows;
	}

	namespace
	{
		void write_animation_timings(payload_writer& writer, std::span<const hb::shared::game::action_timing> timings)
		{
			writer.write_u8(static_cast<std::uint8_t>(timings.size()));
			for (const hb::shared::game::action_timing& timing : timings)
			{
				writer.write_u16(static_cast<std::uint16_t>(timing.frame_period_ms));
				writer.write_u8(static_cast<std::uint8_t>(timing.frames_per_direction));
				writer.write_u8(timing.loops ? 1 : 0);
			}
		}

		// false when the blob's count is not the compiled one; the reader goes invalid on a short blob.
		bool read_animation_timings(payload_reader& reader, std::span<hb::shared::game::action_timing> timings)
		{
			if (reader.read_u8() != timings.size())
			{
				return false;
			}
			for (hb::shared::game::action_timing& timing : timings)
			{
				timing.frame_period_ms = reader.read_u16();
				timing.frames_per_direction = reader.read_u8();
				timing.loops = reader.read_u8() != 0;
			}
			return reader.is_valid();
		}
	} // namespace

	std::vector<std::uint8_t> serialize_animation_blob(const hb::shared::game::animation_table& table)
	{
		payload_writer writer; // framing-free
		writer.write_u8(table.hair_style_count);
		write_animation_timings(writer, table.player);
		write_animation_timings(writer, table.creature);
		return writer.take_bytes();
	}

	std::optional<hb::shared::game::animation_table> parse_animation_blob(std::span<const std::uint8_t> bytes)
	{
		hb::shared::game::animation_table table;
		payload_reader reader(bytes);
		table.hair_style_count = reader.read_u8();
		if (!read_animation_timings(reader, table.player) || !read_animation_timings(reader, table.creature) ||
		    !reader.is_valid() || reader.remaining() != 0 || !hb::shared::game::is_valid_animation_table(table))
		{
			return std::nullopt;
		}
		return table;
	}

	std::vector<std::uint8_t> serialize_archetypes_blob(const std::vector<archetype_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_archetype_entries);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			const archetype_cache_row& row = rows[i];
			writer.write_u8(row.id);
			writer.write_string(row.internal_name);
			writer.write_u16(row.sort_order);
			writer.write_u8(row.flags);
			const std::size_t item_count = std::min(row.items.size(), max_archetype_entries);
			writer.write_u8(static_cast<std::uint8_t>(item_count));
			for (std::size_t item = 0; item < item_count; ++item)
			{
				writer.write_u16(row.items[item].item_id);
				writer.write_u16(row.items[item].count);
				writer.write_u8(row.items[item].is_equipped);
			}
			const std::size_t spell_count = std::min(row.spell_ids.size(), max_archetype_entries);
			writer.write_u8(static_cast<std::uint8_t>(spell_count));
			for (std::size_t spell = 0; spell < spell_count; ++spell)
			{
				writer.write_u16(row.spell_ids[spell]);
			}
		}
		return writer.take_bytes();
	}

	std::vector<archetype_cache_row> parse_archetypes_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<archetype_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = reader.read_u8();
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			archetype_cache_row row;
			row.id = reader.read_u8();
			row.internal_name = reader.read_string();
			row.sort_order = reader.read_u16();
			row.flags = reader.read_u8();
			const std::size_t item_count = reader.read_u8();
			for (std::size_t item = 0; item < item_count && reader.is_valid(); ++item)
			{
				archetype_item_cache_row entry;
				entry.item_id = reader.read_u16();
				entry.count = reader.read_u16();
				entry.is_equipped = reader.read_u8();
				row.items.push_back(entry);
			}
			const std::size_t spell_count = reader.read_u8();
			for (std::size_t spell = 0; spell < spell_count && reader.is_valid(); ++spell)
			{
				row.spell_ids.push_back(reader.read_u16());
			}
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return {};
		}
		return rows;
	}

	std::vector<std::uint8_t> serialize_masteries_blob(const std::vector<mastery_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			const mastery_cache_row& row = rows[i];
			writer.write_u8(row.id);
			writer.write_string(row.internal_name);
			writer.write_u8(row.mastery_group);
			writer.write_u8(row.gain_type);
			writer.write_u8(row.element);
			writer.write_u8(row.start_mastery);
			// i16 rides as its two's-complement u16
			writer.write_u16(static_cast<std::uint16_t>(row.sort_order));
			const std::size_t bonus_count = std::min(row.bonuses.size(), max_mastery_bonuses);
			writer.write_u8(static_cast<std::uint8_t>(bonus_count));
			for (std::size_t bonus = 0; bonus < bonus_count; ++bonus)
			{
				writer.write_u8(row.bonuses[bonus].rank);
				writer.write_u8(row.bonuses[bonus].bonus_kind);
			}
		}
		return writer.take_bytes();
	}

	std::vector<mastery_cache_row> parse_masteries_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<mastery_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			mastery_cache_row row;
			row.id = reader.read_u8();
			row.internal_name = reader.read_string();
			row.mastery_group = reader.read_u8();
			row.gain_type = reader.read_u8();
			row.element = reader.read_u8();
			row.start_mastery = reader.read_u8();
			row.sort_order = static_cast<std::int16_t>(reader.read_u16());
			const std::size_t bonus_count = reader.read_u8();
			for (std::size_t bonus = 0; bonus < bonus_count && reader.is_valid(); ++bonus)
			{
				mastery_bonus_cache_row entry;
				entry.rank = reader.read_u8();
				entry.bonus_kind = reader.read_u8();
				row.bonuses.push_back(entry);
			}
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no roster until the next fetch
		}
		return rows;
	}

	std::vector<std::uint8_t> serialize_affixes_blob(const affix_catalog_cache& catalog)
	{
		payload_writer writer; // framing-free
		const std::size_t attribute_count = std::min(catalog.attributes.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(attribute_count));
		for (std::size_t i = 0; i < attribute_count; ++i)
		{
			const affix_attribute_cache_row& row = catalog.attributes[i];
			writer.write_u16(row.id);
			writer.write_string(row.internal_name);
			writer.write_u8(row.affix_kind);
			writer.write_u8(row.item_classes);
			writer.write_u16(row.color_id);
		}
		const std::size_t affix_count = std::min(catalog.affixes.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(affix_count));
		for (std::size_t i = 0; i < affix_count; ++i)
		{
			const affix_cache_row& row = catalog.affixes[i];
			writer.write_u16(row.id);
			writer.write_string(row.internal_name);
			writer.write_u16(row.attribute_id);
			writer.write_u8(row.version);
			for (const std::uint16_t effect_id : row.effect_ids)
			{
				writer.write_u16(effect_id);
			}
			writer.write_u16(row.unique_group_id); // appended (HB-0843)
		}
		return writer.take_bytes();
	}

	affix_catalog_cache parse_affixes_blob(std::span<const std::uint8_t> bytes)
	{
		affix_catalog_cache catalog;
		payload_reader reader(bytes);
		const std::size_t attribute_count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		catalog.attributes.reserve(attribute_count);
		for (std::size_t i = 0; i < attribute_count && reader.is_valid(); ++i)
		{
			affix_attribute_cache_row row;
			row.id = reader.read_u16();
			row.internal_name = reader.read_string();
			row.affix_kind = reader.read_u8();
			row.item_classes = reader.read_u8();
			row.color_id = reader.read_u16();
			catalog.attributes.push_back(std::move(row));
		}
		const std::size_t affix_count =
			reader.is_valid() ? std::min<std::size_t>(reader.read_u16(), max_cache_rows) : 0;
		catalog.affixes.reserve(affix_count);
		for (std::size_t i = 0; i < affix_count && reader.is_valid(); ++i)
		{
			affix_cache_row row;
			row.id = reader.read_u16();
			row.internal_name = reader.read_string();
			row.attribute_id = reader.read_u16();
			row.version = reader.read_u8();
			for (std::uint16_t& effect_id : row.effect_ids)
			{
				effect_id = reader.read_u16();
			}
			row.unique_group_id = reader.read_u16(); // appended (HB-0843)
			catalog.affixes.push_back(std::move(row));
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return {}; // corrupt: no affixes until the next fetch
		}
		return catalog;
	}

	std::vector<std::uint8_t> serialize_professions_blob(const std::vector<profession_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(rows[i].id);
			writer.write_string(rows[i].internal_name);
			writer.write_u16(rows[i].skill_max);
			writer.write_u32(rows[i].learn_cost_gold);
			writer.write_u8(rows[i].kind);
		}
		return writer.take_bytes();
	}

	// one pass over the blob; `with_kind` reads the trailing kind byte (HB-0661)
	static std::vector<profession_cache_row> parse_professions_pass(std::span<const std::uint8_t> bytes, bool with_kind)
	{
		std::vector<profession_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			profession_cache_row row;
			row.id = reader.read_u16();
			row.internal_name = reader.read_string();
			row.skill_max = reader.read_u16();
			row.learn_cost_gold = reader.read_u32();
			row.kind = with_kind ? reader.read_u8() : 0;
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return {}; // wrong layout or corrupt: the caller tries the other layout
		}
		return rows;
	}

	std::vector<profession_cache_row> parse_professions_blob(std::span<const std::uint8_t> bytes)
	{
		// the kind layout first; a blob from before HB-0661 has no kind byte, so its rows read 0. An empty blob parses
		// the same either way.
		std::vector<profession_cache_row> rows = parse_professions_pass(bytes, true);
		if (rows.empty())
		{
			rows = parse_professions_pass(bytes, false);
		}
		return rows; // corrupt blob -> no roster until the next fetch
	}

	namespace
	{
		void write_recipe_items(payload_writer& writer, const std::vector<recipe_item_cache_row>& items)
		{
			constexpr std::size_t max_items = 0xff; // a u8 count
			const std::size_t count = std::min(items.size(), max_items);
			writer.write_u8(static_cast<std::uint8_t>(count));
			for (std::size_t i = 0; i < count; ++i)
			{
				writer.write_u32(items[i].item_id);
				writer.write_u16(items[i].qty);
			}
		}

		void read_recipe_items(payload_reader& reader, std::vector<recipe_item_cache_row>& items)
		{
			const std::size_t count = reader.read_u8();
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				recipe_item_cache_row item;
				item.item_id = reader.read_u32();
				item.qty = reader.read_u16();
				items.push_back(item);
			}
		}
	} // namespace

	std::vector<std::uint8_t> serialize_recipes_blob(const std::vector<recipe_cache_row>& rows)
	{
		payload_writer writer; // framing-free
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u32(rows[i].id);
			writer.write_u16(rows[i].profession_id);
			writer.write_u16(rows[i].required_skill);
			writer.write_u8(rows[i].station_type);
			writer.write_u16(rows[i].cook_ms);
			write_recipe_items(writer, rows[i].inputs);
			write_recipe_items(writer, rows[i].outputs);
		}
		return writer.take_bytes();
	}

	std::vector<recipe_cache_row> parse_recipes_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<recipe_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			recipe_cache_row row;
			row.id = reader.read_u32();
			row.profession_id = reader.read_u16();
			row.required_skill = reader.read_u16();
			row.station_type = reader.read_u8();
			row.cook_ms = reader.read_u16();
			read_recipe_items(reader, row.inputs);
			read_recipe_items(reader, row.outputs);
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // corrupt blob -> no recipes until the next fetch
		}
		return rows;
	}

	std::uint16_t appearance_color_or_first(std::span<const appearance_color_cache_row> palette,
	                                        hb::shared::game::appearance_usage usage, std::uint16_t id)
	{
		const std::uint8_t wanted = static_cast<std::uint8_t>(usage);
		std::uint16_t first = 0;
		for (const appearance_color_cache_row& row : palette)
		{
			if (row.usage != wanted)
			{
				continue;
			}
			if (row.id == id)
			{
				return id;
			}
			if (first == 0 || row.id < first)
			{
				first = row.id;
			}
		}
		return first;
	}

	// one pass over the blob; `with_flag` reads the trailing no_see_through byte (HB-0655)
	static std::vector<object_footprint_cache_row> parse_object_footprints_pass(std::span<const std::uint8_t> bytes,
	                                                                           bool with_flag)
	{
		std::vector<object_footprint_cache_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			object_footprint_cache_row row;
			row.gameobject_id = reader.read_u32();
			const std::size_t tile_count = reader.read_u16();
			for (std::size_t tile = 0; tile < tile_count && reader.is_valid(); ++tile)
			{
				hb::shared::game::footprint_offset offset;
				offset.dx = static_cast<std::int8_t>(reader.read_u8());
				offset.dy = static_cast<std::int8_t>(reader.read_u8());
				row.tiles.push_back(offset);
			}
			row.no_see_through = with_flag ? reader.read_u8() : 0;
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return {}; // wrong layout or corrupt: the caller tries the other layout
		}
		return rows;
	}

	std::vector<object_footprint_cache_row> parse_object_footprints_blob(std::span<const std::uint8_t> bytes)
	{
		// the flagged layout first; a blob from before HB-0655 has no flag byte, so its rows read with 0. An empty blob
		// (zero types) parses the same either way.
		std::vector<object_footprint_cache_row> rows = parse_object_footprints_pass(bytes, true);
		if (rows.empty())
		{
			rows = parse_object_footprints_pass(bytes, false);
		}
		return rows; // corrupt blob -> nothing blocks by footprint client-side until the next fetch (the server still does)
	}

	std::optional<std::vector<std::uint8_t>> serialize_map_tile_flags_blob(const std::vector<map_tile_flags_cache_map>& maps)
	{
		if (maps.size() > max_map_tile_flag_maps)
		{
			return std::nullopt;
		}
		std::size_t size = sizeof(std::uint16_t);
		for (const map_tile_flags_cache_map& map : maps)
		{
			if (map.rows.size() > max_map_tile_flags_per_map)
			{
				return std::nullopt;
			}
			size += sizeof(std::uint32_t) + sizeof(std::uint16_t) + map.rows.size() * map_tile_flag_row_size;
		}
		if (size > max_cache_blob_size)
		{
			return std::nullopt;
		}
		payload_writer writer; // framing-free
		writer.write_u16(static_cast<std::uint16_t>(maps.size()));
		for (const map_tile_flags_cache_map& map : maps)
		{
			writer.write_u32(map.map_id);
			writer.write_u16(static_cast<std::uint16_t>(map.rows.size()));
			for (const map_tile_flag_cache_row& row : map.rows)
			{
				if (row.flag_id == 0)
				{
					return std::nullopt;
				}
				writer.write_u16(row.x);
				writer.write_u16(row.y);
				writer.write_u8(row.flag_id);
			}
		}
		return writer.take_bytes();
	}

	std::optional<std::vector<map_tile_flags_cache_map>> parse_map_tile_flags_blob(std::span<const std::uint8_t> bytes)
	{
		if (bytes.size() > max_cache_blob_size)
		{
			return std::nullopt;
		}
		payload_reader reader(bytes);
		const std::size_t map_count = reader.read_u16(); // a u16 cannot pass max_map_tile_flag_maps
		std::vector<map_tile_flags_cache_map> maps;
		for (std::size_t i = 0; i < map_count && reader.is_valid(); ++i)
		{
			map_tile_flags_cache_map map;
			map.map_id = reader.read_u32();
			const std::size_t row_count = reader.read_u16(); // nor can this pass max_map_tile_flags_per_map
			// a count past the bytes left is a short body; checked before reserving so a bad count costs nothing
			if (!reader.is_valid() || row_count * map_tile_flag_row_size > reader.remaining())
			{
				return std::nullopt;
			}
			map.rows.reserve(row_count);
			for (std::size_t row = 0; row < row_count; ++row)
			{
				map_tile_flag_cache_row entry;
				entry.x = reader.read_u16();
				entry.y = reader.read_u16();
				entry.flag_id = reader.read_u8();
				if (entry.flag_id == 0)
				{
					return std::nullopt;
				}
				map.rows.push_back(entry);
			}
			maps.push_back(std::move(map));
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return std::nullopt;
		}
		return maps;
	}

	std::vector<std::uint8_t> serialize_script_strings_blob(const std::vector<script_string_row>& rows)
	{
		payload_writer writer; // framing-free: these bytes are hashed + stored, not a message
		const std::size_t count = std::min(rows.size(), max_cache_rows);
		writer.write_u16(static_cast<std::uint16_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			writer.write_u16(rows[i].id);
			writer.write_string(rows[i].text);
		}
		return writer.take_bytes();
	}

	std::vector<script_string_row> parse_script_strings_blob(std::span<const std::uint8_t> bytes)
	{
		std::vector<script_string_row> rows;
		payload_reader reader(bytes);
		const std::size_t count = std::min<std::size_t>(reader.read_u16(), max_cache_rows);
		rows.reserve(count);
		for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
		{
			script_string_row row;
			row.id = reader.read_u16();
			row.text = reader.read_string();
			rows.push_back(std::move(row));
		}
		if (!reader.is_valid())
		{
			return {}; // a corrupt blob draws no script line until the next fetch
		}
		return rows;
	}

	message cache_ledger_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_string(locale);
		return writer.take();
	}

	std::optional<cache_ledger_request> cache_ledger_request::deserialize(const message& received)
	{
		return read_message<cache_ledger_request>(received, [](payload_reader& reader, auto& request)
		{
			request.locale = reader.read_string();
		});
	}

	message cache_ledger::serialize() const
	{
		payload_writer writer(id);
		writer.write_string(locale);
		require_cache_resource_count(resources.size(), "cache_ledger");
		writer.write_u8(static_cast<std::uint8_t>(resources.size()));
		for (const entry& item : resources)
		{
			writer.write_u16(item.resource);
			writer.write_u64(item.hash);
		}
		return writer.take();
	}

	std::optional<cache_ledger> cache_ledger::deserialize(const message& received)
	{
		return read_checked_message<cache_ledger>(received, [](payload_reader& reader, auto& ledger)
		{
			ledger.locale = reader.read_string();
			const std::size_t count = reader.read_u8();
			if (count > max_cache_resources)
			{
				return false; // more resources than exist: malformed
			}
			std::array<bool, static_cast<std::size_t>(cache_resource::id_end)> seen{};
			ledger.resources.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				cache_ledger::entry item;
				item.resource = reader.read_u16();
				item.hash = reader.read_u64();
				if (!reader.is_valid())
				{
					return false; // a count past the payload's end
				}
				if (item.resource < cache_resource_first_id ||
				    item.resource >= static_cast<std::uint16_t>(cache_resource::id_end) || seen[item.resource])
				{
					return false; // an id that is no resource, or named twice
				}
				seen[item.resource] = true;
				ledger.resources.push_back(item);
			}
			return true;
		});
	}

	message cache_sync_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_string(locale);
		require_cache_resource_count(resources.size(), "cache_sync_request");
		writer.write_u8(static_cast<std::uint8_t>(resources.size()));
		for (const entry& item : resources)
		{
			writer.write_u16(item.resource);
			writer.write_u64(item.client_hash);
		}
		return writer.take();
	}

	std::optional<cache_sync_request> cache_sync_request::deserialize(const message& received)
	{
		return read_checked_message<cache_sync_request>(received, [](payload_reader& reader, auto& request)
		{
			request.locale = reader.read_string();
			const std::size_t count = reader.read_u8();
			if (count > max_cache_resources)
			{
				return false; // more resources than exist: malformed
			}
			request.resources.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				cache_sync_request::entry entry;
				entry.resource = reader.read_u16();
				entry.client_hash = reader.read_u64();
				request.resources.push_back(entry);
			}
			return true;
		});
	}

	message cache_sync_response::serialize() const
	{
		payload_writer writer(id);
		require_cache_resource_count(resources.size(), "cache_sync_response");
		writer.write_u8(static_cast<std::uint8_t>(resources.size()));
		for (const entry& item : resources)
		{
			writer.write_u16(item.resource);
			writer.write_u8(item.changed ? 1 : 0);
			writer.write_u64(item.server_hash);
			if (item.changed)
			{
				writer.write_u32(item.chunk_offset);
				writer.write_u32(item.total_size != 0 ? item.total_size : static_cast<std::uint32_t>(item.bytes.size()));
				writer.write_blob(item.bytes);
			}
		}
		return writer.take();
	}

	std::vector<cache_sync_response> split_cache_sync_response(cache_sync_response response)
	{
		// HB-0555: a cold client asks for everything (~75 KB), past the 48 KiB cap, so the answer goes as several
		// responses under it; the client applies each on its own. HB-0557: a single resource over the cap goes as
		// consecutive chunks, one response each.
		const std::size_t header_bytes = cache_sync_response{}.serialize().payload.size();
		cache_sync_response::entry empty_changed;
		empty_changed.changed = true;
		cache_sync_response probe;
		probe.resources.push_back(empty_changed);
		const std::size_t entry_overhead = probe.serialize().payload.size() - header_bytes;
		// a chunk's bytes: what one response holds beyond its header and the entry's fixed part (blob length incl.)
		const std::size_t chunk_capacity = max_payload_size - header_bytes - entry_overhead;
		std::vector<cache_sync_response> parts;
		std::size_t part_bytes = 0;
		auto place = [&](cache_sync_response::entry entry, std::size_t entry_bytes)
		{
			if (parts.empty() || part_bytes + entry_bytes > max_payload_size)
			{
				parts.emplace_back();
				part_bytes = header_bytes;
			}
			parts.back().resources.push_back(std::move(entry));
			part_bytes += entry_bytes;
		};
		for (cache_sync_response::entry& entry : response.resources)
		{
			if (entry.changed && entry.total_size == 0)
			{
				entry.total_size = static_cast<std::uint32_t>(entry.bytes.size());
			}
			const std::size_t entry_bytes = entry_overhead + (entry.changed ? entry.bytes.size() : 0);
			if (!entry.changed || header_bytes + entry_bytes <= max_payload_size)
			{
				place(std::move(entry), entry_bytes);
				continue;
			}
			if (entry.total_size > max_cache_resource_bytes)
			{
				log::error("cache: resource {} is {} byte(s), past the {} byte resource limit - left out", entry.resource,
				           entry.total_size, max_cache_resource_bytes);
				continue;
			}
			// chunks, each alone in its response so no other resource's entry sits between them
			for (std::size_t offset = 0; offset < entry.bytes.size(); offset += chunk_capacity)
			{
				const std::size_t length = std::min(chunk_capacity, entry.bytes.size() - offset);
				cache_sync_response::entry chunk;
				chunk.resource = entry.resource;
				chunk.changed = true;
				chunk.server_hash = entry.server_hash;
				chunk.chunk_offset = static_cast<std::uint32_t>(entry.chunk_offset + offset);
				chunk.total_size = entry.total_size;
				chunk.bytes.assign(entry.bytes.begin() + static_cast<std::ptrdiff_t>(offset),
				                   entry.bytes.begin() + static_cast<std::ptrdiff_t>(offset + length));
				parts.emplace_back();
				parts.back().resources.push_back(std::move(chunk));
			}
			part_bytes = max_payload_size; // the next entry opens a fresh response
		}
		if (parts.empty())
		{
			parts.emplace_back(); // nothing to send: still answered, as before
		}
		return parts;
	}

	std::optional<cache_sync_response> cache_sync_response::deserialize(const message& received)
	{
		return read_checked_message<cache_sync_response>(received, [](payload_reader& reader, auto& response)
		{
			const std::size_t count = reader.read_u8();
			if (count > max_cache_resources)
			{
				return false; // more resources than exist: malformed
			}
			response.resources.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				cache_sync_response::entry entry;
				entry.resource = reader.read_u16();
				entry.changed = reader.read_u8() != 0;
				entry.server_hash = reader.read_u64();
				if (entry.changed)
				{
					entry.chunk_offset = reader.read_u32();
					entry.total_size = reader.read_u32();
					entry.bytes = reader.read_blob();
					const std::uint64_t chunk_end = static_cast<std::uint64_t>(entry.chunk_offset) + entry.bytes.size();
					if (entry.total_size > max_cache_resource_bytes || chunk_end > entry.total_size)
					{
						return false; // a chunk past its resource's end, or a resource past the limit: malformed
					}
				}
				response.resources.push_back(std::move(entry));
			}
			return true;
		});
	}

	message cache_update::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(resource);
		writer.write_u64(server_hash);
		writer.write_blob(bytes);
		return writer.take();
	}

	std::optional<cache_update> cache_update::deserialize(const message& received)
	{
		return read_message<cache_update>(received, [](payload_reader& reader, auto& update)
		{
			update.resource = reader.read_u16();
			update.server_hash = reader.read_u64();
			update.bytes = reader.read_blob();
		});
	}

	message cache_update_batch::serialize() const
	{
		payload_writer writer(id);
		require_cache_resource_count(updates.size(), "cache_update_batch");
		writer.write_u16(static_cast<std::uint16_t>(updates.size()));
		for (const cache_update& update : updates)
		{
			writer.write_u16(update.resource);
			writer.write_u64(update.server_hash);
			writer.write_blob(update.bytes);
		}
		return writer.take();
	}

	std::optional<cache_update_batch> cache_update_batch::deserialize(const message& received)
	{
		return read_checked_message<cache_update_batch>(received, [](payload_reader& reader, auto& batch)
		{
			const std::size_t count = reader.read_u16();
			if (count > max_cache_resources)
			{
				return false; // more resources than exist: malformed
			}
			batch.updates.reserve(count);
			for (std::size_t i = 0; i < count; ++i)
			{
				cache_update update;
				update.resource = reader.read_u16();
				update.server_hash = reader.read_u64();
				update.bytes = reader.read_blob();
				if (!reader.is_valid())
				{
					break; // a count past the payload's end: the batch is refused whole
				}
				batch.updates.push_back(std::move(update));
			}
			return true;
		});
	}

	message server_time_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(unix_seconds);
		writer.write_u32(client_token);
		return writer.take();
	}

	std::optional<server_time_response> server_time_response::deserialize(const message& received)
	{
		return read_message<server_time_response>(received, [](payload_reader& reader, auto& response)
		{
			response.unix_seconds = reader.read_u64();
			response.client_token = reader.read_u32();
		});
	}

	message world_clock::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(time_scaled);
		writer.write_u16(day_seconds);
		writer.write_u16(night_seconds);
		return writer.take();
	}

	std::optional<world_clock> world_clock::deserialize(const message& received)
	{
		return read_message<world_clock>(received, [](payload_reader& reader, auto& clock)
		{
			clock.time_scaled = reader.read_u16();
			clock.day_seconds = reader.read_u16();
			clock.night_seconds = reader.read_u16();
		});
	}

	message map_weather::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(map_name, map_name_size);
		writer.write_u8(clouds);
		writer.write_u8(weather);
		writer.write_u8(snow_depth); // HB-0905: appended, so an older client still reads the first fields
		writer.write_u8(snow_falls);
		return writer.take();
	}

	std::optional<map_weather> map_weather::deserialize(const message& received)
	{
		return read_message<map_weather>(received, [](payload_reader& reader, auto& weather)
		{
			weather.map_name = reader.read_fixed_string(map_name_size);
			weather.clouds = reader.read_u8();
			weather.weather = reader.read_u8();
			// HB-0905: appended; absent from an older server (both stay 0)
			if (reader.remaining() >= sizeof(std::uint8_t) + sizeof(std::uint8_t))
			{
				weather.snow_depth = reader.read_u8();
				weather.snow_falls = reader.read_u8();
			}
		});
	}

	message entity_appeared::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(kind));
		writer.write_u32(object_id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u8(direction);
		write_appearance(writer, look);
		writer.write_u16(display_id);
		writer.write_u16(creature_id);
		writer.write_u16(attack_delay_ms);
		writer.write_fixed_string(name, character_name_size);
		writer.write_u8(faction);
		writer.write_u8(engagement);
		writer.write_u8(protection);
		writer.write_i32(criminal_count);
		writer.write_u8(dead);
		write_worn(writer, worn); // the worn overlay set (players; empty for creatures)
		for (const subtitle_line& line : subtitles) // appended (HB-0395): the creature's script lines
		{
			write_subtitle_line(writer, line);
		}
		writer.write_u8(summon_flags); // appended last (HB-0401): its summoner
		writer.write_u32(summoner_id);
		writer.write_u8(pet_id); // appended (HB-0436): the pet identity
		writer.write_u8(pet_tier);
		writer.write_u8(pet_arrival); // appended (HB-0446): summoned this moment, or already out
		writer.write_fixed_string(summoner_name, character_name_size); // appended (HB-0430): the summon's owner
		writer.write_u32(summon_remaining_ms);
		writer.write_u8(worn_set_visual); // appended (HB-0465): the persistent set visual
		writer.write_u8(gm_mode);         // appended (HB-0479)
		write_worn_glow(writer, worn_glow); // appended (HB-0858)
		writer.write_u8(ability_aura);      // appended last (HB-0869)
		return writer.take();
	}

	std::optional<entity_appeared> entity_appeared::deserialize(const message& received)
	{
		return read_message<entity_appeared>(received, [](payload_reader& reader, auto& value)
		{
			value.kind = static_cast<entity_kind>(reader.read_u8());
			value.object_id = reader.read_u32();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			value.direction = reader.read_u8();
			read_appearance(reader, value.look);
			value.display_id = reader.read_u16();
			value.creature_id = reader.read_u16();
			value.attack_delay_ms = reader.read_u16();
			value.name = reader.read_fixed_string(character_name_size);
			value.faction = reader.read_u8();
			value.engagement = reader.read_u8();
			value.protection = reader.read_u8();
			value.criminal_count = reader.read_i32();
			value.dead = reader.read_u8();
			read_worn(reader, value.worn);
			for (subtitle_line& line : value.subtitles)
			{
				read_subtitle_line(reader, line);
			}
			value.summon_flags = reader.read_u8();
			value.summoner_id = reader.read_u32();
			value.pet_id = reader.read_u8();
			value.pet_tier = reader.read_u8();
			value.pet_arrival = reader.read_u8();
			value.summoner_name = reader.read_fixed_string(character_name_size);
			value.summon_remaining_ms = reader.read_u32();
			value.worn_set_visual = reader.read_u8();
			value.gm_mode = reader.read_u8();
			read_worn_glow(reader, value.worn_glow);
			value.ability_aura = reader.read_u8();
		});
	}

	message entity_gm_mode_changed::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u8(gm_mode);
		return writer.take();
	}

	std::optional<entity_gm_mode_changed> entity_gm_mode_changed::deserialize(const message& received)
	{
		return read_message<entity_gm_mode_changed>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.gm_mode = reader.read_u8();
		});
	}

	message entity_subtitle_changed::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u8(slot);
		write_subtitle_line(writer, line);
		return writer.take();
	}

	std::optional<entity_subtitle_changed> entity_subtitle_changed::deserialize(const message& received)
	{
		return read_message<entity_subtitle_changed>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.slot = reader.read_u8();
			read_subtitle_line(reader, value.line);
		});
	}

	message script_text::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(string_id);
		writer.write_u8(audience);
		return writer.take();
	}

	std::optional<script_text> script_text::deserialize(const message& received)
	{
		return read_message<script_text>(received, [](payload_reader& reader, auto& value)
		{
			value.string_id = reader.read_u16();
			value.audience = reader.read_u8();
		});
	}

	message entity_equipment_updated::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		write_worn(writer, worn);
		writer.write_u8(worn_set_visual); // appended (HB-0465)
		write_worn_glow(writer, worn_glow); // appended (HB-0858)
		writer.write_u8(ability_aura);      // appended last (HB-0869)
		return writer.take();
	}

	std::optional<entity_equipment_updated> entity_equipment_updated::deserialize(const message& received)
	{
		return read_message<entity_equipment_updated>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			read_worn(reader, value.worn);
			value.worn_set_visual = reader.read_u8();
			read_worn_glow(reader, value.worn_glow);
			value.ability_aura = reader.read_u8();
		});
	}

	message entity_moved::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u8(direction);
		writer.write_u8(running);
		return writer.take();
	}

	std::optional<entity_moved> entity_moved::deserialize(const message& received)
	{
		return read_message<entity_moved>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			value.direction = reader.read_u8();
			value.running = reader.read_u8();
		});
	}

	message entity_vanished::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u8(reason);
		return writer.take();
	}

	std::optional<entity_vanished> entity_vanished::deserialize(const message& received)
	{
		return read_message<entity_vanished>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.reason = reader.read_u8();
		});
	}

	message entity_stopped::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		return writer.take();
	}

	std::optional<entity_stopped> entity_stopped::deserialize(const message& received)
	{
		return read_message<entity_stopped>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
		});
	}

	std::size_t motion_entry::encode(std::array<std::uint8_t, max_motion_entry_size>& out) const
	{
		std::uint8_t op = static_cast<std::uint8_t>(static_cast<std::uint8_t>(kind) & motion_op_kind_mask);
		if (kind == motion_kind::step && running)
		{
			op |= motion_op_running_bit;
		}
		if (kind != motion_kind::stop)
		{
			op |= static_cast<std::uint8_t>((direction & motion_op_direction_mask) << motion_op_direction_shift);
		}
		std::size_t at = 0;
		out[at++] = op;
		for (std::size_t i = 0; i < sizeof(object_id); ++i)
		{
			out[at++] = static_cast<std::uint8_t>(object_id >> (i * units::bits_per_byte));
		}
		if (kind == motion_kind::step)
		{
			for (const std::int16_t tile : {x, y})
			{
				const auto raw = static_cast<std::uint16_t>(tile);
				out[at++] = static_cast<std::uint8_t>(raw);
				out[at++] = static_cast<std::uint8_t>(raw >> units::bits_per_byte);
			}
		}
		return at;
	}

	message entity_motion_bundle::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(entries.size(), max_motion_bundle_entries);
		writer.write_u8(static_cast<std::uint8_t>(count));
		std::array<std::uint8_t, max_motion_entry_size> bytes{};
		for (std::size_t i = 0; i < count; ++i)
		{
			const std::size_t size = entries[i].encode(bytes);
			for (std::size_t b = 0; b < size; ++b)
			{
				writer.write_u8(bytes[b]);
			}
		}
		return writer.take();
	}

	std::optional<entity_motion_bundle> entity_motion_bundle::deserialize(const message& received)
	{
		payload_reader reader(received.payload);
		if (static_cast<message_id>(reader.read_u16()) != id)
		{
			return std::nullopt;
		}
		const std::size_t count = reader.read_u8();
		if (!reader.is_valid() || count == 0 || count > max_motion_bundle_entries)
		{
			return std::nullopt;
		}
		entity_motion_bundle bundle;
		bundle.entries.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			const std::uint8_t op = reader.read_u8();
			const std::uint8_t kind = op & motion_op_kind_mask;
			if ((op & motion_op_reserved_mask) != 0 || kind == motion_kind_reserved)
			{
				return std::nullopt;
			}
			motion_entry entry;
			entry.kind = static_cast<motion_kind>(kind);
			entry.object_id = reader.read_u32();
			entry.direction = static_cast<std::uint8_t>((op >> motion_op_direction_shift) & motion_op_direction_mask);
			if (entry.kind == motion_kind::step)
			{
				entry.running = (op & motion_op_running_bit) != 0;
				entry.x = static_cast<std::int16_t>(reader.read_u16());
				entry.y = static_cast<std::int16_t>(reader.read_u16());
			}
			bundle.entries.push_back(entry);
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return std::nullopt; // short, or trailing bytes past the last entry
		}
		return bundle;
	}

	message attack_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(target_id);
		writer.write_u8(attack_type);
		writer.write_u8(stance);
		writer.write_u8(attack_modes);
		return writer.take();
	}

	std::optional<attack_request> attack_request::deserialize(const message& received)
	{
		return read_message<attack_request>(received, [](payload_reader& reader, auto& value)
		{
			value.target_id = reader.read_u32();
			value.attack_type = reader.read_u8();
			value.stance = reader.read_u8();
			value.attack_modes = reader.read_u8();
		});
	}

	message attack_event::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(attacker_id);
		writer.write_u32(target_id);
		writer.write_u8(attack_type);
		writer.write_u8(hit);
		writer.write_u8(killed);
		writer.write_u8(stance);
		writer.write_i32(damage);
		writer.write_u8(delivery);
		writer.write_u8(no_ammo ? 1 : 0);
		writer.write_u8(set_bonus); // appended (HB-0465)
		writer.write_u8(swing_slow_pct); // appended (HB-0775)
		writer.write_u8(swing_haste_pct); // appended (HB-0840)
		return writer.take();
	}

	std::optional<attack_event> attack_event::deserialize(const message& received)
	{
		return read_message<attack_event>(received, [](payload_reader& reader, auto& value)
		{
			value.attacker_id = reader.read_u32();
			value.target_id = reader.read_u32();
			value.attack_type = reader.read_u8();
			value.hit = reader.read_u8();
			value.killed = reader.read_u8();
			value.stance = reader.read_u8();
			value.damage = reader.read_i32();
			value.delivery = reader.read_u8();
			value.no_ammo = reader.read_u8() != 0;
			value.set_bonus = reader.read_u8();
			// HB-0775: appended; absent on an older server (stays 0, a full swing)
			if (reader.remaining() >= sizeof(std::uint8_t))
			{
				value.swing_slow_pct = reader.read_u8();
			}
			// HB-0840: appended; absent on an older server (stays 0, no haste)
			if (reader.remaining() >= sizeof(std::uint8_t))
			{
				value.swing_haste_pct = reader.read_u8();
			}
		});
	}

	message ranged_impact::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(attacker_id);
		writer.write_u32(target_id);
		writer.write_u8(attack_type);
		writer.write_u8(hit);
		writer.write_u8(killed);
		writer.write_i32(damage);
		return writer.take();
	}

	std::optional<ranged_impact> ranged_impact::deserialize(const message& received)
	{
		return read_message<ranged_impact>(received, [](payload_reader& reader, auto& value)
		{
			value.attacker_id = reader.read_u32();
			value.target_id = reader.read_u32();
			value.attack_type = reader.read_u8();
			value.hit = reader.read_u8();
			value.killed = reader.read_u8();
			value.damage = reader.read_i32();
		});
	}

	std::array<std::uint8_t, swing_resolution_entry_size> swing_resolution::encode() const
	{
		std::array<std::uint8_t, swing_resolution_entry_size> out{};
		std::size_t at = 0;
		const auto put = [&out, &at](std::uint32_t value, std::size_t bytes)
		{
			for (std::size_t i = 0; i < bytes; ++i)
			{
				out[at++] = static_cast<std::uint8_t>(value >> (i * units::bits_per_byte));
			}
		};
		put(attacker_id, sizeof(std::uint32_t));
		put(target_id, sizeof(std::uint32_t));
		put(static_cast<std::uint8_t>(outcome), sizeof(std::uint8_t));
		put(attack_type, sizeof(std::uint8_t));
		put(static_cast<std::uint32_t>(damage), sizeof(std::int32_t));
		put(killed, sizeof(std::uint8_t));
		return out;
	}

	message swing_resolutions::serialize() const
	{
		payload_writer writer(id);
		const std::size_t count = std::min(entries.size(), max_swing_resolution_entries);
		writer.write_u8(static_cast<std::uint8_t>(count));
		for (std::size_t i = 0; i < count; ++i)
		{
			for (const std::uint8_t byte : entries[i].encode())
			{
				writer.write_u8(byte);
			}
		}
		return writer.take();
	}

	std::optional<swing_resolutions> swing_resolutions::deserialize(const message& received)
	{
		payload_reader reader(received.payload);
		if (static_cast<message_id>(reader.read_u16()) != id)
		{
			return std::nullopt;
		}
		const std::size_t count = reader.read_u8();
		if (!reader.is_valid() || count == 0 || count > max_swing_resolution_entries)
		{
			return std::nullopt;
		}
		swing_resolutions bundle;
		bundle.entries.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			swing_resolution entry;
			entry.attacker_id = reader.read_u32();
			entry.target_id = reader.read_u32();
			const std::uint8_t outcome = reader.read_u8();
			if (outcome > swing_outcome_last)
			{
				return std::nullopt;
			}
			entry.outcome = static_cast<swing_outcome>(outcome);
			entry.attack_type = reader.read_u8();
			entry.damage = reader.read_i32();
			entry.killed = reader.read_u8();
			bundle.entries.push_back(entry);
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return std::nullopt; // short, or trailing bytes past the last entry
		}
		return bundle;
	}

	message entity_hp::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_i32(hp);
		writer.write_i32(max_hp);
		return writer.take();
	}

	std::optional<entity_hp> entity_hp::deserialize(const message& received)
	{
		return read_message<entity_hp>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.hp = reader.read_i32();
			value.max_hp = reader.read_i32();
		});
	}

	message entity_experience::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u16(level);
		writer.write_u64(experience);
		writer.write_u64(experience_next);
		writer.write_i32(hp);
		writer.write_i32(max_hp);
		writer.write_i32(mp);
		writer.write_i32(max_mp);
		writer.write_i32(sp);
		writer.write_i32(max_sp);
		writer.write_u32(experience_gained); // appended (HB-0789)
		return writer.take();
	}

	std::optional<entity_experience> entity_experience::deserialize(const message& received)
	{
		return read_message<entity_experience>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.level = reader.read_u16();
			value.experience = reader.read_u64();
			value.experience_next = reader.read_u64();
			value.hp = reader.read_i32();
			value.max_hp = reader.read_i32();
			value.mp = reader.read_i32();
			value.max_mp = reader.read_i32();
			value.sp = reader.read_i32();
			value.max_sp = reader.read_i32();
			// HB-0789: appended; absent on an older server (stays 0, not a gain)
			if (reader.remaining() >= sizeof(std::uint32_t))
			{
				value.experience_gained = reader.read_u32();
			}
		});
	}

	message vitals_update::serialize() const
	{
		payload_writer writer(id);
		writer.write_i32(mp);
		writer.write_i32(max_mp);
		writer.write_i32(sp);
		writer.write_i32(max_sp);
		writer.write_i32(hunger);
		writer.write_i32(max_hunger);
		writer.write_u8(critical_strikes); // appended (HB-0424)
		writer.write_u8(max_critical_strikes);
		return writer.take();
	}

	std::optional<vitals_update> vitals_update::deserialize(const message& received)
	{
		return read_message<vitals_update>(received, [](payload_reader& reader, auto& value)
		{
			value.mp = reader.read_i32();
			value.max_mp = reader.read_i32();
			value.sp = reader.read_i32();
			value.max_sp = reader.read_i32();
			value.hunger = reader.read_i32();
			value.max_hunger = reader.read_i32();
			value.critical_strikes = reader.read_u8();
			value.max_critical_strikes = reader.read_u8();
		});
	}

	message ground_item_appeared::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(ground_instance_id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u16(z);
		writer.write_u32(item_id);
		writer.write_u32(owner_id);
		writer.write_u64(owner_protect_until);
		writer.write_u32(quantity);
		writer.write_u16(color_id);
		writer.write_u8(fresh);
		writer.write_u16(affix_id); // appended (HB-0840)
		return writer.take();
	}

	std::optional<ground_item_appeared> ground_item_appeared::deserialize(const message& received)
	{
		return read_message<ground_item_appeared>(received, [](payload_reader& reader, auto& value)
		{
			value.ground_instance_id = reader.read_u32();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			value.z = reader.read_u16();
			value.item_id = reader.read_u32();
			value.owner_id = reader.read_u32();
			value.owner_protect_until = reader.read_u64();
			value.quantity = reader.read_u32();
			value.color_id = reader.read_u16();
			value.fresh = reader.read_u8();
			// HB-0840: appended; absent on an older server (stays 0, no affix)
			if (reader.remaining() >= sizeof(std::uint16_t))
			{
				value.affix_id = reader.read_u16();
			}
		});
	}

	message ground_item_vanished::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(ground_instance_id);
		return writer.take();
	}

	std::optional<ground_item_vanished> ground_item_vanished::deserialize(const message& received)
	{
		return read_message<ground_item_vanished>(received, [](payload_reader& reader, auto& value)
		{
			value.ground_instance_id = reader.read_u32();
		});
	}

	message pickup_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(ground_instance_id);
		return writer.take();
	}

	std::optional<pickup_request> pickup_request::deserialize(const message& received)
	{
		return read_message<pickup_request>(received, [](payload_reader& reader, auto& value)
		{
			value.ground_instance_id = reader.read_u32();
		});
	}

	message drop_item_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(row_id);
		writer.write_u32(quantity);
		return writer.take();
	}

	std::optional<drop_item_request> drop_item_request::deserialize(const message& received)
	{
		return read_message<drop_item_request>(received, [](payload_reader& reader, auto& value)
		{
			value.row_id = reader.read_u64();
			value.quantity = reader.read_u32();
		});
	}

	message action_notice::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(code);
		writer.write_u32(subject_item_id);
		writer.write_u16(required_value); // appended (HB-0775)
		return writer.take();
	}

	std::optional<action_notice> action_notice::deserialize(const message& received)
	{
		return read_message<action_notice>(received, [](payload_reader& reader, auto& value)
		{
			value.code = reader.read_u16();
			value.subject_item_id = reader.read_u32();
			// HB-0775: appended; absent on an older server (stays 0, none)
			if (reader.remaining() >= sizeof(std::uint16_t))
			{
				value.required_value = reader.read_u16();
			}
		});
	}

	message inventory_update::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(slot_limit);
		writer.write_u16(slots_used);
		// the caller checked fits(); every row is written, so an oversize snapshot fails at the frame, never quietly
		writer.write_u16(static_cast<std::uint16_t>(items.size()));
		for (const inventory_item& item : items)
		{
			write_inventory_item(writer, item);
		}
		return writer.take();
	}

	std::optional<inventory_update> inventory_update::deserialize(const message& received)
	{
		bool within_bound = true;
		std::optional<inventory_update> update =
			read_message<inventory_update>(received, [&within_bound](payload_reader& reader, auto& value)
		{
			value.slot_limit = reader.read_u16();
			value.slots_used = reader.read_u16();
			const std::size_t count = reader.read_u16();
			if (count > max_inventory_items)
			{
				within_bound = false; // refused, never clamped
				return;
			}
			value.items.reserve(count);
			for (std::size_t i = 0; i < count && reader.is_valid(); ++i)
			{
				inventory_item item;
				read_inventory_item(reader, item);
				value.items.push_back(item);
			}
		});
		if (!within_bound)
		{
			return std::nullopt;
		}
		return update;
	}

	message item_durability_update::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(static_cast<std::uint16_t>(items.size()));
		for (const item_durability_entry& entry : items)
		{
			writer.write_u64(entry.row_id);
			writer.write_u16(entry.current_durability);
		}
		return writer.take();
	}

	std::optional<item_durability_update> item_durability_update::deserialize(const message& received)
	{
		payload_reader reader(received.payload);
		if (static_cast<message_id>(reader.read_u16()) != id)
		{
			return std::nullopt;
		}
		const std::size_t count = reader.read_u16();
		if (count > max_item_durability_entries)
		{
			return std::nullopt; // refused, never clamped
		}
		item_durability_update value;
		value.items.reserve(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			item_durability_entry entry;
			entry.row_id = reader.read_u64();
			entry.current_durability = reader.read_u16();
			value.items.push_back(entry);
		}
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return std::nullopt;
		}
		return value;
	}

	message inventory_move_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(row_id);
		writer.write_u16(static_cast<std::uint16_t>(pos_x));
		writer.write_u16(static_cast<std::uint16_t>(pos_y));
		writer.write_u16(pos_z);
		return writer.take();
	}

	std::optional<inventory_move_request> inventory_move_request::deserialize(const message& received)
	{
		return read_message<inventory_move_request>(received, [](payload_reader& reader, auto& value)
		{
			value.row_id = reader.read_u64();
			value.pos_x = static_cast<std::int16_t>(reader.read_u16());
			value.pos_y = static_cast<std::int16_t>(reader.read_u16());
			value.pos_z = reader.read_u16();
		});
	}

	message equip_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(row_id);
		writer.write_u8(target_slot);
		return writer.take();
	}

	std::optional<equip_request> equip_request::deserialize(const message& received)
	{
		return read_message<equip_request>(received, [](payload_reader& reader, auto& value)
		{
			value.row_id = reader.read_u64();
			value.target_slot = reader.read_u8();
		});
	}

	message unequip_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(row_id);
		return writer.take();
	}

	std::optional<unequip_request> unequip_request::deserialize(const message& received)
	{
		return read_message<unequip_request>(received, [](payload_reader& reader, auto& value)
		{ value.row_id = reader.read_u64(); });
	}

	message use_item_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(row_id);
		return writer.take();
	}

	std::optional<use_item_request> use_item_request::deserialize(const message& received)
	{
		return read_message<use_item_request>(received, [](payload_reader& reader, auto& value)
		{ value.row_id = reader.read_u64(); });
	}

	message use_item_on_item_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u64(tool_row_id);
		writer.write_u64(target_row_id);
		return writer.take();
	}

	std::optional<use_item_on_item_request> use_item_on_item_request::deserialize(const message& received)
	{
		payload_reader reader(received.payload);
		if (static_cast<message_id>(reader.read_u16()) != id)
		{
			return std::nullopt;
		}
		use_item_on_item_request value;
		value.tool_row_id = reader.read_u64();
		value.target_row_id = reader.read_u64();
		if (!reader.is_valid() || reader.remaining() != 0)
		{
			return std::nullopt; // short, or trailing bytes past target_row_id
		}
		return value;
	}

	message creature_spawn_region::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(static_cast<std::uint16_t>(anchor_x));
		writer.write_u16(static_cast<std::uint16_t>(anchor_y));
		writer.write_u16(static_cast<std::uint16_t>(rect_x));
		writer.write_u16(static_cast<std::uint16_t>(rect_y));
		writer.write_u16(static_cast<std::uint16_t>(rect_w));
		writer.write_u16(static_cast<std::uint16_t>(rect_h));
		return writer.take();
	}

	std::optional<creature_spawn_region> creature_spawn_region::deserialize(const message& received)
	{
		return read_message<creature_spawn_region>(received, [](payload_reader& reader, auto& value)
		{
			value.anchor_x = static_cast<std::int16_t>(reader.read_u16());
			value.anchor_y = static_cast<std::int16_t>(reader.read_u16());
			value.rect_x = static_cast<std::int16_t>(reader.read_u16());
			value.rect_y = static_cast<std::int16_t>(reader.read_u16());
			value.rect_w = static_cast<std::int16_t>(reader.read_u16());
			value.rect_h = static_cast<std::int16_t>(reader.read_u16());
		});
	}

	message object_appeared::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u16(display_id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u32(gameobject_id);
		writer.write_u8(felled);
		return writer.take();
	}

	std::optional<object_appeared> object_appeared::deserialize(const message& received)
	{
		return read_message<object_appeared>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.display_id = reader.read_u16();
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			value.gameobject_id = reader.read_u32();
			value.felled = reader.read_u8();
		});
	}

	message object_vanished::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		return writer.take();
	}

	std::optional<object_vanished> object_vanished::deserialize(const message& received)
	{
		return read_message<object_vanished>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
		});
	}

	message object_interact_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		return writer.take();
	}

	std::optional<object_interact_request> object_interact_request::deserialize(const message& received)
	{
		return read_message<object_interact_request>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
		});
	}

	message object_dialog_open::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u8(dialog_kind);
		return writer.take();
	}

	std::optional<object_dialog_open> object_dialog_open::deserialize(const message& received)
	{
		return read_message<object_dialog_open>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.dialog_kind = reader.read_u8();
		});
	}

	message object_dialog_close_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		return writer.take();
	}

	std::optional<object_dialog_close_request> object_dialog_close_request::deserialize(const message& received)
	{
		return read_message<object_dialog_close_request>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
		});
	}

	message object_dialog_end::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(object_id);
		writer.write_u8(reason);
		return writer.take();
	}

	std::optional<object_dialog_end> object_dialog_end::deserialize(const message& received)
	{
		return read_message<object_dialog_end>(received, [](payload_reader& reader, auto& value)
		{
			value.object_id = reader.read_u32();
			value.reason = reader.read_u8();
		});
	}

	message world_warp::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(map_name, map_name_size);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		writer.write_u8(direction);
		writer.write_u8(damage_allowed);
		writer.write_fixed_string(layout_name, map_name_size); // appended (HB-0752)
		writer.write_u32(map_id); // appended (HB-0757)
		return writer.take();
	}

	std::optional<world_warp> world_warp::deserialize(const message& received)
	{
		return read_message<world_warp>(received, [](payload_reader& reader, auto& value)
		{
			value.map_name = reader.read_fixed_string(map_name_size);
			value.x = static_cast<std::int16_t>(reader.read_u16());
			value.y = static_cast<std::int16_t>(reader.read_u16());
			value.direction = reader.read_u8();
			value.damage_allowed = reader.read_u8();
			if (reader.remaining() >= map_name_size)
			{
				value.layout_name = reader.read_fixed_string(map_name_size);
			}
			if (reader.remaining() >= sizeof(std::uint32_t))
			{
				value.map_id = reader.read_u32(); // HB-0757
			}
		});
	}

	message teleport_tile_appeared::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		return writer.take();
	}

	std::optional<teleport_tile_appeared> teleport_tile_appeared::deserialize(const message& received)
	{
		return read_message<teleport_tile_appeared>(received, read_tile_position<teleport_tile_appeared>);
	}

	message teleport_tile_vanished::serialize() const
	{
		payload_writer writer(id);
		writer.write_u16(static_cast<std::uint16_t>(x));
		writer.write_u16(static_cast<std::uint16_t>(y));
		return writer.take();
	}

	std::optional<teleport_tile_vanished> teleport_tile_vanished::deserialize(const message& received)
	{
		return read_message<teleport_tile_vanished>(received, read_tile_position<teleport_tile_vanished>);
	}

	//============================================================================
	// login <-> world server channel
	//============================================================================

	message preload_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(ticket, ticket_hex_size);
		writer.write_u64(account_id);
		writer.write_u64(character_id);
		writer.write_fixed_string(character_name, character_name_size);
		writer.write_u64(connection_id);
		writer.write_u8(force_logout ? preload_flag_force_logout : 0);
		return writer.take();
	}

	std::optional<preload_request> preload_request::deserialize(const message& received)
	{
		return read_checked_message<preload_request>(received, [](payload_reader& reader, auto& request)
		{
			request.ticket = reader.read_fixed_string(ticket_hex_size);
			request.account_id = reader.read_u64();
			request.character_id = reader.read_u64();
			request.character_name = reader.read_fixed_string(character_name_size);
			request.connection_id = reader.read_u64();
			const std::uint8_t flags = reader.read_u8();
			request.force_logout = (flags & preload_flag_force_logout) != 0;
			return (flags & ~preload_flags_known) == 0;
		});
	}

	message preload_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(ticket, ticket_hex_size);
		writer.write_u8(static_cast<std::uint8_t>(result));
		if (result == preload_result::already_in_game)
		{
			writer.write_fixed_string(in_use_character, character_name_size);
		}
		return writer.take();
	}

	std::optional<preload_response> preload_response::deserialize(const message& received)
	{
		return read_message<preload_response>(received, [](payload_reader& reader, auto& response)
		{
			response.ticket = reader.read_fixed_string(ticket_hex_size);
			response.result = static_cast<preload_result>(reader.read_u8());
			if (response.result == preload_result::already_in_game)
			{
				response.in_use_character = reader.read_fixed_string(character_name_size);
			}
		});
	}

	message preload_cancel::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(ticket, ticket_hex_size);
		return writer.take();
	}

	std::optional<preload_cancel> preload_cancel::deserialize(const message& received)
	{
		return read_message<preload_cancel>(received, [](payload_reader& reader, auto& request)
		{
			request.ticket = reader.read_fixed_string(ticket_hex_size);
		});
	}

	message character_presence_request::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(query_id);
		writer.write_u64(account_id);
		writer.write_u64(character_id);
		return writer.take();
	}

	std::optional<character_presence_request> character_presence_request::deserialize(const message& received)
	{
		return read_message<character_presence_request>(received, [](payload_reader& reader, auto& request)
		{
			request.query_id = reader.read_u32();
			request.account_id = reader.read_u64();
			request.character_id = reader.read_u64();
		});
	}

	message character_presence_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u32(query_id);
		writer.write_u8(static_cast<std::uint8_t>(presence));
		return writer.take();
	}

	std::optional<character_presence_response> character_presence_response::deserialize(const message& received)
	{
		return read_message<character_presence_response>(received, [](payload_reader& reader, auto& response)
		{
			response.query_id = reader.read_u32();
			response.presence = static_cast<character_presence>(reader.read_u8());
		});
	}

	bool is_schema_library_hash(std::string_view text)
	{
		return text.size() == schema_library_hash_size &&
		       std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
	}

	bool schema_library_hashes_agree(std::string_view ours, std::string_view theirs)
	{
		return is_schema_library_hash(ours) && is_schema_library_hash(theirs) && ours == theirs;
	}

	message interserver_hello::serialize() const
	{
		payload_writer writer(id);
		writer.write_fixed_string(schema_hash, schema_library_hash_size);
		write_build_token(writer, build);
		return writer.take();
	}

	std::optional<interserver_hello> interserver_hello::deserialize(const message& received)
	{
		return read_message<interserver_hello>(received, [](payload_reader& reader, auto& hello)
		{
			hello.schema_hash = reader.read_fixed_string(schema_library_hash_size);
			hello.build = read_build_token_required(reader);
		});
	}

	message interserver_hello_response::serialize() const
	{
		payload_writer writer(id);
		writer.write_u8(static_cast<std::uint8_t>(verdict));
		writer.write_fixed_string(schema_hash, schema_library_hash_size);
		write_build_token(writer, build);
		return writer.take();
	}

	std::optional<interserver_hello_response> interserver_hello_response::deserialize(const message& received)
	{
		return read_message<interserver_hello_response>(received, [](payload_reader& reader, auto& response)
		{
			response.verdict = static_cast<interserver_verdict>(reader.read_u8());
			response.schema_hash = reader.read_fixed_string(schema_library_hash_size);
			response.build = read_build_token_required(reader);
		});
	}

	interserver_hello_response answer_interserver_hello(const interserver_hello& hello, std::string_view world_hash,
	                                                    const build_check& login_check,
	                                                    const client_build_token& world_token)
	{
		interserver_hello_response response;
		response.schema_hash = std::string(world_hash);
		if (!schema_library_hashes_agree(world_hash, hello.schema_hash))
		{
			response.verdict = interserver_verdict::refused_schema_mismatch;
		}
		else if (!login_check.admitted())
		{
			// no clock retry between the servers: a window refusal is a build refusal here
			response.verdict = interserver_verdict::refused_build_mismatch;
		}
		else
		{
			response.verdict = interserver_verdict::accepted;
			response.build = world_token; // only an admitted peer gets the world's proof; a refusal's stays zero
		}
		return response;
	}

	bool interserver_hello_accepted(const interserver_hello_response& response, std::string_view login_hash,
	                                const build_check& world_check)
	{
		return response.verdict == interserver_verdict::accepted &&
		       schema_library_hashes_agree(login_hash, response.schema_hash) && world_check.admitted();
	}

	std::string printable_schema_hash(std::string_view text)
	{
		if (is_schema_library_hash(text))
		{
			return std::string(text);
		}
		return std::format("(malformed, {} byte(s))", text.size());
	}

} // namespace hb::shared::net
