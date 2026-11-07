#include "shared/net/tcp_socket.h"

#include "shared/util/log.h"

#include <array>
#include <format>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>

// Link dependency ws2_32.lib is declared by consuming application vcxprojs, never via
// #pragma comment (MSVC-only; link deps belong in build files - coding standards).

namespace hb::shared::net
{
	// Helpers over Winsock's SOCKET, a type tcp_socket.h keeps out of every includer, so no class can declare them.
	namespace
	{

		SOCKET to_native(std::uintptr_t handle)
		{
			return static_cast<SOCKET>(handle);
		}

		// HB-0886: an accepted peer's address as text; empty when the family is neither IPv4 nor IPv6.
		std::string peer_address_text(const sockaddr_storage& peer)
		{
			std::array<char, INET6_ADDRSTRLEN> text{};
			const void* address = nullptr;
			if (peer.ss_family == AF_INET)
			{
				address = &reinterpret_cast<const sockaddr_in*>(&peer)->sin_addr;
			}
			else if (peer.ss_family == AF_INET6)
			{
				address = &reinterpret_cast<const sockaddr_in6*>(&peer)->sin6_addr;
			}
			if (address == nullptr || inet_ntop(peer.ss_family, address, text.data(), text.size()) == nullptr)
			{
				return {};
			}
			return std::string(text.data());
		}

		bool set_non_blocking(SOCKET native)
		{
			u_long non_blocking = 1;
			return ioctlsocket(native, FIONBIO, &non_blocking) == 0;
		}

		bool set_no_delay(SOCKET native)
		{
			const int enabled = 1;
			return setsockopt(native, IPPROTO_TCP, TCP_NODELAY,
			                  reinterpret_cast<const char*>(&enabled), sizeof(enabled)) == 0;
		}

		// A readable reason for the Winsock codes a connect fails with; the number rides along for the rest.
		std::string describe_socket_error(int code)
		{
			static constexpr auto named_errors = std::to_array<std::pair<int, std::string_view>>({
				{WSAECONNREFUSED, "connection refused"},
				{WSAETIMEDOUT, "timed out"},
				{WSAENETUNREACH, "network unreachable"},
				{WSAEHOSTUNREACH, "host unreachable"},
				{WSAEADDRNOTAVAIL, "address not available"},
				{WSAECONNRESET, "connection reset"},
			});
			for (const auto& [known, name] : named_errors)
			{
				if (known == code)
				{
					return std::format("{} (winsock error {})", name, code);
				}
			}
			return std::format("winsock error {}", code);
		}

		// Applies the post-connect socket configuration shared by client and server sides.
		bool configure_connected_socket(SOCKET native)
		{
			if (!set_non_blocking(native))
			{
				log::error("failed to set socket non-blocking (winsock error {})", WSAGetLastError());
				return false;
			}
			if (!set_no_delay(native))
			{
				// Latency optimization only - log and continue.
				log::warning("failed to set TCP_NODELAY (winsock error {})", WSAGetLastError());
			}
			return true;
		}

	} // namespace

	tcp_socket::tcp_socket(tcp_socket&& other) noexcept
		: m_handle(std::exchange(other.m_handle, invalid_socket_handle)),
		  m_connecting(std::exchange(other.m_connecting, false)),
		  m_failure_report(other.m_failure_report),
		  m_connect_failure(std::move(other.m_connect_failure)),
		  m_peer_address(std::move(other.m_peer_address))
	{
	}

	tcp_socket& tcp_socket::operator=(tcp_socket&& other) noexcept
	{
		if (this != &other)
		{
			close();
			m_handle = std::exchange(other.m_handle, invalid_socket_handle);
			m_connecting = std::exchange(other.m_connecting, false);
			m_failure_report = other.m_failure_report;
			m_connect_failure = std::move(other.m_connect_failure);
			m_peer_address = std::move(other.m_peer_address);
		}
		return *this;
	}

