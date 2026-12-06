#include "subprocess.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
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

/** Quote one argument for a Windows command line (CommandLineToArgvW rules):
 * wrap in double quotes, backslash-escape embedded quotes and the run of
 * backslashes preceding them. */
std::wstring quoteArg(const std::wstring &a)
{
  // Empty / contains-special → quote; mirror CommandLineToArgvW escaping.
  bool needs = a.empty();
  for (wchar_t c : a) {
    if (c == L' ' || c == L'\t' || c == L'"') {
      needs = true;
      break;
    }
  }
  if (!needs) {
    return a;
  }
  std::wstring out = L"\"";
  for (size_t i = 0; i < a.size(); i++) {
    int slashes = 0;
    while (i < a.size() && a[i] == L'\\') {
      slashes++;
      i++;
    }
    if (i == a.size()) {
      out.append(size_t(slashes) * 2, L'\\'); // double trailing slashes before "
      break;
    } else if (a[i] == L'"') {
      out.append(size_t(slashes) * 2 + 1, L'\\'); // escape the slashes + the quote
      out.push_back(L'"');
    } else {
      out.append(size_t(slashes), L'\\');
      out.push_back(a[i]);
    }
  }
  out.push_back(L'"');
  return out;
}
#endif

} // namespace

Subprocess::~Subprocess()
{
  kill();
}

#ifdef _WIN32

bool Subprocess::start(const std::string &exe, const std::vector<std::string> &args)
{
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;

  HANDLE rd = nullptr, wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 0)) {
    return false;
  }
  // The parent's read end must NOT be inherited by the child.
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

  std::wstring cmd = quoteArg(widen(exe));
  for (const auto &a : args) {
    cmd += L' ';
    cmd += quoteArg(widen(a));
  }
  std::vector<wchar_t> buf(cmd.begin(), cmd.end());
  buf.push_back(0);

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = wr;
  si.hStdError = wr;
  si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

  PROCESS_INFORMATION pi{};
  // lpApplicationName=nullptr → the OS resolves argv[0] from the (quoted)
  // command line, doing a PATH search + ".exe" append. That lets us launch both
  // a full path (remesh_cli.exe) and a bare program on PATH (node) uniformly.
  BOOL ok = CreateProcessW(nullptr,
                           buf.data(),
                           nullptr,
                           nullptr,
                           /*bInheritHandles=*/TRUE,
                           CREATE_NO_WINDOW,
                           nullptr,
                           nullptr,
                           &si,
                           &pi);
  // Parent never writes the child's stdout; close our copy so the reader sees
  // EOF when the child exits (else ReadFile blocks forever).
  CloseHandle(wr);
  if (!ok) {
    CloseHandle(rd);
    return false;
  }
  CloseHandle(pi.hThread);

  proc_ = pi.hProcess;
  readPipe_ = rd;
  running_.store(true);
  exitCode_.store(-1);
  reader_ = std::thread(&Subprocess::readerLoop, this);
  return true;
}

#else

bool Subprocess::start(const std::string &exe, const std::vector<std::string> &args)
{
  int fds[2];
  if (pipe(fds) != 0) {
    return false;
  }
  // Both ends close on exec; the child keeps only the dup2'd stdout/stderr.
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(fds[1], F_SETFD, FD_CLOEXEC);

  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&fa, fds[1], STDERR_FILENO);

  // A fresh process group lets kill() take down anything the child spawned
  // that still holds the pipe's write end (else the reader never sees EOF).
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
  posix_spawnattr_setpgroup(&attr, 0);

  std::vector<std::string> owned;
  owned.reserve(args.size() + 1);
  owned.push_back(exe);
  owned.insert(owned.end(), args.begin(), args.end());
  std::vector<char *> argv;
  for (auto &s : owned) {
    argv.push_back(s.data());
  }
  argv.push_back(nullptr);

  pid_t pid = -1;
  int rc = posix_spawnp(&pid, exe.c_str(), &fa, &attr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  posix_spawnattr_destroy(&attr);
  close(fds[1]); // see the Windows path: the reader needs EOF on child exit
  if (rc != 0) {
    close(fds[0]);
    return false;
  }

  pid_ = int(pid);
  readFd_ = fds[0];
  running_.store(true);
  exitCode_.store(-1);
  reader_ = std::thread(&Subprocess::readerLoop, this);
  return true;
}

#endif

void Subprocess::pushLine(std::string line)
{
  if (!line.empty() && line.back() == '\r') {
    line.pop_back();
  }
  std::lock_guard<std::mutex> lk(mtx_);
  lines_.push_back(std::move(line));
}

void Subprocess::readerLoop()
{
  char chunk[4096];
  std::string partial;
  for (;;) {
#ifdef _WIN32
    DWORD got = 0;
    BOOL ok = ReadFile(static_cast<HANDLE>(readPipe_), chunk, sizeof(chunk), &got, nullptr);
    if (!ok || got == 0) {
      break; // EOF / broken pipe → child closed stdout
    }
#else
    ssize_t got = read(readFd_, chunk, sizeof(chunk));
    if (got < 0 && errno == EINTR) {
      continue;
    }
    if (got <= 0) {
      break;
    }
#endif
    partial.append(chunk, chunk + got);
    size_t nl;
    while ((nl = partial.find('\n')) != std::string::npos) {
      pushLine(partial.substr(0, nl));
      partial.erase(0, nl + 1);
    }
  }
  if (!partial.empty()) {
    pushLine(std::move(partial));
  }

#ifdef _WIN32
  HANDLE proc = static_cast<HANDLE>(proc_);
  if (proc) {
    WaitForSingleObject(proc, INFINITE);
    DWORD code = 0;
    if (GetExitCodeProcess(proc, &code)) {
      exitCode_.store(int(code));
    }
  }
#else
  // WNOWAIT leaves the child a zombie, so its pid (and process group) cannot be
  // recycled before kill() signals and reaps it.
  siginfo_t info{};
  int rc;
  do {
    rc = waitid(P_PID, id_t(pid_), &info, WEXITED | WNOWAIT);
  } while (rc != 0 && errno == EINTR);
  if (rc == 0) {
    exitCode_.store(info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status);
  }
#endif
  running_.store(false);
}

void Subprocess::drain(std::vector<std::string> &out)
{
  std::lock_guard<std::mutex> lk(mtx_);
  while (!lines_.empty()) {
    out.push_back(std::move(lines_.front()));
    lines_.pop_front();
  }
}

void Subprocess::joinReader()
{
  if (reader_.joinable()) {
    reader_.join();
  }
}

void Subprocess::kill()
{
#ifdef _WIN32
  HANDLE proc = static_cast<HANDLE>(proc_);
  if (proc && running_.load()) {
    TerminateProcess(proc, 1); // unblocks the reader's ReadFile via pipe close
  }
  joinReader();
  if (readPipe_) {
    CloseHandle(static_cast<HANDLE>(readPipe_));
    readPipe_ = nullptr;
  }
  if (proc_) {
    CloseHandle(static_cast<HANDLE>(proc_));
    proc_ = nullptr;
  }
#else
  if (pid_ > 0 && running_.load()) {
    ::kill(-pid_, SIGKILL); // the whole group, so no grandchild holds the pipe
  }
  joinReader();
  if (pid_ > 0) {
    waitpid(pid_, nullptr, 0);
    pid_ = -1;
  }
  if (readFd_ >= 0) {
    close(readFd_);
    readFd_ = -1;
  }
#endif
}

} // namespace sculptcore::debug_app
