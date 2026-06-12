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
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	account_create_request request;
	request.name = reader.read_fixed_string(account_name_size);
	request.password = reader.read_fixed_string(account_password_size);
	request.email = reader.read_fixed_string(account_email_size);
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return request;
}

message account_create_response::serialize() const
{
	payload_writer writer(id);
	writer.write_u8(static_cast<std::uint8_t>(result));
	return writer.take();
}

std::optional<account_create_response> account_create_response::deserialize(const message& received)
{
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	account_create_response response;
	response.result = static_cast<account_create_result>(reader.read_u8());
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return response;
}

//============================================================================
// login and the character list
//============================================================================

namespace
{

void write_character_list(payload_writer& writer, const std::vector<character_summary>& characters)
{
	const std::size_t count = std::min(characters.size(), character_slot_count);
	writer.write_u8(static_cast<std::uint8_t>(count));
	for (std::size_t i = 0; i < count; ++i)
	{
		const character_summary& entry = characters[i];
		writer.write_fixed_string(entry.name, character_name_size);
		writer.write_u8(entry.look.sex);
		writer.write_u8(entry.look.skin);
		writer.write_u8(entry.look.hair_style);
		writer.write_u8(entry.look.hair_color);
		writer.write_u8(entry.look.underwear_color);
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
		entry.look.sex = reader.read_u8();
		entry.look.skin = reader.read_u8();
		entry.look.hair_style = reader.read_u8();
		entry.look.hair_color = reader.read_u8();
		entry.look.underwear_color = reader.read_u8();
		entry.level = reader.read_u16();
		characters.push_back(std::move(entry));
	}
	return characters;
}

} // namespace

message login_request::serialize() const
{
	payload_writer writer(id);
	writer.write_fixed_string(name, account_name_size);
	writer.write_fixed_string(password, account_password_size);
	return writer.take();
}

std::optional<login_request> login_request::deserialize(const message& received)
{
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	login_request request;
	request.name = reader.read_fixed_string(account_name_size);
	request.password = reader.read_fixed_string(account_password_size);
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return request;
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
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	login_response response;
	response.result = static_cast<login_result>(reader.read_u8());
	response.characters = read_character_list(reader);
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return response;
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
	writer.write_u8(look.sex);
	writer.write_u8(look.skin);
	writer.write_u8(look.hair_style);
	writer.write_u8(look.hair_color);
	writer.write_u8(look.underwear_color);
	for (const std::uint8_t stat : stats)
	{
		writer.write_u8(stat);
	}
	return writer.take();
}

std::optional<character_create_request> character_create_request::deserialize(const message& received)
{
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	character_create_request request;
	request.account = reader.read_fixed_string(account_name_size);
	request.password = reader.read_fixed_string(account_password_size);
	request.name = reader.read_fixed_string(character_name_size);
	request.look.sex = reader.read_u8();
	request.look.skin = reader.read_u8();
	request.look.hair_style = reader.read_u8();
	request.look.hair_color = reader.read_u8();
	request.look.underwear_color = reader.read_u8();
	for (std::uint8_t& stat : request.stats)
	{
		stat = reader.read_u8();
	}
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return request;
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
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	character_create_response response;
	response.result = static_cast<character_create_result>(reader.read_u8());
	response.characters = read_character_list(reader);
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return response;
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
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	change_password_request request;
	request.account = reader.read_fixed_string(account_name_size);
	request.old_password = reader.read_fixed_string(account_password_size);
	request.new_password = reader.read_fixed_string(account_password_size);
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return request;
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
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	change_password_response response;
	response.result = static_cast<change_password_result>(reader.read_u8());
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return response;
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
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	delete_character_request request;
	request.account = reader.read_fixed_string(account_name_size);
	request.password = reader.read_fixed_string(account_password_size);
	request.name = reader.read_fixed_string(character_name_size);
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return request;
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
	payload_reader reader(received.payload);
	if (static_cast<message_id>(reader.read_u16()) != id)
	{
		return std::nullopt;
	}
	delete_character_response response;
	response.result = static_cast<delete_character_result>(reader.read_u8());
	response.characters = read_character_list(reader);
	if (!reader.is_valid())
	{
		return std::nullopt;
	}
	return response;
}

} // namespace hb::shared::net
