// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- JobDirCleanup.h - a job's files on a fatal exit ----------*- C++ -*-===//
//
// The directories of the part jobs (sea-vc --check-inb, --split-asserts and
// the other check jobs; docs/design/CheckInb.md, "The manifest") that the
// job removes when it ends: its temporary job directory and the staging
// sibling of --check-inb-dir; and the temporary files of a round of
// --unroll-check-cuts (CutCheck.h). A normal return removes them (the
// job's scope_exit); this header covers the ends that do not unwind:
//
//  - SIGINT, SIGTERM, SIGHUP: a handler in front of the previous one (LLVM's,
//    InitLLVM) kills the running child (a part or a cut round: SIGKILL,
//    then waitpid), removes the directories and files and calls the
//    previous handler, which ends the process as the signal would;
//  - the fatal exits of sea-vc (the --mem-limit hit, a z3 memout outside a
//    check, a --max-rss / --max-nodes budget): they call removeNow() before
//    _exit.
//
// The child is known to the handler from its start to its reaping
// (executeTracked): the three signals are blocked from before the spawn
// until the child is recorded, the wait does not reap (waitid WNOWAIT),
// and the record is cleared, with the signals blocked again, before the
// zombie is reaped. So a signal never misses a running child, and never
// kills a reaped one's pid (which the system may have given to another
// process). A signal that arrives while blocked runs the handler when the
// mask is restored. The child inherits the blocked mask (LLVM's spawn sets
// no mask); sea-vc unblocks the three at its start (unblockOnStart).
//
// SIGKILL cannot be caught: a killed job leaves its directories, holding
// the parts it wrote and not yet ran (the job writes them lazily, a bounded
// window ahead of the running part).
//
// removeNow() runs in a signal handler: no allocation, no locks. The paths
// are copied into fixed buffers when registered; a directory holds files
// only (the parts, their outputs, the manifest), removed with unlinkat and
// getdents64 (Linux; elsewhere opendir / readdir, best effort), then the
// directory itself. A subdirectory, which the job never makes, stays, and
// so does the directory.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_JOBDIRCLEANUP_H
#define SEA_VC_TOOL_JOBDIRCLEANUP_H

#include <atomic>
#include <csignal>
#include <cstring>
#include <string>

#include <cerrno>
#include <optional>

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Program.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif

namespace sea::jobdir {

/// The paths a job may register: its temporary job directory and the
/// staging sibling of --<job>-dir (directories), and the three files of a
/// cut round (files: from CutQuery on).
enum Slot : unsigned {
  TempJobDir = 0,
  Stage = 1,
  CutQuery = 2,
  CutOutput = 3,
  CutErrors = 4,
  kSlots = 5
};

inline constexpr size_t kPathMax = 4096;

struct State {
  char path[kSlots][kPathMax] = {};
  std::atomic<bool> live[kSlots] = {};
  /// the running part's process (0: none)
  std::atomic<pid_t> child{0};
  /// the actions before ours, called after the cleanup
  struct sigaction prev[3];
  /// the signals ignored when the process started (noteInherited): no
  /// handler of ours, the signal stays ignored
  bool ignored[3] = {};
  bool installed = false;
};

inline State &state() {
  static State s;
  return s;
}

inline constexpr int kSignals[3] = {SIGINT, SIGTERM, SIGHUP};

/// Removes \p dir: its files, then itself. Async-signal-safe on Linux.
inline void removeDirNow(const char *dir) {
#ifdef __linux__
  int fd = ::open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd >= 0) {
    // rescan until a pass removes nothing: entries removed during a scan
    // may move the ones not read yet
    for (int pass = 0; pass < 64; ++pass) {
      bool removed = false;
      (void)::lseek(fd, 0, SEEK_SET);
      alignas(8) char buf[8192];
      for (;;) {
        long n = ::syscall(SYS_getdents64, fd, buf, sizeof(buf));
        if (n <= 0)
          break;
        for (long off = 0; off < n;) {
          // struct linux_dirent64: ino (8), off (8), reclen (2), type (1),
          // name
          unsigned short reclen;
          std::memcpy(&reclen, buf + off + 16, sizeof(reclen));
          const char *name = buf + off + 19;
          if (!(name[0] == '.' &&
                (name[1] == 0 || (name[1] == '.' && name[2] == 0))))
            removed |= ::unlinkat(fd, name, 0) == 0;
          off += reclen;
        }
      }
      if (!removed)
        break;
    }
    ::close(fd);
  }
#else
  if (DIR *d = ::opendir(dir)) {
    int fd = ::dirfd(d);
    while (struct dirent *e = ::readdir(d))
      if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, ".."))
        (void)::unlinkat(fd, e->d_name, 0);
    ::closedir(d);
  }
#endif
  (void)::rmdir(dir);
}

/// Kills the running part and removes every registered directory.
/// Async-signal-safe (Linux); also called before sea-vc's fatal _exit.
inline void removeNow() {
  State &s = state();
  if (pid_t pid = s.child.exchange(0); pid > 0) {
    (void)::kill(pid, SIGKILL);
    (void)::waitpid(pid, nullptr, 0);
  }
  for (unsigned k = 0; k < kSlots; ++k) {
    if (!s.live[k].exchange(false))
      continue;
    if (k >= CutQuery)
      (void)::unlink(s.path[k]);
    else
      removeDirNow(s.path[k]);
  }
}

