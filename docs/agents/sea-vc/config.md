# sea-vc: Config files

The details behind the `sea-vc --help` category `config` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="config"></a>CONFIG (--config=\<file\|name\>, repeatable; docs/Profiles.md): LLVM config files (as clang --config): options separated by whitespace / newlines, `#` comments, `@file` includes (nested; relative paths against the including file's directory; \<CFGDIR\> is that directory). The options of the configs are inserted, in order, before the command line's: later configs, then the command line, win (the last value of an option counts; lists accumulate). A bare name (no '/', no extension) is \<name\>.cfg, looked up in order in: the directories of $SEA\_MLIR\_PROFILE\_PATH (colon-separated), then \<prefix\>/share/sea-mlir/profiles (../share/sea-mlir/profiles from the binary's real path), then, for a build directory, the source tree's profiles/ (the tree \<build\>/CMakeCache.txt names). Anything else is a path. Not found: error vc.config-not-found (the searched directories); unreadable / a bad include: error vc.config-read; status 1. Inside a config, include another with @file (a --config there is LLVM's own: a path or a file name in the same directories, not printed). Shipped examples (not recommended defaults): seam (--lower --seam), seam-wide (@seam.cfg --seam-wide), canonical (canonical sums + a z3 tactic for pure bit-vector queries; no --lower: --config=seam --config=canonical), nla (z3's int-blasting bit-vector solver under the SAT core's SMT mode, for nonlinear mul / div / rem: --z3-param=sat.smt=true --z3-param=smt.bv.solver=2 --z3-tactic=sat; no --lower: --config=seam-wide --config=nla; after canonical its --z3-tactic wins).

## Commands

```text
  sea-vc p.mlir --config=seam    # options from a profile (CONFIG, this page);
                                 #   the command line still overrides them
```

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--config=<file|name>`: Read options from a config file (LLVM config-file syntax: # comments, @file includes relative to the file); repeatable, the configs' options come before the command line's, so later ones win. A bare name (no '/', no extension) is \<name\>.cfg in $SEA\_MLIR\_PROFILE\_PATH, then \<prefix\>/share/sea-mlir/profiles, then, for a build directory, the source tree's profiles/ (docs/Profiles.md)
