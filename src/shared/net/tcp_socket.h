#pragma once

#include <chrono>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

	// What a tcp_socket::wait_ready call saw; several may be set at once.
	struct io_readiness
	{
		bool readable = false; // data, an orderly close or an error waits on the socket
		bool writable = false; // send space freed, or a pending handshake settled
		bool woken = false;    // another thread called wake_signal::signal
		bool failed = false;   // the wait itself failed (a closed socket, a dead socket layer)
	};

	// Lets one thread cut another's socket wait short: a loopback UDP socket connected to itself, so a
	// plain select() waits on "the socket is ready OR there is news" without any platform event API.
	class wake_signal
	{
	public:
		wake_signal() = default;
		wake_signal(const wake_signal&) = delete;
		wake_signal& operator=(const wake_signal&) = delete;
		~wake_signal();

		// false = no wake is available; a waiter then has to fall back to a short bounded wait.
		bool open();

		[[nodiscard]] bool is_open() const
		{
			return m_handle != invalid_socket_handle;
		}

		// Any thread, never blocks. Signals coalesce: a waiter sees one wake for many.
		void signal();

		// The waiting thread: discards every queued signal so the next wait blocks again.
		void drain();

		void close();

	private:
		friend class tcp_socket;

		std::uintptr_t m_handle = invalid_socket_handle;
	};

	class socket_wait_set;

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

		// Blocks until the socket is readable (or writable, when want_write), `wake` fires, or `timeout`
		// passes. While connecting, a settled handshake ends the wait either way. `wake` may be null.
		[[nodiscard]] io_readiness wait_ready(bool want_write, const wake_signal* wake,
		                                      std::chrono::milliseconds timeout) const;

		void close();

		// Process-wide socket layer startup/shutdown (WSAStartup/WSACleanup on Windows).
		// Call startup() once before any socket use; shutdown() at process exit.
		static bool startup();
		static void shutdown();

	private:
		friend class tcp_listener;
		friend class socket_wait_set;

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
		friend class socket_wait_set;

		std::uintptr_t m_handle = invalid_socket_handle;
	};

	// One wait over many sockets, so a single-threaded server loop wakes when any peer has news instead of on its
	// next tick. Built fresh each pass (clear, add, wait); it holds handles, never ownership, and the sockets must
	// outlive the wait. Backed by WSAPoll, so the socket count has no 64-handle ceiling.
	class socket_wait_set
	{
	public:
		void clear();

		// Wakes on readable data, an orderly close or an error. want_write also wakes on freed send space; a
		// socket still connecting always watches for the settled handshake. A closed socket is ignored.
		void add(const tcp_socket& socket, bool want_write);

		// Wakes when a connection waits to be accepted.
		void add(const tcp_listener& listener);

		// Blocks until a watched socket is ready or `timeout` passes. true = at least one is ready; false = the
		// timeout passed, nothing is watched, or the wait itself failed (the timeout is then slept out).
		[[nodiscard]] bool wait(std::chrono::milliseconds timeout) const;

	private:
		struct entry
		{
			std::uintptr_t handle = invalid_socket_handle;
			bool want_write = false;
		};

		std::vector<entry> m_entries;
	};

} // namespace hb::shared::net