	tcp_socket::~tcp_socket()
	{
		close();
	}

	bool tcp_socket::startup()
	{
		// Winsock 2.2, the version every supported Windows ships
		constexpr int winsock_version_major = 2;
		constexpr int winsock_version_minor = 2;

		WSADATA data{};
		const int status = WSAStartup(MAKEWORD(winsock_version_major, winsock_version_minor), &data);
		if (status != 0)
		{
			log::error("WSAStartup failed (winsock error {})", status);
			return false;
		}
		return true;
	}

	void tcp_socket::shutdown()
	{
		WSACleanup();
	}

	bool tcp_socket::connect(const std::string& host, std::uint16_t port)
	{
		close();

		addrinfo hints{};
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		hints.ai_protocol = IPPROTO_TCP;

		addrinfo* results = nullptr;
		const std::string port_text = std::to_string(port);
		const int resolve_status = getaddrinfo(host.c_str(), port_text.c_str(), &hints, &results);
		if (resolve_status != 0)
		{
			log::error("failed to resolve {}:{} (error {})", host, port, resolve_status);
			return false;
		}

		SOCKET native = INVALID_SOCKET;
		for (const addrinfo* candidate = results; candidate != nullptr; candidate = candidate->ai_next)
		{
			native = ::socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
			if (native == INVALID_SOCKET)
			{
				continue;
			}
			if (::connect(native, candidate->ai_addr, static_cast<int>(candidate->ai_addrlen)) == 0)
			{
				break;
			}
			closesocket(native);
			native = INVALID_SOCKET;
		}
		freeaddrinfo(results);

		if (native == INVALID_SOCKET)
		{
			log::error("could not connect to {}:{}", host, port);
			return false;
		}
		if (!configure_connected_socket(native))
		{
			closesocket(native);
			return false;
		}

		m_handle = static_cast<std::uintptr_t>(native);
		log::info("connected to {}:{}", host, port);
		return true;
	}

	void tcp_socket::fail_connect(std::string reason)
	{
		m_connect_failure = std::move(reason);
		if (m_failure_report == connect_failure_report::log_error)
		{
			log::error("{}", m_connect_failure);
		}
		close();
	}

	bool tcp_socket::connect_begin(const std::string& host, std::uint16_t port)
	{
		close();
		m_connecting = false;
		m_connect_failure.clear();

		addrinfo hints{};
		hints.ai_family = AF_UNSPEC;
		hints.ai_socktype = SOCK_STREAM;
		hints.ai_protocol = IPPROTO_TCP;

		addrinfo* results = nullptr;
		const std::string port_text = std::to_string(port);
		const int resolve_status = getaddrinfo(host.c_str(), port_text.c_str(), &hints, &results);
		if (resolve_status != 0 || results == nullptr)
		{
			fail_connect(std::format("failed to resolve {}:{} (error {})", host, port, resolve_status));
			return false;
		}

		// non-blocking from the start: ::connect returns immediately and the handshake
		// completes (or fails) in the background while frames keep rendering
		const addrinfo* candidate = results;
		SOCKET native = ::socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
		if (native == INVALID_SOCKET || !set_non_blocking(native))
		{
			const int creation_error = WSAGetLastError();
			if (native != INVALID_SOCKET)
			{
				closesocket(native);
			}
			freeaddrinfo(results);
			fail_connect(std::format("socket creation failed: {}", describe_socket_error(creation_error)));
			return false;
		}
		const int connect_result =
			::connect(native, candidate->ai_addr, static_cast<int>(candidate->ai_addrlen));
		const int start_error = connect_result != 0 ? WSAGetLastError() : 0;
		freeaddrinfo(results);
		if (connect_result != 0 && start_error != WSAEWOULDBLOCK)
		{
			closesocket(native);
			fail_connect(std::format("could not start connect to {}:{}: {}", host, port,
			                         describe_socket_error(start_error)));
			return false;
		}

		m_handle = static_cast<std::uintptr_t>(native);
		m_connecting = true;
		return true;
	}

