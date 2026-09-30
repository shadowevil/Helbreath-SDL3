#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace hb::shared::net
{

	enum class socket_result : std::uint8_t
	{
		ok,
		would_block,
		closed,
		error,
	};

	enum class connect_status : std::uint8_t
	{
		pending,
		connected,
		failed,
	};

	struct io_result
	{
		socket_result result = socket_result::error;
		std::size_t bytes = 0;
	};

	inline constexpr std::uintptr_t invalid_socket_handle = static_cast<std::uintptr_t>(-1);

	// Bind address that accepts on every interface; the default of a listener that names none.
	inline constexpr std::string_view any_bind_address = "0.0.0.0";

	// Non-blocking TCP socket. All Winsock usage is isolated to the .cpp (.claude/design/decisions.md:
	// proprietary APIs stay behind shared/net); the handle is stored opaquely so this header
	// pulls in no platform headers.
	class tcp_socket
	{
	public:
		tcp_socket() = default;
		tcp_socket(tcp_socket&& other) noexcept;
		tcp_socket& operator=(tcp_socket&& other) noexcept;
		tcp_socket(const tcp_socket&) = delete;
		tcp_socket& operator=(const tcp_socket&) = delete;
		~tcp_socket();

		// Resolves and connects (blocking - connection setup is a rare, user-visible event),
		// then switches to non-blocking with TCP_NODELAY so per-frame IO never blocks.
		bool connect(const std::string& host, std::uint16_t port);

		// Starts a NON-BLOCKING connect so the frame loop never hitches: returns true
		// when the attempt is underway; poll connect_poll() each tick for the outcome.
		// (Name resolution is synchronous - use numeric addresses on hot paths.)
		bool connect_begin(const std::string& host, std::uint16_t port);

		// pending until the handshake settles; connected configures the socket for
		// per-frame IO; failed closes it.
		[[nodiscard]] connect_status connect_poll();

		[[nodiscard]] bool is_connecting() const
		{
			return m_connecting;
		}

		[[nodiscard]] bool is_open() const
		{
			return m_handle != invalid_socket_handle;
		}

		io_result send_bytes(std::span<const std::uint8_t> data);
		io_result receive_bytes(std::span<std::uint8_t> out_buffer);

		void close();

		// Process-wide socket layer startup/shutdown (WSAStartup/WSACleanup on Windows).
		// Call startup() once before any socket use; shutdown() at process exit.
		static bool startup();
		static void shutdown();

	private:
		friend class tcp_listener;

		std::uintptr_t m_handle = invalid_socket_handle;
		bool m_connecting = false;
	};

	// Non-blocking accept socket for the server side.
	class tcp_listener
	{
	public:
		tcp_listener() = default;
		tcp_listener(tcp_listener&& other) noexcept;
		tcp_listener& operator=(tcp_listener&& other) noexcept;
		tcp_listener(const tcp_listener&) = delete;
		tcp_listener& operator=(const tcp_listener&) = delete;
		~tcp_listener();

		// bind_address is a dotted IPv4; anything else fails the listen - it never falls back to any interface.
		bool listen(std::uint16_t port, std::string_view bind_address = any_bind_address);

		[[nodiscard]] bool is_open() const
		{
			return m_handle != invalid_socket_handle;
		}

		// ok = out_client now holds a connected, non-blocking, no-delay socket.
		socket_result accept(tcp_socket& out_client);

		void close();

	private:
		std::uintptr_t m_handle = invalid_socket_handle;
	};

} // namespace hb::shared::net
