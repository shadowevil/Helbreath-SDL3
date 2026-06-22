#include "shared/net/protocol.h"

#include <algorithm>
#include <cstring>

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
	m_bytes.push_back(static_cast<std::uint8_t>(value >> 8));
}

void payload_writer::write_u32(std::uint32_t value)
{
	write_u16(static_cast<std::uint16_t>(value & 0xffff));
	write_u16(static_cast<std::uint16_t>(value >> 16));
}

void payload_writer::write_i32(std::int32_t value)
{
	write_u32(static_cast<std::uint32_t>(value));
}

void payload_writer::write_u64(std::uint64_t value)
{
	write_u32(static_cast<std::uint32_t>(value & 0xffffffffu));
	write_u32(static_cast<std::uint32_t>(value >> 32));
}

void payload_writer::write_fixed_string(std::string_view text, std::size_t field_size)
{
	const std::size_t copied = std::min(text.size(), field_size);
	m_bytes.insert(m_bytes.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(copied));
	m_bytes.insert(m_bytes.end(), field_size - copied, 0);
}

message payload_writer::take(delivery_class delivery)
{
	message out;
	out.delivery = delivery;
	out.payload = std::move(m_bytes);
	return out;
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
	return static_cast<std::uint16_t>(low | (high << 8));
}

std::uint32_t payload_reader::read_u32()
{
	const std::uint32_t low = read_u16();
	const std::uint32_t high = read_u16();
	return low | (high << 16);
}

std::int32_t payload_reader::read_i32()
{
	return static_cast<std::int32_t>(read_u32());
}

std::uint64_t payload_reader::read_u64()
{
	const std::uint64_t low = read_u32();
	const std::uint64_t high = read_u32();
	return low | (high << 32);
}

std::string payload_reader::read_fixed_string(std::size_t field_size)
{
	if (m_position + field_size > m_payload.size())
	{
		m_valid = false;
		return {};
	}
	const auto* begin = reinterpret_cast<const char*>(m_payload.data() + m_position);
	m_position += field_size;
	const std::size_t length = ::strnlen(begin, field_size);
	return std::string(begin, length);
}

std::optional<message_id> peek_message_id(const message& received)
{
	if (received.payload.size() < 2)
	{
		return std::nullopt;
	}
	return static_cast<message_id>(received.payload[0] | (received.payload[1] << 8));
}

namespace
{

// The shared deserialize frame every message uses: the id check up front, the
// caller's field reads in the middle, the validity check at the end. Field order
// stays visible at each call site, declared once per message instead of twice.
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
		characters.push_back(std::move(entry));
	}
	return characters;
}

} // namespace

//============================================================================
// account creation
//============================================================================

message account_create_request::serialize() const
{
	payload_writer writer(id);
	writer.write_fixed_string(name, account_name_size);
	writer.write_fixed_string(password, account_password_size);
	writer.write_fixed_string(email, account_email_size);
	return writer.take();
}

std::optional<account_create_request> account_create_request::deserialize(const message& received)
{
	return read_message<account_create_request>(received, [](payload_reader& reader, auto& request)
	{
		request.name = reader.read_fixed_string(account_name_size);
		request.password = reader.read_fixed_string(account_password_size);
		request.email = reader.read_fixed_string(account_email_size);
	});
}

message account_create_response::serialize() const
{
	payload_writer writer(id);
	writer.write_u8(static_cast<std::uint8_t>(result));
	return writer.take();
}

