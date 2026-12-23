// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ConfigRecord.h - --show-config and --config-out ----------*- C++ -*-===//
//
// Both print a config file: the options given, one line each in the order they
// were read, which --config reads back as the same options, and comments.
//
//  ReadFiles     the config and response files read
//  GivenLines    the options given, by where they come from
//  showConfig    prints them (--show-config; =all: the others too)
//  ReplayRecord  the file of --config-out
//
// The options given are taken from the command line (its --config and response
// files read), not from the parsed values: "given with its default value" and
// "not given" differ, an option may be given twice, and the printers of cl do
// not quote. cl's printers give the values of the options not given.
//
// The rule for a replay: every option given is an option line, but --config
// (its contents are), --show-config and --config-out themselves, and the
// options marked writesFile (OptionFiles.h), which are comments: a replay does
// not write over the results of the run. A command line that breaks a rule
// between options wrote nothing, and may break it by such an option: its record
// has them as option lines.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CONFIGRECORD_H
#define SEA_VC_TOOL_CONFIGRECORD_H

#include "FileHash.h"
#include "OptionFiles.h"
#include "OptionTokens.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Output.h"
#include "sea/Support/Stats.h"
#include "sea/Support/Version.h"
#include "sea/Support/WriteFile.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdio>
#include <optional>
#include <string>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sea::vcrun {

/// A --config option of the command line.
struct ConfigSource {
  std::string name; ///< its value
  std::string path; ///< the file it names
  size_t end;       ///< the arguments read up to its last
};

/// The real files, with the names of those opened: the config files, the files
/// they include, and the response files.
class ReadFiles : public llvm::vfs::ProxyFileSystem {
public:
  ReadFiles() : ProxyFileSystem(llvm::vfs::getRealFileSystem()) {}
  llvm::ErrorOr<std::unique_ptr<llvm::vfs::File>>
  openFileForRead(const llvm::Twine &path) override {
    names.push_back(path.str());
    return ProxyFileSystem::openFileForRead(path);
  }
  std::vector<std::string> names;
};

/// Whether \p a and \p b name one file, which need not exist.
inline bool sameFile(llvm::StringRef a, llvm::StringRef b) {
  auto place = [](llvm::StringRef name) {
    llvm::SmallString<256> path(name), dir;
    llvm::sys::fs::make_absolute(path);
    if (!llvm::sys::fs::real_path(llvm::sys::path::parent_path(path), dir)) {
      llvm::sys::path::append(dir, llvm::sys::path::filename(path));
      return dir;
    }
    return path;
  };
  return llvm::sys::fs::equivalent(a, b) || place(a) == place(b);
}

/// Something sea-vc chose: the key and value of a line of its output.
using Choice = std::pair<std::string, std::string>;

/// A comment of a config file: one line, whatever \p text holds.
inline std::string configComment(llvm::StringRef text) {
  std::string line = "# ";
  for (char c : text)
    if (c == '\n')
      line += "\\n";
    else if (c == '\r')
      line += "\\r";
    else
      line += c;
  return line;
}

/// The record of an option: its name, and what it does with files.
inline out::Record optionRecord(const llvm::cl::Option &option, bool given) {
  out::Record rec("config.option");
  rec.str("name", option.ArgStr).set("given", out::jbool(given));
  if (readsFile.on(option) || writesFile.on(option))
    rec.str("file", writesFile.on(option) ? "write" : "read");
  return rec;
}

inline std::string choiceLine(const Choice &c) {
  return configComment("chosen: " + c.first + ": " + c.second);
}

/// The values of \p options as cl prints them; none for an option it has no
/// text for (a list). cl prints to stdout only, so stdout is a temporary file
/// meanwhile (cl has no other access to a value without the option's type).
/// An empty result: there is no such file.
inline std::vector<std::optional<std::string>>
currentValues(llvm::ArrayRef<const llvm::cl::Option *> options) {
  std::FILE *file = std::tmpfile();
  if (!file)
    return {};
  llvm::outs().flush();
  const int out = ::dup(STDOUT_FILENO);
  ::dup2(::fileno(file), STDOUT_FILENO);
  for (const llvm::cl::Option *o : options) {
    o->printOptionValue(o->ArgStr.size(), /*Force=*/true);
    llvm::outs() << '\0';
  }
  llvm::outs().flush();
  ::dup2(out, STDOUT_FILENO);
  ::close(out);
  std::rewind(file);
  std::string text;
  for (int c; (c = std::fgetc(file)) != EOF;)
    text += char(c);
  std::fclose(file);
  std::vector<std::optional<std::string>> values;
  llvm::StringRef rest(text);
  for (size_t i = 0; i < options.size(); ++i) {
    llvm::StringRef line;
    std::tie(line, rest) = rest.split('\0');
    // `  --name= <value><padding> (default: <default>)`
    llvm::StringRef value =
        line.split("= ").second.rsplit(" (default: ").first.rtrim();
    if (line.empty() || value.starts_with("*"))
      values.push_back(std::nullopt);
    else if (options[i]->getValueExpectedFlag() != llvm::cl::ValueRequired &&
             (value == "0" || value == "1")) // a flag
      values.push_back(value == "1" ? "true" : "false");
    else
      values.push_back(value.str());
  }
  return values;
}

