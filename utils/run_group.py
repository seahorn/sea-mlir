# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The process groups of the runs that bench.py and output-diff.py start, and
how a timeout or a signal ends them with their child processes. Standard
library only: output-diff.py runs where bench.py's yaml is not installed."""

import os
import signal
import sys
import threading

# The process groups of the running sea-vc runs. Each run is a session of
# its own, so that the wall-clock watchdog kills the check jobs' child
# sea-vc processes (--check-inb, --split-asserts, --unroll-check-cuts) with
# their parent; the scripts forward SIGINT / SIGTERM / SIGHUP to them, as
# the terminal did when they were in the script's process group. A pid is in
# the set from its start until just after it is reaped; bench.py takes it out
# first (waitid WNOWAIT), so no signal reaches a reused pid (output-diff.py,
# and macOS, without waitid: a small window). Reentrant:
# the signal handlers take it in the main thread, a second signal inside
# the first one's handler too.
LIVE_GROUPS = set()
LIVE_LOCK = threading.RLock()
# seconds between the watchdog's SIGTERM and its SIGKILL of a run's group
KILL_GRACE = 5


def kill_group(pid, sig):
    """Sends `sig` to the process group of the run `pid` while it is live."""
    with LIVE_LOCK:
        if pid not in LIVE_GROUPS:
            return False
        try:
            os.killpg(pid, sig)
        except ProcessLookupError:
            pass
        except PermissionError:
            # macOS: EPERM once only zombies are left in the group (an exited,
            # unreaped leader); Linux signals them. The group is gone either way.
            if sys.platform != "darwin":
                raise
        return True


def forward_signals():
    """SIGINT / SIGTERM / SIGHUP go to every running sea-vc group, then to the
    handler before (KeyboardInterrupt, or the default action); a signal the
    caller ignores (nohup) stays ignored."""
    for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        prev = signal.getsignal(sig)
        if prev is signal.SIG_IGN or prev is None:
            continue

        def handler(signum, frame, prev=prev):
            with LIVE_LOCK:
                pids = list(LIVE_GROUPS)
            for pid in pids:
                try:
                    os.killpg(pid, signum)
                except ProcessLookupError:
                    pass
                except PermissionError:
                    # macOS: EPERM once only zombies are left in the group (an exited,
                    # unreaped leader); Linux signals them. The group is gone either way.
                    if sys.platform != "darwin":
                        raise
            if callable(prev):
                prev(signum, frame)
            else:
                signal.signal(signum, signal.SIG_DFL)
                os.kill(os.getpid(), signum)

        signal.signal(sig, handler)
