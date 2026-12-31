# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

if(NOT LLVM_EXTERNAL_LIT)
  find_program(LLVM_EXTERNAL_LIT NAMES lit llvm-lit REQUIRED)
endif()
find_program(SEA_Z3 z3)
# The command-line solvers of the optional backends' installs (tests that
# read a --smt2 query with them: REQUIRES: yices-bin / bitwuzla-bin); the
# install's own first, as for the libraries
if(YICES2_ROOT)
  find_program(SEA_YICES_SMT2 yices-smt2 HINTS ${YICES2_ROOT}/bin NO_DEFAULT_PATH)
endif()
if(BITWUZLA_ROOT)
  find_program(SEA_BITWUZLA_BIN bitwuzla HINTS ${BITWUZLA_ROOT}/bin NO_DEFAULT_PATH)
endif()

# The Lean checker of arena certificates (sea-arena-elab, sea-arena-vcheck,
# utils/arena-certify.py): its bin directory, from the environment at the
# first configure; lit also reads SEA_ARENA_LEAN at test time (feature
# arena-lean)
set(SEA_ARENA_LEAN "$ENV{SEA_ARENA_LEAN}" CACHE PATH
  "bin directory of the Lean arena checker (lit feature arena-lean)")

configure_lit_site_cfg(
  ${CMAKE_CURRENT_SOURCE_DIR}/lit.site.cfg.py.in
  ${CMAKE_CURRENT_BINARY_DIR}/lit.site.cfg.py
  MAIN_CONFIG
  ${CMAKE_CURRENT_SOURCE_DIR}/lit.cfg.py
  )

set(SEA_TEST_DEPENDS sea-opt sea-reduce sea-run sea-expr-eval sea-rewrite-bench sea-terms sea-vc sea-seam-export sea-expr-rewriter-test sea-addr-range-test sea-log-test sea-diag-test sea-timer-test sea-stats-test sea-run-mode-test sea-ack-options-test sea-option-rules-test sea-narrow-step-test sea-check-results-test sea-solver-factory-test sea-nary-marshal-test sea-z3-divrem-test sea-expr-core-test sea-expr-api-test sea-small-arith-test sea-join-cases-test sea-int-ranges-test sea-fp-math-test sea-diff-decider-test sea-uf-ackermann-test sea-fold-top-eqs-test sea-canonical-sums-test sea-arena-test sea-ptr-erase-test sea-arena-dag-test sea-arena-solveeqs-test sea-expensive-checks-test sea-wto-test sea-lcssa-test sea-unroll-ctx-test sea-inline-loops-test sea-inline-calls-test sea-inline-procs-test sea-lift-loops-test sea-promote-allocas-test sea-summarize-loops-test sea-loop-effect-test sea-loop-pair-test sea-loop-pair2-test sea-loop-effect2-test sea-block-order-test sea-fuzz-guidance-header-check sea-fuzz-map-test sea-fuzz-trace-test sea-fuzz-executor-test)
if(SEA_WITH_YICES)
  list(APPEND SEA_TEST_DEPENDS sea-seam-rules-test sea-bv-rules-test sea-store-map-test sea-memops-test sea-ackermann-test)
endif()

add_lit_testsuite(check-sea "Running the sea-mlir regression tests"
  ${CMAKE_CURRENT_BINARY_DIR}
  DEPENDS ${SEA_TEST_DEPENDS}
  )
add_lit_testsuites(SEA ${CMAKE_CURRENT_SOURCE_DIR} DEPENDS ${SEA_TEST_DEPENDS})