/// The options given: \p args is the command line without argv[0], --config
/// and response files read.
class GivenLines {
public:
  GivenLines(llvm::ArrayRef<const char *> args,
             llvm::ArrayRef<ConfigSource> sources) {
    size_t begin = 0;
    for (const ConfigSource &s : sources) {
      read(args.slice(begin, s.end - begin),
           "--config=" + s.name + " (" + s.path + ")");
      begin = s.end;
    }
    read(args.drop_front(begin), "the command line");
    llvm::StringSet<> later;
    for (Option &o : llvm::reverse(options))
      o.overridden = !later.insert(o.name).second &&
                     o.option->getNumOccurrencesFlag() == llvm::cl::Optional;
  }

  struct Option {
    const llvm::cl::Option *option;
    std::string name;
    std::optional<std::string> value;
    std::string from;
    bool overridden = false; ///< given again later, and the last one counts

    std::string token() const {
      return optionToken(name, value.has_value(), value.value_or(""));
    }
  };
  std::vector<Option> options;

  /// The lines; with \p dropWrites, the options that write files, and those
  /// of \p ofFiles, which need one of them, as comments.
  /// The options without a line (their value has no form in a config file) go
  /// to \p unprintable.
  std::vector<out::Record>
  lines(bool dropWrites, std::vector<std::string> &unprintable,
        llvm::ArrayRef<const llvm::cl::Option *> ofFiles = {}) const {
    // a flag without a value: the value it has
    std::vector<const llvm::cl::Option *> flags;
    for (const Option &o : options)
      flags.push_back(o.option);
    const std::vector<std::optional<std::string>> values =
        dropWrites ? std::vector<std::optional<std::string>>()
                   : currentValues(flags);
    std::vector<out::Record> lines;
    llvm::StringRef from;
    for (auto [i, o] : llvm::enumerate(options)) {
      if (o.from != from) {
        out::Record source("config.source");
        source.str("from", o.from);
        source.text = configComment("from " + o.from);
        lines.push_back(std::move(source));
        from = o.from;
      }
      out::Record rec = optionRecord(*o.option, /*given=*/true);
      if (o.value)
        rec.str("value", *o.value);
      else if (!o.overridden && i < values.size() && values[i])
        rec.str("value", *values[i]);
      rec.str("from", o.from);
      if (o.overridden)
        rec.set("overridden", out::jbool(true));
      const std::optional<std::string> line = configLine(o.token());
      if (dropWrites &&
          (writesFile.on(*o.option) || llvm::is_contained(ofFiles, o.option))) {
        rec.text = configComment("not replayed (writes files): " + o.token());
      } else if (!line) {
        unprintable.push_back(o.token());
        rec.text = configComment("no form in a config file: " + o.token());
      } else {
        rec.text = *line + (o.overridden ? "  # overridden below" : "");
      }
      lines.push_back(std::move(rec));
    }
    return lines;
  }

  /// The files the options name for reading, with the option of each.
  std::vector<std::pair<std::string, std::string>> inputs() const {
    std::vector<std::pair<std::string, std::string>> files;
    for (const Option &o : options) {
      if (!readsFile.on(*o.option) || o.overridden || !o.value)
        continue;
      llvm::SmallVector<llvm::StringRef> names{*o.value};
      if (o.option->getMiscFlags() & llvm::cl::CommaSeparated) {
        names.clear();
        llvm::StringRef(*o.value).split(names, ',');
      }
      for (llvm::StringRef name : names)
        if (!name.empty())
          files.emplace_back("--" + o.name, name.str());
    }
    return files;
  }

private:
  void read(llvm::ArrayRef<const char *> args, const std::string &from) {
    forEachOption(args, [&](llvm::StringRef name, bool hasValue,
                            const std::string &value) {
      // a --config left is refused (config-in-config, ConfigRules.h)
      if (name != "show-config" && name != "config-out" && name != "config")
        options.push_back(
            {llvm::cl::getRegisteredOptions().find(name)->second, name.str(),
             hasValue ? std::optional<std::string>(value) : std::nullopt,
             from});
      return true;
    });
  }
};

