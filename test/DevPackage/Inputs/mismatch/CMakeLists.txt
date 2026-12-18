# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# A project that found another MLIR before sea-mlir (test/DevPackage):
# find_package(SeaMLIR) must refuse it.
cmake_minimum_required(VERSION 3.20.0)
project(sea-ext-mismatch LANGUAGES NONE)
find_package(MLIR REQUIRED CONFIG)
find_package(SeaMLIR REQUIRED CONFIG)
