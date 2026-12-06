#pragma once

// Minimal subprocess with line-buffered stdout capture. The remesh debug app
// uses it to run `remesh_cli` and `node meshy_gen.mjs` out-of-process (so the
// remesher can be rebuilt without restarting the app) and stream their
// PROGRESS/RESULT/... protocol lines back. A background reader thread only
// enqueues lines; the main thread drains them, so all Scene/UI mutation stays
// single-threaded.

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sculptcore::debug_app {

class Subprocess {
public:
  Subprocess() = default;
  ~Subprocess();
  Subprocess(const Subprocess &) = delete;
  Subprocess &operator=(const Subprocess &) = delete;

  /** Launch `exe` with `args` (UTF-8), capturing stdout and stderr together.
   * A bare `exe` with no directory separator is looked up on PATH. Returns
   * false (and running() stays false) if the child could not be created. */
  bool start(const std::string &exe, const std::vector<std::string> &args);

  /** True from a successful start() until the reader thread observes child exit. */
  bool running() const
  {
    return running_.load();
  }

  /** Pop every newline-terminated stdout/stderr line captured since last call
   * (the trailing newline is stripped; \r is trimmed). */
  void drain(std::vector<std::string> &out);

  /** Valid once running() is false; -1 beforehand. On POSIX a child killed by
   * a signal reports 128 + the signal number. */
  int exitCode() const
  {
    return exitCode_.load();
  }

  /** Kill the child (and on POSIX its process group), join the reader and
   * release the process. Safe to call on the main thread. */
  void kill();

private:
  void readerLoop();
  void joinReader();
  void pushLine(std::string line);

#ifdef _WIN32
  void *proc_ = nullptr;     // HANDLE
  void *readPipe_ = nullptr; // HANDLE (parent read end; owned by reader)
#else
  int pid_ = -1;    // child pid, also its process-group id; reaped by kill()
  int readFd_ = -1; // parent read end of the stdout/stderr pipe
#endif
  std::thread reader_;
  std::mutex mtx_;
  std::deque<std::string> lines_;
  std::atomic<bool> running_{false};
  std::atomic<int> exitCode_{-1};
};

} // namespace sculptcore::debug_app
