// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AgentGuide.h - --agent guides and the docs root ----------*- C++ -*-===//
//
// Every tool's --agent guide cites the long docs as repo-relative paths
// (`docs/agents/slow-vc.md`). printAgentGuide prints the guide with two
// lines after its title that say where `docs/` is, found at run time from
// the executable's real path (symlinks resolved: Homebrew links bin/ into
// the prefix):
//
//   DOCS: <root> (...)       <root>/docs/... is a cited path
//   DOCS-WEB: <site> (...)   the web site, which follows main, and the
//                            repository docs of this release (docsRepoRef)
//
// <root> is, in order: an install, `<exe dir>/../share/doc/sea-mlir`
// when it has `docs/` (the install rules of CMakeLists.txt; the docs of
// this binary's release); a build directory, the source tree named by
// `<exe dir>/../CMakeCache.txt` (`sea-mlir_SOURCE_DIR`) when it has
// `docs/` (read at run time: no path is compiled in); else none. utils/
// reduce-test.py prints the same lines (sea-reduce-test), with the ref of
// the sea-opt it runs (`--version`); test/Tools/agent-docs.test compares.
//
// A guide with topics (AgentGuide, runAgentGuide): `--agent` prints the
// router, a short map (what the tool is for, which workflow answers which
// goal, the status codes, the topic list); `--agent=<topic>` prints one
// topic; `--agent=all` prints the router and every topic. Every topic
// ends with a pointer back to the router, so a reader whose tool output was cut
// in the middle still sees where to go. An unknown topic is an error that lists
// the topics. agentPointer is the line that --help prints first and last.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_SUPPORT_AGENTGUIDE_H
#define SEA_SUPPORT_AGENTGUIDE_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

namespace sea {
/// The site of the docs (mkdocs.yml site_url).
inline constexpr llvm::StringLiteral kDocsWebSite =
    "https://seahorn.github.io/sea-mlir/";

/// The repository's tree view; + ref + "/docs" is the docs of that ref
/// (mkdocs.yml excludes docs/design/ and docs/<Capitalized>.md from the
/// site).
inline constexpr llvm::StringLiteral kDocsRepoTree =
    "https://github.com/seahorn/sea-mlir/tree/";

/// The ref of the repository docs that match this binary: the release tag
/// `v<version>` when `git describe` at build time is exactly that tag (a
/// clean build of the tag, or -DSEA_GIT_DESCRIBE=v<version>), else "main".
std::string docsRepoRef();

/// Where the docs of a binary are.
struct DocsRoot {
  enum Kind { Install, SourceTree, None };
  Kind kind = None;
  /// the directory holding `docs/` (empty for None)
  std::string root;
};

/// The docs root of the executable at \p exePath (a real path; see the
/// file comment and sea/Support/InstallLayout.h).
DocsRoot findDocsRoot(llvm::StringRef exePath);

/// The DOCS and DOCS-WEB lines for \p d, each ending in a newline.
void printDocsLines(llvm::raw_ostream &os, const DocsRoot &d);

/// Prints \p guide: its first (title) line, the DOCS lines of the running
/// executable (\p argv0: fallback when the OS does not name it), then the
/// rest of the guide.
void printAgentGuide(llvm::raw_ostream &os, llvm::StringRef guide,
                     const char *argv0);

/// One topic of a guide.
struct AgentTopic {
  /// `slow`: what `--agent=<name>` selects (one level, no subtopics)
  llvm::StringRef name;
  /// one line, for the router's list
  llvm::StringRef summary;
  /// the topic, newline-terminated lines
  llvm::StringRef text;
};

/// A guide with a router and topics.
struct AgentGuide {
  /// the tool's name, as the reader types it (`sea-vc`)
  llvm::StringRef tool;
  /// the router: its title line, then its body (the DOCS lines are printed
  /// after the title; the topic list after the body)
  llvm::StringRef router;
  llvm::ArrayRef<AgentTopic> topics;
};

/// Prints what `--agent[=<selection>]` asks for: "" the router, "all" the
/// router and every topic, a topic's name that topic. Returns the exit
/// status: 0, or 1 for an unknown topic (the error, with the list of
/// topics, goes to \p err). \p argv0 as for printAgentGuide.
int runAgentGuide(llvm::raw_ostream &os, llvm::raw_ostream &err,
                  const AgentGuide &guide, llvm::StringRef selection,
                  const char *argv0);

/// The line that points a reader of --help (first and last) or of a usage
/// error to the guide: `Agents: start with `<tool> --agent` ...`.
std::string agentPointer(llvm::StringRef tool);
} // namespace sea

#endif // SEA_SUPPORT_AGENTGUIDE_H
