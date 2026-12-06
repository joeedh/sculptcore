#include "remesh_pipe_server.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace sculptcore::debug_app {

namespace {

#ifdef _WIN32

std::wstring widen(const std::string &s)
{
  if (s.empty()) {
    return std::wstring();
  }
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
  return w;
}

long connRead(intptr_t conn, char *buf, size_t size)
{
  DWORD got = 0;
  BOOL ok = ReadFile(reinterpret_cast<HANDLE>(conn), buf, (DWORD)size, &got, nullptr);
  return ok ? long(got) : -1;
}

void connWrite(intptr_t conn, const std::string &data)
{
  HANDLE pipe = reinterpret_cast<HANDLE>(conn);
  DWORD wrote = 0;
  WriteFile(pipe, data.data(), (DWORD)data.size(), &wrote, nullptr);
  FlushFileBuffers(pipe);
}

void connClose(intptr_t conn)
{
  HANDLE pipe = reinterpret_cast<HANDLE>(conn);
  DisconnectNamedPipe(pipe);
  CloseHandle(pipe);
}

#else

/** Fills `addr` for the socket at `path`; false if the path does not fit sun_path. */
bool socketAddr(const std::string &path, sockaddr_un &addr)
{
  std::memset(&addr, 0, sizeof(addr));
  addr.sun_family = AF_UNIX;
  if (path.empty() || path.size() >= sizeof(addr.sun_path)) {
    return false;
  }
  std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
  return true;
}

/** Returns true if a server is accepting connections on `path`. */
bool probeConnect(const std::string &path)
{
  sockaddr_un addr;
  if (!socketAddr(path, addr)) {
    return false;
  }
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    return false;
  }
  bool ok = connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0;
  close(fd);
  return ok;
}

long connRead(intptr_t conn, char *buf, size_t size)
{
  for (;;) {
    ssize_t got = read(int(conn), buf, size);
    if (got < 0 && errno == EINTR) {
      continue;
    }
    return long(got);
  }
}

void connWrite(intptr_t conn, const std::string &data)
{
  // A client that hung up must not SIGPIPE the whole app.
#ifdef MSG_NOSIGNAL
  const int flags = MSG_NOSIGNAL;
#else
  const int flags = 0; // macOS: SO_NOSIGPIPE is set on the socket at accept
#endif
  size_t off = 0;
  while (off < data.size()) {
    ssize_t n = send(int(conn), data.data() + off, data.size() - off, flags);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      return;
    }
    off += size_t(n);
  }
}

void connClose(intptr_t conn)
{
  close(int(conn));
}

#endif

} // namespace

PipeServer::~PipeServer()
{
  stop();
}

std::string PipeServer::defaultEndpoint()
{
#ifdef _WIN32
  return "\\\\.\\pipe\\sculpt-remesh-debug";
#else
  const char *runtimeDir = std::getenv("XDG_RUNTIME_DIR");
  if (runtimeDir && runtimeDir[0]) {
    return std::string(runtimeDir) + "/sculpt-remesh-debug.sock";
  }
  return "/tmp/sculpt-remesh-debug-" + std::to_string(getuid()) + ".sock";
#endif
}

bool PipeServer::start(const std::string &endpoint, Handler handler)
{
  if (running_.load()) {
    return false;
  }
#ifndef _WIN32
  sockaddr_un addr;
  if (!socketAddr(endpoint, addr)) {
    return false;
  }
  // A stale socket file from a crashed run is unlinked; a live one is not stolen.
  if (probeConnect(endpoint)) {
    return false;
  }
  unlink(endpoint.c_str());
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) {
    return false;
  }
  if (bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
    close(fd);
    return false;
  }
  // Commands load files and spawn processes, so only the owner may connect.
  chmod(endpoint.c_str(), S_IRUSR | S_IWUSR);
  if (listen(fd, 8) != 0) {
    close(fd);
    unlink(endpoint.c_str());
    return false;
  }
  listenFd_ = fd;
#endif
  endpoint_ = endpoint;
  handler_ = std::move(handler);
  running_.store(true);
  accept_ = std::thread(&PipeServer::acceptLoop, this);
  return true;
}