/// The options not in \p given, by name, but those of cl that print and exit.
inline std::vector<const llvm::cl::Option *>
optionsNotGiven(const GivenLines &given) {
  auto &registered = llvm::cl::getRegisteredOptions();
  const llvm::cl::OptionCategory *generic =
      registered.find("help")->second->Categories.front();
  llvm::StringSet<> names{"show-config", "config-out", "config"};
  for (const GivenLines::Option &o : given.options)
    names.insert(o.name);
  std::vector<const llvm::cl::Option *> options;
  for (auto &[name, option] : registered)
    if (!names.contains(name) &&
        !llvm::is_contained(option->Categories, generic))
      options.push_back(option);
  llvm::sort(options, [](const llvm::cl::Option *a, const llvm::cl::Option *b) {
    return a->ArgStr < b->ArgStr;
  });
  return options;
}

/// Prints the configuration: --show-config, with \p all its defaults too.
/// False after an error: an option has no line.
inline bool showConfig(out::Emitter &out, const GivenLines &given,
                       llvm::ArrayRef<Choice> choices, bool all) {
  const std::vector<const llvm::cl::Option *> defaults = optionsNotGiven(given);
  {
    out::Record rec("config");
    rec.str("version", versionString())
        .num("given", given.options.size())
        .num("defaults", defaults.size());
    rec.text =
        configComment("sea-vc configuration, " + versionString()) + "\n" +
        configComment("given: " + std::to_string(given.options.size()) +
                      ", at the default: " + std::to_string(defaults.size()) +
                      (all ? "" : " (--show-config=all prints them)"));
    out.emit(rec);
  }
  std::vector<std::string> unprintable;
  for (const out::Record &rec : given.lines(/*dropWrites=*/false, unprintable))
    out.emit(rec);
  for (const Choice &c : choices) {
    out::Record rec("config.choice");
    rec.str("name", c.first).str("value", c.second);
    rec.text = choiceLine(c);
    out.emit(rec);
  }
  if (all) {
    const std::vector<std::optional<std::string>> values =
        currentValues(defaults);
    if (values.size() != defaults.size()) {
      diag::error("vc.show-config",
                  "--show-config=all: no temporary file for the defaults");
      return false;
    }
    for (auto [o, value] : llvm::zip_equal(defaults, values)) {
      out::Record rec = optionRecord(*o, /*given=*/false);
      if (value)
        rec.str("value", *value);
      const std::string token =
          optionToken(o->ArgStr, value.has_value(), value.value_or(""));
      rec.text = configComment("default: " + token + (value ? "" : " (none)"));
      out.emit(rec);
    }
  }
  out.flush();
  for (const std::string &token : unprintable)
    diag::error("vc.config-value", token +
                                       ": a newline or <CFGDIR> in a "
                                       "value has no form in a config file");
  return unprintable.empty();
}

/// \p arg for a POSIX shell.
inline std::string shellQuote(llvm::StringRef arg) {
  if (!arg.empty() && llvm::all_of(arg, [](char c) {
        return llvm::isAlnum(c) || llvm::StringRef("-_=+./,:@%").contains(c);
      }))
    return arg.str();
  std::string s = "'";
  for (char c : arg)
    s += c == '\'' ? std::string("'\\''") : std::string(1, c);
  return s + "'";
}

/// The first line of a record, by which --config-out knows a file it may
/// replace.
inline constexpr llvm::StringLiteral kRecordTitle =
    "The options of a sea-vc run, for --config "
    "(docs/agents/sea-vc/config.md).";

