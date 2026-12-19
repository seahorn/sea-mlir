// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- HelpPages.h - --help-page: option pages beside --help ----*- C++ -*-===//
//
// A tool's --help is the main option reference and stays short: agent
// harnesses keep only a few KB of a command's output. Help pages hold the
// rest. Every option category of a tool is a page, named by the
// category's name up to its first `:` (`uf` for "uf: ... (docs/...)");
// `<tool> --help-page=<page>` prints the category's options, one entry
// each with its full description, values and default:
//
//   - the options --help lists (visible), and
//   - the options marked `sea::helpPageOnly`: on their category's page,
//     not in --help (cl::Hidden, so --help-hidden still lists them).
//
// Other hidden options (internal, debug, test knobs) are on no page:
// --help-hidden only. `<tool> --help-page` lists the pages; an unknown
// page is an error that lists them (status 1). helpPagesLine is the line
// --help prints near its top: how to reach the pages and which pages hold
// options --help leaves out.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_SUPPORT_HELPPAGES_H
#define SEA_SUPPORT_HELPPAGES_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

namespace sea {

/// A cl modifier: the option is on its category's help page, not in
/// --help (it is made cl::Hidden; --help-hidden lists it).
struct HelpPageOnly {
  void apply(llvm::cl::Option &o) const;
};
inline constexpr HelpPageOnly helpPageOnly{};

/// Whether \p o was declared with helpPageOnly.
bool isHelpPageOnly(const llvm::cl::Option &o);

/// The page name of \p cat: its name up to the first ':' (the whole name
/// without one).
llvm::StringRef helpPageName(const llvm::cl::OptionCategory &cat);

/// A tool's pages: its own option categories, in the order of the list.
struct HelpPages {
  /// the tool's name, as the reader types it (`sea-vc`)
  llvm::StringRef tool;
  llvm::ArrayRef<llvm::cl::OptionCategory *> categories;
};

/// Prints what `--help-page[=<selection>]` asks for to llvm::outs() (where
/// the cl option printers write): "" the list of pages, a page's name that
/// page. Returns the exit status: 0, or 1 for an unknown page (the error,
/// with the list, goes to \p err).
int runHelpPage(llvm::raw_ostream &err, const HelpPages &pages,
                llvm::StringRef selection);

/// The line of --help that names the pages: `More options: <tool>
/// --help-page=<page> ...`, newline-terminated; it names the pages with
/// options --help leaves out.
std::string helpPagesLine(const HelpPages &pages);

} // namespace sea

#endif // SEA_SUPPORT_HELPPAGES_H