inline void onSignal(int sig, siginfo_t *info, void *ctx) {
  removeNow();
  State &s = state();
  for (unsigned k = 0; k < 3; ++k) {
    if (kSignals[k] != sig)
      continue;
    const struct sigaction &p = s.prev[k];
    // the previous action, ours removed: LLVM's ends the process (it
    // restores the default action and raises the signal again)
    (void)::sigaction(sig, &p, nullptr);
    if (p.sa_flags & SA_SIGINFO) {
      if (p.sa_sigaction)
        p.sa_sigaction(sig, info, ctx);
      return;
    }
    if (p.sa_handler == SIG_IGN)
      return;
    if (p.sa_handler == SIG_DFL) {
      (void)::raise(sig);
      return;
    }
    p.sa_handler(sig);
    return;
  }
}

/// Records the signals the process inherited as ignored (nohup's SIGHUP, a
/// background job's SIGINT); call before any handler is installed
/// (InitLLVM installs LLVM's, which then hide the inherited action).
inline void noteInherited() {
  State &s = state();
  for (unsigned k = 0; k < 3; ++k) {
    struct sigaction cur;
    if (::sigaction(kSignals[k], nullptr, &cur) == 0 &&
        !(cur.sa_flags & SA_SIGINFO) && cur.sa_handler == SIG_IGN)
      s.ignored[k] = true;
  }
}

/// Our handlers, in front of the current ones (once per process), for the
/// signals not inherited as ignored.
inline void installHandlers() {
  State &s = state();
  if (s.installed)
    return;
  s.installed = true;
  for (unsigned k = 0; k < 3; ++k) {
    if (s.ignored[k])
      continue;
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = onSignal;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    if (::sigaction(kSignals[k], &sa, &s.prev[k]) != 0)
      std::memset(&s.prev[k], 0, sizeof(s.prev[k]));
  }
}

/// \p dir goes on a fatal end from now on (until untrack). A path too long
/// for the buffer is not tracked (returns false).
inline bool track(Slot k, const std::string &dir) {
  State &s = state();
  s.live[k].store(false);
  if (dir.size() + 1 > kPathMax)
    return false;
  std::memcpy(s.path[k], dir.c_str(), dir.size() + 1);
  s.live[k].store(true);
  return true;
}

inline void untrack(Slot k) { state().live[k].store(false); }

/// The running part's process (0 when it ended).
inline void setChild(pid_t pid) { state().child.store(pid); }

/// SIGINT, SIGTERM and SIGHUP blocked in this thread for the object's life.
class SignalsBlocked {
public:
  SignalsBlocked() {
    sigset_t set;
    sigemptyset(&set);
    for (int sig : kSignals)
      sigaddset(&set, sig);
    (void)::pthread_sigmask(SIG_BLOCK, &set, &old);
  }
  ~SignalsBlocked() { (void)::pthread_sigmask(SIG_SETMASK, &old, nullptr); }
  SignalsBlocked(const SignalsBlocked &) = delete;
  SignalsBlocked &operator=(const SignalsBlocked &) = delete;

private:
  sigset_t old;
};

/// Unblocks the three signals: a child of executeTracked starts with them
/// blocked (sea-vc calls this first in main).
inline void unblockOnStart() {
  sigset_t set;
  sigemptyset(&set);
  for (int sig : kSignals)
    sigaddset(&set, sig);
  (void)::pthread_sigmask(SIG_UNBLOCK, &set, nullptr);
}

/// As llvm::sys::ExecuteAndWait (no time limit), the child known to the
/// signal cleanup from its spawn to its reaping (see the header comment).
/// Returns its exit code, -1 when it did not run (\p err says why), -2
/// when it crashed or was killed.
inline int
executeTracked(llvm::StringRef program, llvm::ArrayRef<llvm::StringRef> args,
               llvm::ArrayRef<std::optional<llvm::StringRef>> redirects,
               std::string *err) {
  llvm::sys::ProcessInfo pi;
  {
    SignalsBlocked blocked;
    bool failedExec = false;
    pi = llvm::sys::ExecuteNoWait(program, args, std::nullopt, redirects, 0,
                                  err, &failedExec);
    if (failedExec || pi.Pid == llvm::sys::ProcessInfo::InvalidPid)
      return -1;
    setChild(pi.Pid);
  }
  // signals unblocked: wait for the exit, leaving the zombie (its pid
  // stays the child's)
  siginfo_t info;
  while (::waitid(P_PID, pi.Pid, &info, WEXITED | WNOWAIT) < 0 &&
         errno == EINTR)
    ;
  SignalsBlocked blocked;
  setChild(0);
  return llvm::sys::Wait(pi, std::nullopt, err).ReturnCode;
}

} // namespace sea::jobdir

#endif // SEA_VC_TOOL_JOBDIRCLEANUP_H