/// The file of --config-out. start() writes it before the input is read, so
/// it is there however the run ends; chose() adds what the run chose.
class ReplayRecord {
public:
  /// \p argv: the command line as typed, without argv[0]; \p solvers: lines
  /// with the solvers' versions; \p configs: the config and response files
  /// read; \p refused: the options break a rule, and nothing runs;
  /// \p ofFiles: GivenLines::lines. False after an error: the record cannot
  /// be written.
  bool start(llvm::StringRef file, llvm::StringRef input,
             llvm::ArrayRef<const char *> argv, const GivenLines &given,
             llvm::ArrayRef<std::string> configs, llvm::StringRef solvers,
             bool refused, llvm::ArrayRef<const llvm::cl::Option *> ofFiles) {
    path = file.str();
    std::vector<std::pair<std::string, std::string>> files = given.inputs();
    files.insert(files.begin(), {"input", input.str()});
    auto refuse = [&](const llvm::Twine &why) {
      diag::error("vc.config-out",
                  "--config-out=" + file + ": " + why + "; give another name");
      return false;
    };
    auto isRecord = [&](llvm::StringRef name) { return sameFile(name, path); };
    if (llvm::any_of(files, [&](auto &f) { return isRecord(f.second); }) ||
        llvm::any_of(configs, isRecord))
      return refuse("the run reads this file");
    bool leavesOut = false;
    for (const GivenLines::Option &o : given.options)
      if (writesFile.on(*o.option)) {
        leavesOut |= !refused;
        if (!o.overridden && o.value && !o.value->empty() && isRecord(*o.value))
          return refuse("--" + o.name + " writes this file");
      }
    if (llvm::sys::fs::is_regular_file(path)) {
      auto old = llvm::MemoryBuffer::getFile(path);
      // an empty one (mktemp makes it) has nothing to lose
      if (!old ||
          ((*old)->getBufferSize() && (*old)->getBuffer().split('\n').first !=
                                          configComment(kRecordTitle)))
        return refuse("the file is there and is not a record of --config-out");
    }
    llvm::raw_string_ostream os(head);
    auto comment = [&](const llvm::Twine &t) {
      os << configComment(t.str()) << "\n";
    };
    comment(kRecordTitle);
    comment("Relative paths: from the directory the run was started in.");
    // a bare name would be looked up as a profile
    const bool bare =
        !file.contains('/') && llvm::sys::path::extension(file).empty();
    comment("replay: sea-vc --config=" + shellQuote((bare ? "./" : "") + path) +
            (input != "-" && input.starts_with("-") ? " -- " : " ") +
            shellQuote(input));
    if (leavesOut)
      comment("the replay leaves out the options that write files (`not "
              "replayed` below), and may end otherwise without them: to have "
              "them, add them to the replay command, with new names");
    std::string line = "command line: sea-vc";
    for (const char *a : argv)
      line += " " + shellQuote(a);
    comment(line);
    comment("version: " + versionString());
    llvm::SmallVector<llvm::StringRef> versions;
    solvers.split(versions, '\n', -1, /*KeepEmpty=*/false);
    for (llvm::StringRef v : versions)
      comment("version: " + v.trim());
    for (const auto &[option, name] : files) {
      // reading a pipe would take the input from the run
      const std::string hash =
          llvm::sys::fs::is_regular_file(name) ? sha256Of(name) : "";
      comment(option + ": " + name +
              (hash.empty() ? " (not hashed: not a regular file)"
                            : " sha256=" + hash));
    }
    std::vector<std::string> unprintable;
    for (const out::Record &rec :
         given.lines(/*dropWrites=*/!refused, unprintable, ofFiles))
      os << rec.text << "\n";
    for (const std::string &token : unprintable)
      diag::error("vc.config-value",
                  "--config-out: " + token +
                      ": a newline or <CFGDIR> in a value has no form in a "
                      "config file");
    return unprintable.empty() && write();
  }

  /// Adds \p more; a choice made again (a retry, the next part of a split)
  /// replaces the one before.
  void chose(llvm::ArrayRef<Choice> more) {
    bool changed = false;
    for (const Choice &c : more) {
      auto it = llvm::find_if(
          choices, [&](const Choice &old) { return old.first == c.first; });
      if (it == choices.end())
        choices.push_back(c);
      else if (it->second != c.second)
        it->second = c.second;
      else
        continue;
      changed = true;
    }
    if (changed && !failed)
      failed = !write();
  }
  /// The same, of the lines of \p report marked as choices.
  void chose(const stats::Report &report) {
    std::vector<Choice> more;
    for (const stats::Line &l : report.lines())
      if (l.isChoice())
        more.emplace_back(l.key().str(), l.valueText().trim().str());
    chose(more);
  }

private:
  bool write() const {
    return mlir::succeeded(writeFileAtomic(
        path,
        [&](llvm::raw_ostream &os) {
          os << head;
          for (const Choice &c : choices)
            os << choiceLine(c) << "\n";
          return mlir::success();
        },
        "vc.config-out", "--config-out"));
  }

  std::string path, head;
  std::vector<Choice> choices;
  bool failed = false;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_CONFIGRECORD_H
