// Мини-обёртка над сокетами: Windows (Winsock) и Linux/macOS (BSD sockets).
#pragma once
#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET sock_t;
  static const sock_t BAD_SOCK = INVALID_SOCKET;
  static inline void sock_init() { WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); }
  static inline void sock_close(sock_t s) { closesocket(s); }
  static inline void sock_nonblock(sock_t s) { u_long m = 1; ioctlsocket(s, FIONBIO, &m); }
  static inline bool sock_wouldblock() { int e = WSAGetLastError(); return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
  #define SOCK_NOSIGNAL 0
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <sys/select.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <netdb.h>
  #include <unistd.h>
  #include <fcntl.h>
  #include <errno.h>
  #include <signal.h>
  typedef int sock_t;
  static const sock_t BAD_SOCK = -1;
  static inline void sock_init() { signal(SIGPIPE, SIG_IGN); }
  static inline void sock_close(sock_t s) { close(s); }
  static inline void sock_nonblock(sock_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
  static inline bool sock_wouldblock() { return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS; }
  #ifdef MSG_NOSIGNAL
    #define SOCK_NOSIGNAL MSG_NOSIGNAL
  #else
    #define SOCK_NOSIGNAL 0
  #endif
#endif
static inline void sock_nodelay(sock_t s) { int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one)); }
