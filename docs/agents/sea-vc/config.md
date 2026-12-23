# sea-vc: Config files

The details behind the `sea-vc --help` category `config` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="config"></a>CONFIG (--config=\<file\|name\>, repeatable; docs/Profiles.md): LLVM config files (as clang --config): options separated by whitespace / newlines, `#` comments, `@file` includes (nested; relative paths against the including file's directory; \<CFGDIR\> is that directory). The options of the configs are inserted, in order, before the command line's: later configs, then the command line, win (the last value of an option counts; lists accumulate). A bare name (no '/', no extension) is \<name\>.cfg, looked up in order in: the directories of $SEA\_MLIR\_PROFILE\_PATH (colon-separated), then \<prefix\>/share/sea-mlir/profiles (../share/sea-mlir/profiles from the binary's real path), then, for a build directory, the source tree's profiles/ (the tree \<build\>/CMakeCache.txt names). Anything else is a path. Not found: error vc.config-not-found (the searched directories); unreadable / a bad include: error vc.config-read; status 1. Inside a config, include another with @file (a --config=file there is LLVM's own: a path or a file name in the same directories, not printed; `--config file` with a blank is an error). A response file (@file on the command line) stands for its contents, a --config there included. Shipped examples (not recommended defaults): seam (--lower --seam), seam-wide (@seam.cfg --seam-wide), canonical (canonical sums + a z3 tactic for pure bit-vector queries; no --lower: --config=seam --config=canonical), nla (z3's int-blasting bit-vector solver under the SAT core's SMT mode, for nonlinear mul / div / rem: --z3-param=sat.smt=true --z3-param=smt.bv.solver=2 --z3-tactic=sat; no --lower: --config=seam-wide --config=nla; after canonical its --z3-tactic wins).

<a id="show-config"></a>SHOW-CONFIG (--show-config\[=all\]): prints the options given and exits; the input is not read and nothing runs. One option per line, in the order they are read: those of each --config, then the command line's, under a comment that names where they come from. An option given again later, whose last value counts, has the comment `# overridden below`. Only the options given are printed: they are few, and there are about 290 others; =all adds those as `# default: --<name>=<value>` lines (`(none)`: a list, or a value LLVM does not print). `# chosen:` lines say what the options decide, under the names of the run's own lines (vc.fold-top-eqs-status, vc.ack-own, ...), and vc.simplify, which has no line in a run: whether the VC terms are normalized, by --simplify or --seam. What depends on the program is not there.

On a command line that breaks rules between options, --show-config prints the options, then the run's errors, one per broken rule, on stderr, and exits with status 1, as the run does; `# chosen:` lines that need a valid command line are left out. Status 0: the rules hold. The rest is checked by a run only: the input and side files, z3's parameters, a solver this binary was built without. An option sea-vc does not have, or a value it cannot parse, is a usage error without a configuration. --help, --help-page and --agent win over --show-config. It writes no --config-out file.

<a id="config-out"></a>CONFIG-OUT (--config-out=\<file\>): writes the record of the run, a config file that --config reads back as the same options, and runs as without it. The record is written before the input is read, and again when the run has made its choices, so it is there after an error, a broken rule, a limit or a kill. A usage error leaves none, nor does a --config that cannot be read. Its comments: the command that replays the run, the command line as typed, the versions of sea-vc and its solvers, the sha256 of the input and of the files options name for reading (--link, --place-in, --unroll-bounds, --reach-corpus files), and `# chosen:` lines, what the run chose (vc.ptr-mode, vc.ackermann, seam.premises, check-inb.solver, ...); after a retry or in a split, the last run's.

What the option lines hold: every option given, in order, config files and response files expanded, but

- --config (its options are there instead), --show-config and --config-out;
- the options that write files (--print-lowered, --seam-trail, --check-inb-dir, --log-file, ...; `"file":"write"` in `--show-config=all --format=jsonl`): they are comments, `# not replayed (writes files): <option>`, so that a replay does not write over the results of the run. Give them again, with new names, to write the files again; a run whose job is to write files (--reach-programs) needs them to do the same job. The record then says so beside its replay command. When the options break a rule nothing was written, and they stay option lines.

When no option was left out, a replay with the same binary and files gives the same verdict and the same output, but for times and memory sizes, the names of temporary directories and the `vc.config:` lines. An option left out can have decided how the run ended: --rewrite-log refuses a query with uninterpreted functions, --reach-programs writes and solves nothing, a file that cannot be written is an error; the replay then ends otherwise. Without --log-file, the events of --log go to stderr. Not in the record: environment variables (SEA\_LOG, SEA\_LOG\_FILE, SEA\_MLIR\_PROFILE\_PATH), the working directory (relative paths are from it), the host. Compare the sha256 values before a replay: files are named, not copied. A run stopped by a time limit (--timeout, --check-inb-max-time) may stop elsewhere. The record holds paths and the whole command line: read it before sending it.

A parts job (--check-inb, --split-asserts) and the cut query of --unroll-check-cuts do not pass the two options on: the record is the job's. A value with a newline or the text \<CFGDIR\> has no form in a config file: error vc.config-value, status 1. --config-out replaces only a record (by its first line) or an empty file. It refuses any other file that is there, a file the run reads (the input, side files, config files with those they include, response files), the file of another option (--print-lowered, --log-file, ...; not one under the prefix or in the directory of an option), and a file it cannot write: error vc.config-out, status 1. When the record cannot be written again later in the run, the error is printed, the run goes on, and the exit status is the run's own.

A record:

```text
# The options of a sea-vc run, for --config (docs/agents/sea-vc/config.md).
# Relative paths: from the directory the run was started in.
# replay: sea-vc --config=./rec p.mlir
# the replay leaves out the options that write files (`not replayed` below), and may end otherwise without them: to have them, add them to the replay command, with new names
# command line: sea-vc p.mlir --config=seam --timeout 60 --print-lowered=low.mlir --config-out=rec
# version: sea-mlir 0.14.0 (v0.14.0)
# version: z3 5.5.0.0
# input: p.mlir sha256=b63f72ae...
# from --config=seam (/usr/share/sea-mlir/profiles/seam.cfg)
--lower
--seam
# from the command line
--timeout=60
# not replayed (writes files): --print-lowered=low.mlir
# chosen: vc.simplify: on
# chosen: vc.fold-top-eqs-status: on
# chosen: vc.ptr-mode: opaque
# chosen: vc.ackermann: on
# chosen: seam.premises: assumed accesses=1 conditions=1
```

## Commands

```text
  sea-vc p.mlir --config=seam    # options from a profile (CONFIG, this page);
                                 #   the command line still overrides them
  sea-vc p.mlir --config=seam --show-config
                                 # what is given, from where, what wins
  sea-vc p.mlir --config=seam --config-out=run.cfg
                                 # run, and write the record
  sea-vc p.mlir --config=./run.cfg
                                 # replay it
```

## Output

jsonl records of --show-config (`text` is the line of the text format): `config` (`version`, `given`, `defaults`: counts), `config.source` (`from`), `config.option` (`name`, `given`, \[`file`\] (`read` or `write`: its value names a file), \[`value`\], \[`from`\], \[`overridden`\]; the value of a flag is `true` or `false`), `config.choice` (`name`, `value`).

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--config=<file|name>`: Read options from a config file (LLVM config-file syntax: # comments, @file includes relative to the file); repeatable, the configs' options come before the command line's, so later ones win. A bare name (no '/', no extension) is \<name\>.cfg in $SEA\_MLIR\_PROFILE\_PATH, then \<prefix\>/share/sea-mlir/profiles, then, for a build directory, the source tree's profiles/ (docs/Profiles.md)
- `--show-config[=all]`: Print the options given, by where they come from, as lines a config file takes, and what they decide, then exit without a run; =all: also every other option with its default, as comments. Status 1 with the errors if the options break a rule
- `--config-out=<file>`: Write the options given to a file that --config reads, with the replay command, versions, input hashes and the run's choices as comments, then run