void PipeServer::acceptLoop()
{
#ifdef _WIN32
  const std::wstring pipeName = widen(endpoint_);
#endif
  while (running_.load()) {
#ifdef _WIN32
    HANDLE pipe = CreateNamedPipeW(pipeName.c_str(),
                                   PIPE_ACCESS_DUPLEX,
                                   PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                   PIPE_UNLIMITED_INSTANCES,
                                   64 * 1024,
                                   64 * 1024,
                                   0,
                                   nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
      // Transient failure; bail if we're shutting down, else retry.
      if (!running_.load()) {
        break;
      }
      Sleep(50);
      continue;
    }

    BOOL connected =
        ConnectNamedPipe(pipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);

    // The shutdown self-connect (see stop()) trips this branch — bail out.
    if (!running_.load()) {
      connClose(reinterpret_cast<intptr_t>(pipe));
      break;
    }
    if (!connected) {
      CloseHandle(pipe);
      continue;
    }
    serveClient(reinterpret_cast<intptr_t>(pipe));
#else
    int conn = accept(listenFd_, nullptr, nullptr);
    if (conn < 0) {
      if (!running_.load()) {
        break;
      }
      if (errno != EINTR) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      continue;
    }
    // The shutdown self-connect (see stop()) trips this branch — bail out.
    if (!running_.load()) {
      close(conn);
      break;
    }
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(conn, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    serveClient(intptr_t(conn));
#endif
  }
}

void PipeServer::serveClient(intptr_t conn)
{
  // Read one command line (until '\n' or client EOF).
  std::string in;
  char chunk[4096];
  bool gotLine = false;
  while (running_.load()) {
    long got = connRead(conn, chunk, sizeof(chunk));
    if (got <= 0) {
      break; // client closed without newline → treat whatever we have as the line
    }
    in.append(chunk, chunk + got);
    size_t nl = in.find('\n');
    if (nl != std::string::npos) {
      in.erase(nl);
      gotLine = true;
      break;
    }
  }
  if (!gotLine && !in.empty()) {
    gotLine = true; // EOF-terminated command
  }
  if (!in.empty() && in.back() == '\r') {
    in.pop_back();
  }

  std::string reply;
  if (gotLine) {
    // Marshal to the main thread and block on the result.
    std::future<std::string> fut;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      // stop() has already flushed the queue, so nobody would fulfill this one.
      if (!running_.load()) {
        connClose(conn);
        return;
      }
      queue_.emplace_back();
      queue_.back().line = std::move(in);
      fut = queue_.back().reply.get_future();
    }
    reply = fut.get(); // fulfilled by drainMainThreadQueue() (or stop()).
  }

  // Frame the reply: body, then a lone "." line, then blank — "\n.\n".
  std::string framed = reply;
  if (!framed.empty() && framed.back() != '\n') {
    framed.push_back('\n');
  }
  framed += ".\n";
  connWrite(conn, framed);
  connClose(conn);
}

void PipeServer::stop()
{
  // Fulfill any pending promises so a blocked accept thread can unwind rather
  // than deadlock waiting on the main thread that's now tearing down.
  {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!running_.exchange(false)) {
      return;
    }
    for (auto &cmd : queue_) {
      try {
        cmd.reply.set_value("server shutting down");
      } catch (...) {
      }
    }
    queue_.clear();
  }
  // Wake a blocked ConnectNamedPipe / accept by self-connecting; the accept
  // loop then sees running_==false and exits.
#ifdef _WIN32
  HANDLE h = CreateFileW(widen(endpoint_).c_str(),
                         GENERIC_READ | GENERIC_WRITE,
                         0,
                         nullptr,
                         OPEN_EXISTING,
                         0,
                         nullptr);
  if (h != INVALID_HANDLE_VALUE) {
    CloseHandle(h);
  }
#else
  probeConnect(endpoint_);
#endif
  if (accept_.joinable()) {
    accept_.join();
  }
#ifndef _WIN32
  if (listenFd_ >= 0) {
    close(listenFd_);
    listenFd_ = -1;
    unlink(endpoint_.c_str());
  }
#endif
}

void PipeServer::drainMainThreadQueue()
{
  for (;;) {
    Command cmd;
    {
      std::lock_guard<std::mutex> lk(mtx_);
      if (queue_.empty()) {
        return;
      }
      cmd.line = std::move(queue_.front().line);
      cmd.reply = std::move(queue_.front().reply);
      queue_.pop_front();
    }
    std::string reply;
    try {
      reply = handler_ ? handler_(cmd.line) : std::string("no handler");
    } catch (const std::exception &e) {
      reply = std::string("ERROR ") + e.what();
    } catch (...) {
      reply = "ERROR unknown exception";
    }
    cmd.reply.set_value(std::move(reply));
  }
}

} // namespace sculptcore::debug_app
