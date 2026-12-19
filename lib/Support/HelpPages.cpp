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

static SmallPtrSet<const cl::Option *, 16> &pageOnlyOptions() {
  static SmallPtrSet<const cl::Option *, 16> set;
  return set;
}

void HelpPageOnly::apply(cl::Option &o) const {
  o.setHiddenFlag(cl::Hidden);
  pageOnlyOptions().insert(&o);
}

bool isHelpPageOnly(const cl::Option &o) {
  return pageOnlyOptions().contains(&o);
}

StringRef helpPageName(const cl::OptionCategory &cat) {
  return cat.getName().split(':').first.trim();
}

/// The options on \p cat's page, sorted by name: the visible ones and the
/// page-only ones (each once; aliases and sinks are in the map too).
static SmallVector<cl::Option *> pageOptions(const cl::OptionCategory &cat) {
  SmallVector<cl::Option *> opts;
  SmallPtrSet<cl::Option *, 32> seen;
  for (auto &entry : cl::getRegisteredOptions()) {
    cl::Option *o = entry.second;
    if (!seen.insert(o).second || !is_contained(o->Categories, &cat))
      continue;
    cl::OptionHidden h = o->getOptionHiddenFlag();
    if (h == cl::ReallyHidden || (h == cl::Hidden && !isHelpPageOnly(*o)))
      continue;
    opts.push_back(o);
  }
  llvm::sort(opts, [](const cl::Option *a, const cl::Option *b) {
    return a->ArgStr < b->ArgStr;
  });
  return opts;
}

static unsigned countPageOnly(ArrayRef<cl::Option *> opts) {
  return llvm::count_if(opts,
                        [](const cl::Option *o) { return isHelpPageOnly(*o); });
}

static void printPageList(raw_ostream &os, const HelpPages &p) {
  size_t w = 0;
  for (cl::OptionCategory *c : p.categories)
    w = std::max(w, helpPageName(*c).size());
  for (cl::OptionCategory *c : p.categories) {
    SmallVector<cl::Option *> opts = pageOptions(*c);
    StringRef name = helpPageName(*c);
    os << "  " << name;
    os.indent(w - name.size() + 2)
        << opts.size() << (opts.size() == 1 ? " option" : " options");
    if (unsigned n = countPageOnly(opts))
      os << ", " << n << " not in --help";
    os << '\n';
  }
}

int runHelpPage(raw_ostream &err, const HelpPages &p, StringRef selection) {
  raw_ostream &os = outs(); // the cl option printers write to outs()
  if (selection.empty()) {
    os << p.tool << " help pages (" << p.tool
       << " --help-page=<page>: the page's options, with those --help "
          "leaves out):\n";
    printPageList(os, p);
    os << "\nBACK: " << p.tool << " --help (the main options)\n";
    return 0;
  }
  for (cl::OptionCategory *c : p.categories) {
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
    os << "\nBACK: " << p.tool << " --help (the main options; " << p.tool
       << " --help-page lists the pages)\n";
    return 0;
  }
  err << p.tool << ": unknown --help-page '" << selection << "'; the pages ("
      << p.tool << " --help-page=<page>):\n";
  printPageList(err, p);
  return 1;
}

std::string helpPagesLine(const HelpPages &p) {
  std::string more;
  for (cl::OptionCategory *c : p.categories)
    if (countPageOnly(pageOptions(*c))) {
      if (!more.empty())
        more += ", ";
      more += helpPageName(*c).str();
    }
  std::string line =
      ("More options: `" + p.tool + " --help-page=<category>` (a heading below")
          .str();
  if (!more.empty())
    line += "; only there: " + more;
  line += "); details: docs/agents/" + p.tool.str() +
          "/<category>.md; --help-hidden: all.\n";
  return line;
}

} // namespace sea
