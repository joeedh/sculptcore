#pragma once

// Command server for the remesh debug app: a Win32 named pipe on Windows, a
// Unix-domain socket elsewhere. An accept thread reads one command line per
// client connection and hands it to the MAIN thread (via a queue drained each
// frame), waits for the reply, writes it back framed with a "\n.\n" terminator
// line, and disconnects. The command handler runs on the main thread, so it can
// freely touch Scene / the app state; the accept thread never does. This is the
// agent-facing control channel (see tools/remesh_dbg.mjs).

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>

namespace sculptcore::debug_app {

class PipeServer {
public:
  using Handler = std::function<std::string(const std::string &line)>;

  PipeServer() = default;
  ~PipeServer();
  PipeServer(const PipeServer &) = delete;
  PipeServer &operator=(const PipeServer &) = delete;

  /** Returns the endpoint the app listens on. On Windows this is
   * `\\.\pipe\sculpt-remesh-debug`. Elsewhere it is
   * `$XDG_RUNTIME_DIR/sculpt-remesh-debug.sock`, or
   * `/tmp/sculpt-remesh-debug-<uid>.sock` when XDG_RUNTIME_DIR is unset. */
  static std::string defaultEndpoint();

  /** Start the accept thread on `endpoint` (a pipe name or socket path, UTF-8).
   * `handler` is invoked on the main thread for each command line and returns
   * the reply body (the "\n.\n" terminator is appended by the server). On
   * POSIX, fails if another live server already owns the socket path. */
  bool start(const std::string &endpoint, Handler handler);
  void stop();

  /** Execute all queued commands on the calling (main) thread and fulfill each
   * reply promise so the accept thread can respond. Call once per frame. */
  void drainMainThreadQueue();

  bool running() const
  {
    return running_.load();
  }

private:
  struct Command {
    std::string line;
    std::promise<std::string> reply;
  };
  void acceptLoop();
  void serveClient(intptr_t conn);

  std::string endpoint_;
  Handler handler_;
  std::thread accept_;
  std::mutex mtx_;
  std::deque<Command> queue_;
  std::atomic<bool> running_{false};
#ifndef _WIN32
  int listenFd_ = -1;
#endif
};

} // namespace sculptcore::debug_app
