# Profiles

A profile is a named set of `sea-vc` options in a file. `sea-vc` reads it
with LLVM's config-file support, the same mechanism as `clang --config`.

```bash
sea-vc p.mlir --config=seam                   # the shipped profiles/seam.cfg
sea-vc p.mlir --config=./my.cfg --timeout=60  # a file; the command line adds options
sea-vc p.mlir --config=seam --seam=false      # the command line overrides the profile
```

## Syntax

- Options are separated by whitespace or newlines, as on a command line.
- `#` starts a comment that runs to the end of the line.
- `@file` includes another file. A relative path is resolved against the
  directory of the including file, includes nest, and `<CFGDIR>` expands
  to that directory.

## Semantics

`--config` is repeatable. The options of the profiles are inserted, in the
order given, before the options of the command line. The last value of an
option counts, so a later profile overrides an earlier one and the command
line overrides every profile. List options, such as `--z3-param` and
`--log`, accumulate.

An option that acts only with another one is an error without it: a profile
with `--seam-check-timeout=30` needs `--seam-check`, in a profile or on the
command line. At a value that asks for nothing (`0`, empty, the default of a
flag) it is accepted.

`sea-vc` prints `vc.config: <resolved path>` for each profile it loads, in
order (on stderr with `--smt2`).

## Lookup

A value with a `/` or an extension is a path, relative to the current
directory. A bare name `<name>` is the file `<name>.cfg`, looked up in:

1. the directories of `$SEA_MLIR_PROFILE_PATH`, separated by colons, in
   order;
2. `<prefix>/share/sea-mlir/profiles` of an install, found relative to the
   `sea-vc` binary's real path;
3. for a `sea-vc` in a build directory, the source tree that
   `sea-mlir_SOURCE_DIR` in `<build>/CMakeCache.txt` names (read at run
   time), so that a build tree finds the shipped profiles without an
   install.

The first match wins. A profile that is not found is the error
`vc.config-not-found`, which lists the directories searched. A file that
cannot be read, or a bad include, is the error `vc.config-read`. Both exit
with status 1.

A `--config` inside a profile is handled by LLVM itself and is not printed
as `vc.config`; include other files with `@file` instead.

## Showing and replaying a configuration

`--show-config` prints the options given, each under the profile or the
command line it comes from, and exits. `--config-out=<file>` writes them to
a file that `--config` reads, with the replay command, the versions and the
hashes of the inputs as comments:

```bash
sea-vc p.mlir --config=seam --timeout=60 --show-config
sea-vc p.mlir --config=seam --timeout=60 --config-out=run.cfg
sea-vc p.mlir --config=./run.cfg   # the same run
```

[Config files](../agents/sea-vc/config.md#show-config) has both formats and
what a replay does not reproduce.

## Shipped profiles

`profiles/` is installed to `share/sea-mlir/profiles`. Its files are
examples of the format, not recommended defaults:

- `seam.cfg`: `--lower --seam`;
- `seam-wide.cfg`: `@seam.cfg` and `--seam-wide`;
- `canonical.cfg`: the canonical linear forms and a z3 tactic, opt-in
  (`--config=seam --config=canonical`; docs/Profiles.md);
- `nla.cfg`: z3's int-blasting bit-vector solver under the SAT core's SMT
  mode, for nonlinear mul / div / rem (`--config=seam-wide --config=nla`;
  a later `--z3-tactic`, as this one after `canonical`, wins).

```text
# seam-wide.cfg - an EXAMPLE sea-vc profile (sea-vc --config=seam-wide), not
# a recommended default: the defaults of sea-vc are still open.
#
# seam.cfg (included; @-paths are relative to this file), plus --seam-wide:
# wide (multi-byte) accesses stay whole under SeaM instead of being split
# into bytes by the lowering.
@seam.cfg
--seam-wide
```
