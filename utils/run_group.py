# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The process groups of the runs that the harnesses (bench.py, output-diff.py,
cover-diff.py, query-diff.py, encoding-diff.py, fuzz-seam.py) start, and how a
timeout or a signal ends them with their child processes. Standard library
only: output-diff.py runs where bench.py's yaml is not installed."""

import os
import signal
import subprocess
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


def run(cmd, timeout, **popen):
    """subprocess.run(cmd, capture_output=True, text=True, timeout=timeout) in a
    session of its own: its child processes (the sea-vc runs of --split-asserts,
    --check-inb, --unroll-check-cuts) end with it, on a timeout (then
    TimeoutExpired) and when it crashed and left them running. The caller's
    main calls forward_signals()."""
    with LIVE_LOCK:
        p = subprocess.Popen(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            start_new_session=True,
            **popen,
        )
        LIVE_GROUPS.add(p.pid)
    try:
        out, err = p.communicate(timeout=timeout)
        return subprocess.CompletedProcess(cmd, p.returncode, out, err)
    except subprocess.TimeoutExpired:
        # SIGTERM first: sea-vc's handler removes its job directories
        kill_group(p.pid, signal.SIGTERM)
        try:
            p.communicate(timeout=KILL_GRACE)
        except subprocess.TimeoutExpired:
            pass
        kill_group(p.pid, signal.SIGKILL)
        p.communicate()
        raise
    finally:
        # the children that are left; none in a run that ended as it should.
        # The leader is reaped already (communicate), so in theory its pid can
        # be reused and the signal reach another group: the small window above
        kill_group(p.pid, signal.SIGKILL)
        with LIVE_LOCK:
            LIVE_GROUPS.discard(p.pid)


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