	connect_status tcp_socket::connect_poll()
	{
		if (!m_connecting)
		{
			return is_open() ? connect_status::connected : connect_status::failed;
		}
		if (!is_open())
		{
			m_connecting = false;
			return connect_status::failed;
		}

		const SOCKET native = to_native(m_handle);
		fd_set writable;
		fd_set failed;
		FD_ZERO(&writable);
		FD_ZERO(&failed);
		FD_SET(native, &writable);
		FD_SET(native, &failed);
		timeval no_wait{0, 0};
		const int ready = ::select(0, nullptr, &writable, &failed, &no_wait);
		if (ready == 0)
		{
			return connect_status::pending;
		}
		if (ready < 0)
		{
			fail_connect(std::format("connect failed: {}", describe_socket_error(WSAGetLastError())));
			return connect_status::failed;
		}

		// select() only says THAT the handshake failed (the exception set); the reason is in SO_ERROR
		int socket_error = 0;
		int option_length = sizeof(socket_error);
		if (getsockopt(native, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&socket_error),
		               &option_length) != 0)
		{
			socket_error = WSAGetLastError();
		}
		if (FD_ISSET(native, &failed) || socket_error != 0)
		{
			fail_connect(std::format("connect failed: {}", describe_socket_error(socket_error)));
			return connect_status::failed;
		}

