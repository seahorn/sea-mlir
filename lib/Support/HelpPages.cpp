// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- HelpPages.cpp - --help-page: option pages beside --help ------------===//

#include "sea/Support/HelpPages.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>

using namespace llvm;

namespace sea {

static SmallPtrSet<const cl::Option *, 32> &pageOnlyOptions() {
  static SmallPtrSet<const cl::Option *, 32> set;
  return set;
}

static SmallPtrSet<const cl::Option *, 32> &mainOptions() {
  static SmallPtrSet<const cl::Option *, 32> set;
  return set;
}

void HelpPageOnly::apply(cl::Option &o) const {
  o.setHiddenFlag(cl::Hidden);
  pageOnlyOptions().insert(&o);
}

void HelpMain::apply(cl::Option &o) const { mainOptions().insert(&o); }

bool isHelpPageOnly(const cl::Option &o) {
  return pageOnlyOptions().contains(&o);
}

StringRef helpPageName(const cl::OptionCategory &cat) {
  return cat.getName().split(':').first.trim();
}

/// "solvers and limits" of "solve: solvers and limits (docs/...)"
static StringRef helpPageGloss(const cl::OptionCategory &cat) {
  StringRef rest = cat.getName().split(':').second.trim();
  return rest.split(" (docs/").first.trim();
}

/// Each registered option once (aliases and sinks share the map).
static SmallVector<cl::Option *> registeredOptions() {
  SmallVector<cl::Option *> opts;
  SmallPtrSet<cl::Option *, 32> seen;
  for (auto &entry : cl::getRegisteredOptions())
    if (seen.insert(entry.second).second)
      opts.push_back(entry.second);
  return opts;
}

void applyHelpPages(const HelpPages &p) {
  for (cl::Option *o : registeredOptions()) {
    if (o->getOptionHiddenFlag() != cl::NotHidden ||
        mainOptions().contains(o) ||
        none_of(p.categories, [&](cl::OptionCategory *c) {
          return is_contained(o->Categories, c);
        }))
      continue;
    o->setHiddenFlag(cl::Hidden);
    pageOnlyOptions().insert(o);
  }
}

/// The options on \p cat's page, sorted by name.
static SmallVector<cl::Option *> pageOptions(const cl::OptionCategory &cat) {
  SmallVector<cl::Option *> opts;
  for (cl::Option *o : registeredOptions())
    if (isHelpPageOnly(*o) && is_contained(o->Categories, &cat))
      opts.push_back(o);
  llvm::sort(opts, [](const cl::Option *a, const cl::Option *b) {
    return a->ArgStr < b->ArgStr;
  });
  return opts;
}

/// The categories with a page (at least one page option).
static SmallVector<cl::OptionCategory *> pages(const HelpPages &p) {
  SmallVector<cl::OptionCategory *> out;
  for (cl::OptionCategory *c : p.categories)
    if (!pageOptions(*c).empty())
      out.push_back(c);
  return out;
}

static void printPageList(raw_ostream &os, const HelpPages &p) {
  SmallVector<cl::OptionCategory *> cats = pages(p);
  size_t w = 0;
  for (cl::OptionCategory *c : cats)
    w = std::max(w, helpPageName(*c).size());
  for (cl::OptionCategory *c : cats) {
    StringRef name = helpPageName(*c);
    os << "  " << name;
    os.indent(w - name.size() + 2) << helpPageGloss(*c) << '\n';
  }
}

int runHelpPage(raw_ostream &err, const HelpPages &p, StringRef selection) {
  raw_ostream &os = outs(); // the cl option printers write to outs()
  if (selection.empty()) {
    os << p.tool << " help pages (" << p.tool
       << " --help-page=<page>: the options of that category --help leaves "
          "out):\n";
    printPageList(os, p);
    os << "\nBACK: " << p.tool << " --help (the main options)\n";
    return 0;
  }
  for (cl::OptionCategory *c : pages(p)) {
    if (helpPageName(*c) != selection)
      continue;
    SmallVector<cl::Option *> opts = pageOptions(*c);
    size_t w = 0;
    for (cl::Option *o : opts)
      w = std::max(w, o->getOptionWidth());
    os << p.tool << " --help-page=" << c->getName() << "\n\n";
    os.flush();
    for (cl::Option *o : opts)
      o->printOptionInfo(w);
    for (const HelpPageText &t : p.texts)
      if (t.category == c)
        os << '\n' << t.text;
    os << "\nBACK: " << p.tool << " --help (the main options; " << p.tool
       << " --help-page lists the pages)\n";
    return 0;
  }
  for (cl::OptionCategory *c : p.categories)
    if (helpPageName(*c) == selection) {
      err << p.tool << ": the category '" << selection
          << "' has no help page: its options are all in " << p.tool
          << " --help; the pages (" << p.tool << " --help-page=<page>):\n";
      printPageList(err, p);
      return 1;
    }
  err << p.tool << ": unknown --help-page '" << selection << "'; the pages ("
      << p.tool << " --help-page=<page>):\n";
  printPageList(err, p);
  return 1;
}

std::string helpPagesText(const HelpPages &p) {
  std::string text;
  raw_string_ostream os(text);
  os << "More options: `" << p.tool
     << " --help-page=<page>` (details: docs/agents/" << p.tool
     << "/<page>.md; --help-hidden: every option, internal too):\n";
  printPageList(os, p);
  return text;
}

} // namespace sea
