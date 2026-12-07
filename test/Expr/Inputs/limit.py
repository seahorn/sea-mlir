#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Runs a command under an address-space and a CPU-time limit (Linux).

Usage: limit.py <MiB> <cpu-seconds> <command> [args...]

Scaling tests use it so that a super-linear regression fails fast (a
MemoryError, or SIGXCPU) instead of exhausting the machine.
"""

import os
import resource
import sys

mib, cpu = int(sys.argv[1]), int(sys.argv[2])
resource.setrlimit(resource.RLIMIT_AS, (mib << 20, mib << 20))
resource.setrlimit(resource.RLIMIT_CPU, (cpu, cpu))
os.execvp(sys.argv[3], sys.argv[3:])
