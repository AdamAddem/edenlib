#pragma once
#include "../type_aliases.hpp"
#include "../macros.hpp"
#include <system_error>
#if not EDEN_IS_POSIX
#error tcp.hpp not supported on your platform, sorry!
#endif

#include <cstdlib>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <span>
#include <expected>

namespace eden {

  namespace detail {
    edenInlineNodiscard auto errnoAsCode() noexcept { return std::error_code{errno, std::system_category()}; }
  }

  struct SocketAddress : ::sockaddr_in {
  };

  class Connection {
  protected:
    static constexpr auto INVALID_FD = -1;
    int fd{INVALID_FD};
  public:
    
    edenInlineNodiscardCXPR bool
    isValid() const noexcept { return fd != INVALID_FD; }

    edenInlineCXPR Connection() noexcept = default;
    edenInlineCXPR Connection(int fd) noexcept : fd(fd) { assert(fd != INVALID_FD); }
    edenInlineCXPR Connection(Connection&& other) noexcept : fd(other.fd) 
    { other.fd = INVALID_FD; }

    constexpr ~Connection() { if (isValid()) ::close(fd); }
  };

  template <bool IS_TCP>
  class Server : Connection {
    static constexpr auto IS_UDP = not IS_TCP;
    static constexpr auto CONN_TYPE = IS_TCP ? SOCK_STREAM : SOCK_DGRAM;
    
    using Connection::Connection;
  public:

    [[nodiscard]] static 
    std::expected<Server, std::error_code>
    make() noexcept {
      auto const fd = ::socket(AF_INET, CONN_TYPE, 0);
      if (fd == INVALID_FD) return std::unexpected{detail::errnoAsCode()};
      Server server{fd};

      {
        auto const val{1};
        auto const res = ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val));
        if (res == -1) return std::unexpected{detail::errnoAsCode()};
      }
  
      SocketAddress addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = ::htons(1234);
      addr.sin_addr.s_addr = ::htonl(0);

      {
        auto const rv = ::bind(fd, (sockaddr*) &addr, sizeof(addr));
        if (rv) return std::unexpected{detail::errnoAsCode()};
      }

      if constexpr(IS_TCP) {
        auto const rv = ::listen(fd, SOMAXCONN);
        if (rv) return std::unexpected{detail::errnoAsCode()};
      }

      return server;
    }

    // returns true if the connection succeeded and use_connection was called
    edenAlwaysInline bool 
    processConnection(std::invocable<int> auto&& use_connection)
    noexcept(noexcept(use_connection(0)))
    requires IS_TCP {
      SocketAddress client_addr{};
      auto addrlen = (socklen_t) sizeof(sockaddr_in);
      auto const connfd = ::accept(fd, &client_addr, &addrlen);
      if (connfd == INVALID_FD) return false;
      Connection raii{connfd};

      use_connection(connfd);
      return true;
    }

    // returns
    //  first = number of bytes written into out, -1 if failed.
    //  second = address of sender
    std::pair<ssz_t, SocketAddress>
    receiveFrom(std::span<byte_t> out) noexcept
    requires IS_UDP {
      SocketAddress peer{};
      auto peer_len = (socklen_t) sizeof(peer);
      auto const n = ::recvfrom(fd, out.data(), out.size(), 0, (sockaddr*) &peer, &peer_len);
      return {n, peer};
    }

    // returns false if failed to send
    edenInlineCXPR bool 
    sendTo(std::span<byte_t const> msg, SocketAddress addr) noexcept
    requires IS_UDP
    { return ::sendto(fd, msg.data(), msg.size(), 0, &addr, sizeof(addr)) >= 0; }

  };
  using TCP_Server = Server<true>;
  using UDP_Server = Server<false>;

  template <bool IS_TCP>
  class Client : Connection {
    static constexpr auto IS_UDP = not IS_TCP;
    static constexpr auto CONN_TYPE = IS_TCP ? SOCK_STREAM : SOCK_DGRAM;

    using Connection::Connection;
  public:

    [[nodiscard]] static
    std::expected<Client, std::error_code>   
    make() noexcept {
      auto const fd = ::socket(AF_INET, CONN_TYPE, 0);
      if (fd == INVALID_FD) return std::unexpected{detail::errnoAsCode()};
      Client client{fd};

      SocketAddress addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = ::htons(1234);
      addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);

      {
        auto const rv = ::connect(fd, (sockaddr*) &addr, sizeof(addr));
        if (rv) return std::unexpected{detail::errnoAsCode()};
      }

      return client;
    }

    // returns number of bytes sent
    std::expected<sz_t, std::error_code>
    sendSomeBytes(std::span<byte_t const> bytes) noexcept
    requires IS_TCP {
      auto const n = ::send(fd, bytes.data(), bytes.size(), 0); 
      if (n == -1)
        return std::unexpected{detail::errnoAsCode()};
      return n;
    }

    // on failure, returns number of bytes sent and error code
    std::expected<void, std::pair<sz_t, std::error_code>>
    sendAllBytes(std::span<byte_t const> bytes) noexcept
    requires IS_TCP {
      auto const sz = bytes.size();
      auto begin = bytes.data();
      auto const end = begin + sz;

      while (begin != end) {
        auto const remaining = sz_t(end - begin);
        auto n = ::send(fd, begin, remaining, 0);
        if (n == -1) return std::unexpected(std::pair{sz - remaining, detail::errnoAsCode()});
        assert(n <= remaining);
        begin += (sz_t) n;
      }

      return {};
    }

    std::expected<void, std::error_code>
    sendAllBytes(std::span<byte_t const> bytes) noexcept
    requires IS_UDP {
      auto const begin = bytes.data();
      auto const sz = bytes.size();
      std::error_code err;

      do {
        if (::send(fd, begin, sz, 0) != -1) return {};
        err = detail::errnoAsCode();
      }while(err.value() == EINTR);

      return std::unexpected{err};
    }

    // returns number of bytes written into 'out'
    std::expected<sz_t, std::error_code>
    readBytes(std::span<byte_t> out) noexcept { 
      auto const n = ::recv(fd, out.data(), out.size(), 0);
      if (n == -1)
        return std::unexpected{detail::errnoAsCode()};
      return (sz_t)n;
    }

  };
  using TCP_Client = Client<true>;
  using UDP_Client = Client<false>;

}