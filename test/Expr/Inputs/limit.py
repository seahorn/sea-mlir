#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Runs a command under an address-space and a CPU-time limit.

Usage: limit.py <MiB> <cpu-seconds> <command> [args...]

Scaling tests use it so that a super-linear regression fails fast (a
MemoryError, or SIGXCPU) instead of exhausting the machine.

macOS refuses to lower RLIMIT_AS (setrlimit fails with EINVAL), so there
only the CPU-time limit applies, and the script says so on stderr.
"""

import os
import resource
import sys

mib, cpu = int(sys.argv[1]), int(sys.argv[2])
if sys.platform == "darwin":
    print("limit.py: no address-space limit on macOS, CPU time only", file=sys.stderr)
else:
    resource.setrlimit(resource.RLIMIT_AS, (mib << 20, mib << 20))
resource.setrlimit(resource.RLIMIT_CPU, (cpu, cpu))
os.execvp(sys.argv[3], sys.argv[3:])
