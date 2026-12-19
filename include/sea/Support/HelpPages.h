// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- HelpPages.h - --help-page: option pages beside --help ----*- C++ -*-===//
//
// A tool's --help is the main page and stays short: agent harnesses keep
// only a few KB of a command's output (cutting the middle). Help pages
// hold the other options, each visible option on exactly one of them:
//
//   - --help: the options marked `sea::helpMain` (what the common
//     workflows run);
//   - the page of its category, `<tool> --help-page=<page>` (the
//     category's name up to its first `:`, `uf` for "uf: ... (docs/...)"):
//     every other visible option of the tool's categories (applyHelpPages
//     hides it from --help), and the options marked `sea::helpPageOnly`.
//
// A page prints its options, one entry each with the description, values
// and default, then the page's text if it has one (HelpPageText: a syntax
// block). Other hidden options (internal, debug, test knobs) are on
// no page: --help-hidden only, which lists every option. A category with
// no page option has no page. `<tool> --help-page` lists the pages; an
// unknown page, or a category without one, is an error that lists them
// (status 1). helpPagesText is the part of --help's overview that names
// every page with its gloss.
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
/// --help (it is made cl::Hidden; --help-hidden lists it). For an option
/// that would be hidden otherwise; applyHelpPages puts every unmarked
/// visible option on its page too.
struct HelpPageOnly {
  void apply(llvm::cl::Option &o) const;
};
inline constexpr HelpPageOnly helpPageOnly{};

/// A cl modifier: the option is on --help, the main page.
struct HelpMain {
  void apply(llvm::cl::Option &o) const;
};
inline constexpr HelpMain helpMain{};

/// Whether \p o was declared with helpPageOnly.
bool isHelpPageOnly(const llvm::cl::Option &o);

/// The page name of \p cat: its name up to the first ':' (the whole name
/// without one).
llvm::StringRef helpPageName(const llvm::cl::OptionCategory &cat);

/// Text that the page of \p category prints after its options (a syntax
/// block), newline-terminated lines; counted in the page's budget.
struct HelpPageText {
  const llvm::cl::OptionCategory *category;
  llvm::StringRef text;
};

/// A tool's pages: its own option categories, in the order of the list.
struct HelpPages {
  /// the tool's name, as the reader types it (`sea-vc`)
  llvm::StringRef tool;
  llvm::ArrayRef<llvm::cl::OptionCategory *> categories;
  /// text after the options of some pages
  llvm::ArrayRef<HelpPageText> texts = {};
};

/// Moves every visible option of \p pages' categories that is not marked
/// helpMain to its page (cl::Hidden). Call it once every option is
/// registered and categorized, before the command line is parsed.
void applyHelpPages(const HelpPages &pages);

/// Prints what `--help-page[=<selection>]` asks for to llvm::outs() (where
/// the cl option printers write): "" the list of pages, a page's name that
/// page. Returns the exit status: 0, or 1 for an unknown page (the error,
/// with the list, goes to \p err).
int runHelpPage(llvm::raw_ostream &err, const HelpPages &pages,
                llvm::StringRef selection);

/// The part of --help's overview that names the pages: `More options:
/// <tool> --help-page=<page> ...:` then one line per page, its name and
/// gloss (the category's title).
std::string helpPagesText(const HelpPages &pages);

} // namespace sea

#endif // SEA_SUPPORT_HELPPAGES_H