std::optional<account_create_response> account_create_response::deserialize(const message& received)
{
	return read_message<account_create_response>(received, [](payload_reader& reader, auto& response)
	{
		response.result = static_cast<account_create_result>(reader.read_u8());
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
	return writer.take();
}

std::optional<login_request> login_request::deserialize(const message& received)
{
	return read_message<login_request>(received, [](payload_reader& reader, auto& request)
	{
		request.name = reader.read_fixed_string(account_name_size);
		request.password = reader.read_fixed_string(account_password_size);
	});
}

message login_response::serialize() const
{
	payload_writer writer(id);
	writer.write_u8(static_cast<std::uint8_t>(result));
	write_character_list(writer, characters);
	return writer.take();
}

std::optional<login_response> login_response::deserialize(const message& received)
{
	return read_message<login_response>(received, [](payload_reader& reader, auto& response)
	{
		response.result = static_cast<login_result>(reader.read_u8());
		response.characters = read_character_list(reader);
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
	});
}

message character_create_response::serialize() const
{
	payload_writer writer(id);
	writer.write_u8(static_cast<std::uint8_t>(result));
	write_character_list(writer, characters);
	return writer.take();
}

std::optional<character_create_response>
character_create_response::deserialize(const message& received)
{
	return read_message<character_create_response>(received, [](payload_reader& reader, auto& response)
	{
		response.result = static_cast<character_create_result>(reader.read_u8());
		response.characters = read_character_list(reader);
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
	return writer.take();
}

std::optional<change_password_request> change_password_request::deserialize(const message& received)
{
	return read_message<change_password_request>(received, [](payload_reader& reader, auto& request)
	{
		request.account = reader.read_fixed_string(account_name_size);
		request.old_password = reader.read_fixed_string(account_password_size);
		request.new_password = reader.read_fixed_string(account_password_size);
	});
}

message change_password_response::serialize() const
{
	payload_writer writer(id);
	writer.write_u8(static_cast<std::uint8_t>(result));
	return writer.take();
}

std::optional<change_password_response>
change_password_response::deserialize(const message& received)
{
	return read_message<change_password_response>(received, [](payload_reader& reader, auto& response)
	{
		response.result = static_cast<change_password_result>(reader.read_u8());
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
	return writer.take();
}

std::optional<delete_character_request> delete_character_request::deserialize(const message& received)
{
	return read_message<delete_character_request>(received, [](payload_reader& reader, auto& request)
	{
		request.account = reader.read_fixed_string(account_name_size);
		request.password = reader.read_fixed_string(account_password_size);
		request.name = reader.read_fixed_string(character_name_size);
	});
}

message delete_character_response::serialize() const
{
	payload_writer writer(id);
	writer.write_u8(static_cast<std::uint8_t>(result));
	write_character_list(writer, characters);
	return writer.take();
}

std::optional<delete_character_response>
delete_character_response::deserialize(const message& received)
{
	return read_message<delete_character_response>(received, [](payload_reader& reader, auto& response)
	{
		response.result = static_cast<delete_character_result>(reader.read_u8());
		response.characters = read_character_list(reader);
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
	return writer.take();
}

std::optional<enter_game_request> enter_game_request::deserialize(const message& received)
{
	return read_message<enter_game_request>(received, [](payload_reader& reader, auto& request)
	{
		request.account = reader.read_fixed_string(account_name_size);
		request.password = reader.read_fixed_string(account_password_size);
		request.character = reader.read_fixed_string(character_name_size);
	});
}

message enter_game_response::serialize() const
{
	payload_writer writer(id);
	writer.write_u8(static_cast<std::uint8_t>(result));
	writer.write_fixed_string(world_host, host_name_size);
	writer.write_u16(world_port);
	writer.write_fixed_string(ticket, ticket_hex_size);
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
	return writer.take();
}

std::optional<world_enter_request> world_enter_request::deserialize(const message& received)
{
	return read_message<world_enter_request>(received, [](payload_reader& reader, auto& request)
	{
		request.character = reader.read_fixed_string(character_name_size);
		request.ticket = reader.read_fixed_string(ticket_hex_size);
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
	writer.write_i32(hp);
	writer.write_i32(max_hp);
	writer.write_i32(mp);
	writer.write_i32(max_mp);
	writer.write_i32(sp);
	writer.write_i32(max_sp);
	writer.write_i32(hunger);
	writer.write_i32(max_hunger);
	writer.write_i32(attack_swing_ms);
	writer.write_i32(crit_attack_range);
	writer.write_u8(faction);
	writer.write_u8(engagement);
	writer.write_i32(criminal_count);
	writer.write_u8(damage_allowed);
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
		response.hp = reader.read_i32();
		response.max_hp = reader.read_i32();
		response.mp = reader.read_i32();
		response.max_mp = reader.read_i32();
		response.sp = reader.read_i32();
		response.max_sp = reader.read_i32();
		response.hunger = reader.read_i32();
		response.max_hunger = reader.read_i32();
		response.attack_swing_ms = reader.read_i32();
		response.crit_attack_range = reader.read_i32();
		response.faction = reader.read_u8();
		response.engagement = reader.read_u8();
		response.criminal_count = reader.read_i32();
		response.damage_allowed = reader.read_u8();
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
	writer.write_u16(attack_delay_ms);
	writer.write_fixed_string(name, character_name_size);
	writer.write_u8(faction);
	writer.write_u8(engagement);
	writer.write_u8(invulnerable);
	writer.write_i32(criminal_count);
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
		value.attack_delay_ms = reader.read_u16();
		value.name = reader.read_fixed_string(character_name_size);
		value.faction = reader.read_u8();
		value.engagement = reader.read_u8();
		value.invulnerable = reader.read_u8();
		value.criminal_count = reader.read_i32();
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
	return writer.take();
}

std::optional<entity_vanished> entity_vanished::deserialize(const message& received)
{
	return read_message<entity_vanished>(received, [](payload_reader& reader, auto& value)
	{
		value.object_id = reader.read_u32();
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

message attack_request::serialize() const
{
	payload_writer writer(id);
	writer.write_u32(target_id);
	writer.write_u8(attack_type);
	writer.write_u8(stance);
	writer.write_u8(ctrl_attack);
	return writer.take();
}

std::optional<attack_request> attack_request::deserialize(const message& received)
{
	return read_message<attack_request>(received, [](payload_reader& reader, auto& value)
	{
		value.target_id = reader.read_u32();
		value.attack_type = reader.read_u8();
		value.stance = reader.read_u8();
		value.ctrl_attack = reader.read_u8();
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
	writer.write_i32(damage);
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
		value.damage = reader.read_i32();
	});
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

message ground_item_appeared::serialize() const
{
	payload_writer writer(id);
	writer.write_u32(ground_instance_id);
	writer.write_u16(static_cast<std::uint16_t>(x));
	writer.write_u16(static_cast<std::uint16_t>(y));
	writer.write_u16(item_display_id);
	writer.write_u32(owner_id);
	writer.write_u16(quantity);
	return writer.take();
}

std::optional<ground_item_appeared> ground_item_appeared::deserialize(const message& received)
{
	return read_message<ground_item_appeared>(received, [](payload_reader& reader, auto& value)
	{
		value.ground_instance_id = reader.read_u32();
		value.x = static_cast<std::int16_t>(reader.read_u16());
		value.y = static_cast<std::int16_t>(reader.read_u16());
		value.item_display_id = reader.read_u16();
		value.owner_id = reader.read_u32();
		value.quantity = reader.read_u16();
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

message world_warp::serialize() const
{
	payload_writer writer(id);
	writer.write_fixed_string(map_name, map_name_size);
	writer.write_u16(static_cast<std::uint16_t>(x));
	writer.write_u16(static_cast<std::uint16_t>(y));
	writer.write_u8(direction);
	writer.write_u8(damage_allowed);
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
	return read_message<teleport_tile_appeared>(received, [](payload_reader& reader, auto& value)
	{
		value.x = static_cast<std::int16_t>(reader.read_u16());
		value.y = static_cast<std::int16_t>(reader.read_u16());
	});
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
	return read_message<teleport_tile_vanished>(received, [](payload_reader& reader, auto& value)
	{
		value.x = static_cast<std::int16_t>(reader.read_u16());
		value.y = static_cast<std::int16_t>(reader.read_u16());
	});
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
	return writer.take();
}

std::optional<preload_request> preload_request::deserialize(const message& received)
{
	return read_message<preload_request>(received, [](payload_reader& reader, auto& request)
	{
		request.ticket = reader.read_fixed_string(ticket_hex_size);
		request.account_id = reader.read_u64();
		request.character_id = reader.read_u64();
		request.character_name = reader.read_fixed_string(character_name_size);
	});
}

message preload_response::serialize() const
{
	payload_writer writer(id);
	writer.write_fixed_string(ticket, ticket_hex_size);
	writer.write_u8(static_cast<std::uint8_t>(result));
	return writer.take();
}

std::optional<preload_response> preload_response::deserialize(const message& received)
{
	return read_message<preload_response>(received, [](payload_reader& reader, auto& response)
	{
		response.ticket = reader.read_fixed_string(ticket_hex_size);
		response.result = static_cast<preload_result>(reader.read_u8());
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

} // namespace hb::shared::net