		// already non-blocking; latency option joins now that the socket is live
		if (!set_no_delay(native))
		{
			log::warning("failed to set TCP_NODELAY (winsock error {})", WSAGetLastError());
		}
		m_connecting = false;
		return connect_status::connected;
	}

	io_result tcp_socket::send_bytes(std::span<const std::uint8_t> data)
	{
		if (!is_open())
		{
			return {socket_result::closed, 0};
		}

		const int sent = ::send(to_native(m_handle), reinterpret_cast<const char*>(data.data()),
		                        static_cast<int>(data.size()), 0);
		if (sent >= 0)
		{
			return {socket_result::ok, static_cast<std::size_t>(sent)};
		}

		const int last_error = WSAGetLastError();
		if (last_error == WSAEWOULDBLOCK)
		{
			return {socket_result::would_block, 0};
		}
		if (last_error == WSAECONNRESET || last_error == WSAECONNABORTED)
		{
			return {socket_result::closed, 0};
		}
		log::error("send failed (winsock error {})", last_error);
		return {socket_result::error, 0};
	}

	io_result tcp_socket::receive_bytes(std::span<std::uint8_t> out_buffer)
	{
		if (!is_open())
		{
			return {socket_result::closed, 0};
		}

		const int received = ::recv(to_native(m_handle), reinterpret_cast<char*>(out_buffer.data()),
		                            static_cast<int>(out_buffer.size()), 0);
		if (received > 0)
		{
			return {socket_result::ok, static_cast<std::size_t>(received)};
		}
		if (received == 0)
		{
			// Orderly remote shutdown.
			return {socket_result::closed, 0};
		}

		const int last_error = WSAGetLastError();
		if (last_error == WSAEWOULDBLOCK)
		{
			return {socket_result::would_block, 0};
		}
		if (last_error == WSAECONNRESET || last_error == WSAECONNABORTED)
		{
			return {socket_result::closed, 0};
		}
		log::error("recv failed (winsock error {})", last_error);
		return {socket_result::error, 0};
	}

	io_readiness tcp_socket::wait_ready(bool want_write, const wake_signal* wake,
	                                    std::chrono::milliseconds timeout) const
	{
		io_readiness seen;
		if (!is_open())
		{
			seen.failed = true;
			return seen;
		}

		const SOCKET native = to_native(m_handle);
		const bool has_wake = wake != nullptr && wake->is_open();
		fd_set readable;
		fd_set writable;
		fd_set failed;
		FD_ZERO(&readable);
		FD_ZERO(&writable);
		FD_ZERO(&failed);
		FD_SET(native, &readable);
		if (has_wake)
		{
			FD_SET(to_native(wake->m_handle), &readable);
		}
		// a pending connect reports success as writable and, on Winsock, failure only as an exception
		if (want_write || m_connecting)
		{
			FD_SET(native, &writable);
		}
		if (m_connecting)
		{
			FD_SET(native, &failed);
		}

		const auto whole_seconds = std::chrono::duration_cast<std::chrono::seconds>(timeout);
		const auto remainder = std::chrono::duration_cast<std::chrono::microseconds>(timeout - whole_seconds);
		timeval limit{static_cast<long>(whole_seconds.count()), static_cast<long>(remainder.count())};
		const int ready = ::select(0, &readable, &writable, &failed, &limit);
		if (ready < 0)
		{
			log::error("socket wait failed (winsock error {})", WSAGetLastError());
			seen.failed = true;
			return seen;
		}
		seen.readable = FD_ISSET(native, &readable) != 0;
		seen.writable = FD_ISSET(native, &writable) != 0 || FD_ISSET(native, &failed) != 0;
		seen.woken = has_wake && FD_ISSET(to_native(wake->m_handle), &readable) != 0;
		return seen;
	}

	void tcp_socket::close()
	{
		if (is_open())
		{
			closesocket(to_native(m_handle));
			m_handle = invalid_socket_handle;
		}
		m_connecting = false;
	}

	wake_signal::~wake_signal()
	{
		close();
	}

	bool wake_signal::open()
	{
		// A wake socket binds this port so the OS picks any free one: it only ever talks to itself.
		constexpr u_short wake_any_free_port = 0;

		close();

		const SOCKET native = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (native == INVALID_SOCKET)
		{
			log::warning("wake socket creation failed (winsock error {})", WSAGetLastError());
			return false;
		}

		// loopback only, so it never listens on a reachable interface; connected to itself, so signal() is a send
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(wake_any_free_port);
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int address_length = sizeof(address);
		const bool ready =
			::bind(native, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0 &&
			getsockname(native, reinterpret_cast<sockaddr*>(&address), &address_length) == 0 &&
			::connect(native, reinterpret_cast<const sockaddr*>(&address), address_length) == 0 &&
			set_non_blocking(native);
		if (!ready)
		{
			log::warning("wake socket setup failed (winsock error {})", WSAGetLastError());
			closesocket(native);
			return false;
		}

		m_handle = static_cast<std::uintptr_t>(native);
		return true;
	}

	void wake_signal::signal()
	{
		// One byte is a whole wake; its value carries nothing.
		static constexpr char wake_byte = 1;

		if (!is_open())
		{
			return;
		}
		// a refused send means the queue is full, and a full queue already holds a wake
		static_cast<void>(::send(to_native(m_handle), &wake_byte, sizeof(wake_byte), 0));
	}

	void wake_signal::drain()
	{
		// drain() reads queued wakes into a scratch buffer this size, one datagram per read.
		constexpr std::size_t wake_drain_buffer_size = 16;

		if (!is_open())
		{
			return;
		}
		std::array<char, wake_drain_buffer_size> sink{};
		while (::recv(to_native(m_handle), sink.data(), static_cast<int>(sink.size()), 0) > 0)
		{
			// every queued wake is the same news; read until the socket would block
		}
	}

	void wake_signal::close()
	{
		if (is_open())
		{
			closesocket(to_native(m_handle));
			m_handle = invalid_socket_handle;
		}
	}

	tcp_listener::tcp_listener(tcp_listener&& other) noexcept
		: m_handle(std::exchange(other.m_handle, invalid_socket_handle))
	{
	}

	tcp_listener& tcp_listener::operator=(tcp_listener&& other) noexcept
	{
		if (this != &other)
		{
			close();
			m_handle = std::exchange(other.m_handle, invalid_socket_handle);
		}
		return *this;
	}

	tcp_listener::~tcp_listener()
	{
		close();
	}

	bool tcp_listener::listen(std::uint16_t port, std::string_view bind_address)
	{
		constexpr int listen_backlog = 16;

		close();

		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(port);
		const std::string bind_text(bind_address);
		if (inet_pton(AF_INET, bind_text.c_str(), &address.sin_addr) != 1)
		{
			log::error("listen on port {} refused: bind address '{}' is not a dotted IPv4 address", port, bind_text);
			return false;
		}

		const SOCKET native = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (native == INVALID_SOCKET)
		{
			log::error("listener socket creation failed (winsock error {})", WSAGetLastError());
			return false;
		}

		if (::bind(native, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0)
		{
			log::error("bind to {}:{} failed (winsock error {})", bind_text, port, WSAGetLastError());
			closesocket(native);
			return false;
		}
		if (::listen(native, listen_backlog) != 0)
		{
			log::error("listen on {}:{} failed (winsock error {})", bind_text, port, WSAGetLastError());
			closesocket(native);
			return false;
		}
		if (!set_non_blocking(native))
		{
			log::error("failed to set listener non-blocking (winsock error {})", WSAGetLastError());
			closesocket(native);
			return false;
		}

		m_handle = static_cast<std::uintptr_t>(native);
		return true;
	}

	socket_result tcp_listener::accept(tcp_socket& out_client)
	{
		if (!is_open())
		{
			return socket_result::closed;
		}

		sockaddr_storage peer{};
		int peer_length = static_cast<int>(sizeof(peer));
		const SOCKET native = ::accept(to_native(m_handle), reinterpret_cast<sockaddr*>(&peer), &peer_length);
		if (native == INVALID_SOCKET)
		{
			const int last_error = WSAGetLastError();
			if (last_error == WSAEWOULDBLOCK)
			{
				return socket_result::would_block;
			}
			log::error("accept failed (winsock error {})", last_error);
			return socket_result::error;
		}

		if (!configure_connected_socket(native))
		{
			closesocket(native);
			return socket_result::error;
		}

		out_client.close();
		out_client.m_handle = static_cast<std::uintptr_t>(native);
		out_client.m_peer_address = peer_address_text(peer);
		return socket_result::ok;
	}

	void tcp_listener::close()
	{
		if (is_open())
		{
			closesocket(to_native(m_handle));
			m_handle = invalid_socket_handle;
		}
	}

	void socket_wait_set::clear()
	{
		m_entries.clear();
	}

	void socket_wait_set::add(const tcp_socket& socket, bool want_write)
	{
		if (!socket.is_open())
		{
			return;
		}
		// a pending connect reports success as writable
		m_entries.push_back({socket.m_handle, want_write || socket.m_connecting});
	}

	void socket_wait_set::add(const tcp_listener& listener)
	{
		if (!listener.is_open())
		{
			return;
		}
		m_entries.push_back({listener.m_handle, false});
	}

	bool socket_wait_set::wait(std::chrono::milliseconds timeout) const
	{
		if (timeout < std::chrono::milliseconds::zero())
		{
			timeout = std::chrono::milliseconds::zero();
		}
		if (m_entries.empty())
		{
			std::this_thread::sleep_for(timeout);
			return false;
		}

		std::vector<WSAPOLLFD> polled;
		polled.reserve(m_entries.size());
		for (const entry& watched : m_entries)
		{
			WSAPOLLFD item{};
			item.fd = to_native(watched.handle);
			item.events = watched.want_write ? (POLLRDNORM | POLLWRNORM) : POLLRDNORM;
			polled.push_back(item);
		}
		const int ready = ::WSAPoll(polled.data(), static_cast<ULONG>(polled.size()), static_cast<INT>(timeout.count()));
		if (ready < 0)
		{
			log::error("socket wait failed (winsock error {})", WSAGetLastError());
			std::this_thread::sleep_for(timeout);
			return false;
		}
		return ready > 0;
	}

} // namespace hb::shared::net
