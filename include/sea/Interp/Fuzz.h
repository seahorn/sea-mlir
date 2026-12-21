// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Fuzz.h - greybox fuzzing over the interpreter ------------*- C++ -*-===//
//
// sea-run --fuzz (docs/reference/fuzzing.md): runs one program many times
// in-process, each trial on nondet values made by mutating a corpus entry,
// and keeps an input that reaches new coverage (a block, an edge between
// blocks, an assume that held) as a corpus entry. The interpreter is the
// golden semantics, so a trial is a concrete run of the same model the VC
// encodes.
//
// A corpus entry is a list of assignments in sea-run's --input syntax: a
// nondet site's value (`<site>=<value>`) or a memory cell's
// (`<site>@<addr>=<value>`, `<site>@<object>+<offset>=<value>`). A corpus
// file holds one per line; it may also hold the `nondet:` and `memread:`
// lines of a sea-run or sea-vc output, so a saved run is a seed.
//
// A site has one value per (site, context) and trial, as with --input: a
// site in a loop gets one per iteration context (`7@[3,0]=<value>`), so
// every trial replays through --input-file.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZ_H
#define SEA_INTERP_FUZZ_H

#include "sea/Interp/Interpreter.h"
#include "sea/Support/Assume.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace sea {

namespace out {
class Emitter;
} // namespace out

/// One assignment: the value of a nondet site (`cell` empty) or of a memory
/// cell of the memory created at `site` (`cell`: the address in unsigned
/// decimal, or `<object>+<offset>` with the offset in unsigned decimal, as
/// InputSource::setCell keys it), in one context (`ctx`, ctxText: `[3,0]`)
/// or, `ctx` empty, in every context.
struct Assignment {
  uint64_t site = 0;
  std::string cell;
  std::string value;
  std::string ctx = {};
  /// Read from a `nondet:` / `memread:` record of a saved run (not a
  /// hand-written line): the same key may repeat there, last wins.
  bool record = false;
  /// A `nondet:` record's callee= field (empty: none), and the line of the
  /// corpus file it came from (0: not from a file).
  std::string callee = {};
  unsigned line = 0;
  /// A row of a sea.uf function (`fn.<name>@<args>=<value>`,
  /// docs/design/UninterpretedFunctions.md, section 7): the function's
  /// name; `cell` then holds the arguments (ufArgsKey: unsigned decimal
  /// bits, comma-separated) and `site` and `ctx` are unused.
  std::string fn = {};
};

/// The input sites of a program by name: a value site by its callee
/// (sea.nondet, sea.struct.nondet), a memory site by its sea.mem.nondet
/// name (sea.memhavoc has none). An unrolled copy shares its site and
/// callee with the original.
struct SiteNames {
  std::map<std::string, std::set<uint64_t>> values, memories;
  /// value site -> its callees (one, unless the program is malformed)
  std::map<uint64_t, std::set<std::string>> valueCallees;
  /// A memory site (sea.mem.nondet, sea.memhavoc): abstract (indexed by
  /// !sea.ptr: its cells are keyed <object>+<offset>) and its cell width.
  struct Memory {
    bool abstract = false;
    unsigned cellWidth = 0;
  };
  std::map<uint64_t, Memory> memorySites;

  static SiteNames of(ProgramOp program);
  /// The one value (memory: memory) site named `name`; an unknown name or
  /// one of several sites is an error naming the candidates.
  mlir::LogicalResult resolve(llvm::StringRef name, bool memory, uint64_t &site,
                              std::string &error) const;
};

/// Parses `<site>=<value>`, `<site>@<addr>=<value>` or
/// `<site>@<object>+<offset>=<value>` (the --input syntax), each with an
/// optional context after the site: `<site>@[3,0]=<value>`,
/// `<site>@[3,0]@<addr>=<value>` (docs/design/Unroll.md; `[]` is the empty
/// context). With `names`, the site may also be a name (SiteNames::resolve;
/// a cell key names a memory site); a site of decimal digits is a site
/// number, never a name. A row of a sea.uf function is
/// `fn.<name>@<arg>[,<arg>...]=<value>`: the arguments' bits, unsigned
/// decimal or 0x hex (no sign: bits, as in fnval: lines), the value as a
/// site's (Assignment::fn). On failure, `error` is the expected syntax or
/// why the name does not resolve.
mlir::LogicalResult parseAssignment(llvm::StringRef text, Assignment &out,
                                    std::string &error,
                                    const SiteNames *names = nullptr);

/// Gives each assignment to `source` (set / setCell).
void addAssignments(InputSource &source, llvm::ArrayRef<Assignment> as);

/// A corpus file: its assignments, and the number of `key: ...` lines of a
/// saved run that are not inputs (program:, status:, ...), skipped.
struct CorpusEntryText {
  std::string name; // the file
  std::vector<Assignment> assignments;
  unsigned skippedLines = 0;
  /// memread records of a placed run keyed by their obj= as the cell
  /// <object>+<offset> of an abstract memory (parseCorpusText)
  unsigned placedReads = 0;
};

/// How corpus lines name sites. `names`: hand-written lines may name a
/// site (parseAssignment). `byCallee` (needs `names`): a `nondet:` record
/// gets the site its callee= names (SiteNames::resolve), not its site=,
/// for a saved run of another program; `memread:` records have no callee
/// and are an error then.
struct CorpusNames {
  const SiteNames *names = nullptr;
  bool byCallee = false;
};

/// Parses a corpus file's text: one assignment per line in --input syntax,
/// or a `nondet: site=.. value=..` / `memread: site=.. addr=.. value=..`
/// record line; blank lines and `#` comments are skipped, as are other
/// `key: ...` lines (counted). Anything else is an error (with its line);
/// so is a JSON object line (a --format=jsonl run: convert with jq -r
/// .text). With `names`, a memread record of a placed run (sea-vc --lower)
/// for an abstract memory site of this program is keyed by its
/// obj=&<o>[<i>] as the cell <o>+<i>; one without obj=, or whose width= is
/// not the memory's cell width, is an error naming the cause.
mlir::LogicalResult parseCorpusText(llvm::StringRef text, CorpusEntryText &out,
                                    std::string &error, CorpusNames names = {});

/// Reads corpus files: a file, or every regular file of a directory (not
/// recursive), in name order.
mlir::LogicalResult readCorpus(llvm::StringRef path,
                               std::vector<CorpusEntryText> &out,
                               std::string &error, CorpusNames names = {});

/// Warns interp.input-callee-mismatch for each `nondet:` record of `entry`
/// whose callee= is not the callee of that value site of the program (or
/// that names no value site of it): a saved run of another program applied
/// by site number. Returns the number of such lines.
unsigned checkInputCallees(const SiteNames &names,
                           const CorpusEntryText &entry);

/// A range of a value site, read off the assumes that bound it: the site
/// takes values lo + x (mod 2^width) with x in [0, span], where span is the
/// least of `spanConst` and of each bound's value in the trial. Read from
/// the conjuncts (i1 sea.and) of the condition operand of a sea.assume,
/// through block arguments with one incoming value, as describeCondition
/// walks. Each comparison is normalised first: either side may be the
/// subject (`ugt K x` is `ult x K`); a subject is `sN + M` (sea.add, or
/// sea.sub of a constant c as M = -c), lo = -M; the other side E is a sum
/// of value sites and constants (sea.sub of a constant alike). Read:
///   (ult subj E)        -> span = E - 1 (a constant K > 0: K - 1)
///   (ule subj E)        -> span = E
///   (slt subj E), (sle subj E) with (sge subj 0) or (sgt subj -1) of the
///                          same site and lo, a conjunct of the same assume
///                          or of an assume that dominates it -> as ult /
///                          ule (a constant E: positive for slt,
///                          non-negative for sle)
/// with sN a sea.nondet of at most 64 bits; a bound E with sites is
/// evaluated per trial on the values read so far (not used if a site of E
/// has none yet). Several such assumes of one site intersect when their lo
/// agrees; one with another lo is not used.
struct InputRange {
  /// A sum c + s_1 + ... (mod 2^width) of constants and value sites.
  struct Sum {
    uint64_t constant = 0;
    std::vector<uint64_t> sites;
  };
  uint64_t site = 0;
  unsigned width = 0;
  uint64_t lo = 0;
  std::optional<uint64_t> spanConst;
  std::vector<Sum> bounds;
  /// The assumes it came from (ids of blockingOpsOf), ascending.
  std::vector<unsigned> assumes;
};

/// A conjunct of an assume that compares a site (a site plus a constant, or
/// a cast of a site) by <, <=, > or >= and gives no range.
struct RangeUnread {
  unsigned assume = 0; // id (blockingOpsOf)
  uint64_t site = 0;
  /// signed-without-lower, lower-bound, bound-form, cast, empty,
  /// offset-conflict, cycle
  std::string reason;
};

/// inputRangesOf's counts. Skipped: assumes of a recognized form (an
/// unsigned upper bound, after the signed pairing) that no range uses: a lo
/// that differs from the site's first one, `(ult .. 0)` (no value passes),
/// or a range whose bounds form a cycle through sites.
struct RangeStats {
  unsigned sites = 0;   // sites with a range
  unsigned assumes = 0; // assumes used by them
  unsigned skipped = 0; // recognized but not used
  /// The comparisons of sites that gave no range, in program order; a lower
  /// bound only for a site with no range and no other comparison.
  std::vector<RangeUnread> unread;
};

/// The distinct paths FuzzReport::paths counts at most (2^20 hashes, about 16
/// MiB in a DenseSet<uint64_t> of 2^21 buckets): a program with loops has
/// unboundedly many.
constexpr uint64_t kFuzzPathCap = uint64_t(1) << 20;

/// The running totals of a fuzz run (FuzzOptions::onProgress): the cost so
/// far (trials, interpreter steps), the coverage so far (as FuzzReport),
/// and the failing trials (assert failures, memory-safety findings).
struct FuzzProgress {
  double seconds = 0;
  uint64_t trials = 0, steps = 0;
  unsigned blocksHit = 0, edgesHit = 0, assumesPassed = 0;
  uint64_t paths = 0;
  bool pathsCapped = false;
  uint64_t failures = 0;
  /// The assume frontier so far (FuzzReport::frontierDeepest), and with
  /// FuzzOptions::cmpCoverage the comparison buckets covered.
  unsigned frontier = 0;
  unsigned cmpBuckets = 0;
  /// Corpus entries so far.
  uint64_t corpus = 0;
  /// FuzzStrategy::Mcmc: the cost of the chain's current state (McmcCost),
  /// none before the chain has one.
  bool mcmc = false;
  std::optional<int64_t> mcmcCost;
};

/// How a trial after the seeds gets its input (sea-run --fuzz-strategy).
/// Corpus: a corpus entry (or the empty one) with 1, 2, 4 or 8 of its
/// values mutated (the strategy of every version before the option, the
/// default). Mcmc: a Metropolis-style chain over inputs: one current
/// input, a move mutates one of its values, the trial's cost
/// (kMcmcLevelWeight) decides whether the move is accepted
/// (FuzzOptions::mcmcBeta).
enum class FuzzStrategy { Corpus, Mcmc };

/// The cost of an mcmc state: kMcmcLevelWeight * (deepest - frontier) +
/// the bit length of the branch distance of the gate that blocked the
/// trial (64 - countl_zero(d), 0 for d = 0; an integer), with
/// deepest the run's deepest frontier so far (FuzzReport::frontierDeepest),
/// frontier the trial's (the approach level). The second term is in [0,
/// 64]: 0 for a trial no gate blocked, kMcmcUnknownDistance for a gate
/// without a branch distance (not a comparison, sea.unreachable). The
/// level weight exceeds it, so one more gate passed always lowers the cost.
constexpr int64_t kMcmcLevelWeight = 65;
constexpr int64_t kMcmcUnknownDistance = 64;

/// Why a trial joins the corpus (FuzzOptions::keep, a set of these bits;
/// sea-run --fuzz-keep). Blocks: it reached a block, an edge or a passed
/// sea.assume no earlier trial did (the rule of every version before the
/// option, the default). Cmp: a comparison bucket no earlier trial did
/// (needs FuzzOptions::cmpCoverage). Frontier: it passed more distinct
/// sea.assume ops than any corpus entry's trial (a new per-gate pass is a
/// new passed assume: blocks).
enum FuzzKeep : unsigned {
  kKeepBlocks = 1,
  kKeepCmp = 2,
  kKeepFrontier = 4,
  kKeepAll = 7,
};
/// The reasons, in the order a kept entry is attributed to its first
/// (FuzzReport::keptBy, the --fuzz-out file names).
constexpr unsigned kKeepReasons = 3;
extern const char *const kKeepNames[kKeepReasons];
/// Parses a comma-separated list of blocks, cmp, frontier, all.
mlir::LogicalResult parseFuzzKeep(llvm::StringRef text, unsigned &keep,
                                  std::string &error);
/// The list of the set bits (blocks,cmp,frontier order).
std::string formatFuzzKeep(unsigned keep);

struct FuzzOptions {
  /// Stop after this many trials (0: no bound), or after `seconds` of wall
  /// clock (0: no bound); at least one is set.
  uint64_t trials = 0;
  double seconds = 0;
  uint64_t seed = 0;
  /// Use the dictionary (the program's comparison and arithmetic
  /// constants, +-1).
  bool dictionary = true;
  /// The probability that a fresh value and that a mutation is a
  /// dictionary value (sea-run --fuzz-dict-share). None: the original mix,
  /// 1/2 of fresh values and 1/5 of mutations (and the same random stream).
  std::optional<double> dictShare;
  /// Range-relative edge draws (sea-run --fuzz-ranges): a value site that
  /// an assume bounds (inputRangesOf) gets its fresh values, and its
  /// "fresh random value" mutation, from its range, biased to the ends.
  /// Off here (sea-vc --reach-fuzz: the generator without ranges); sea-run
  /// --fuzz turns it on by default.
  bool ranges = false;
  /// With `ranges`: the probability that a trial uses range draws
  /// (sea-run --fuzz-range-share); the other trials use the generator
  /// without ranges. Each trial's choice is one draw of the seeded random
  /// stream, made before the trial's input, only when 0 < rangeShare < 1
  /// and the program has a range: 1 gives the trials of all-range draws,
  /// 0 those of `ranges` off. sea-run's default is 1/2, not tuned: range
  /// draws make rarer the values plain mutation reaches, which some bugs
  /// need.
  double rangeShare = 1;
  /// Count failures (assert failures, memory-safety findings) instead of
  /// stopping at the first.
  bool keepGoing = false;
  /// RunOptions::deferMemoryErrors in every trial: a memory-safety
  /// violation on a run that reaches the end or a failing assert is a
  /// failure (status memory-error); on a run an assume blocks, nothing.
  bool deferMemoryErrors = false;
  /// RunOptions::addr0IsNull in every trial.
  bool addr0IsNull = true;
  /// RunOptions::memhavocNullNoop in every trial.
  bool memhavocNullNoop = true;
  /// Write failing and new-coverage inputs here (empty: none). The
  /// directory must be new or empty.
  std::string outDir;
  /// Write the covered blocks, edges, assumes and path hashes here at the
  /// end of the run (empty: none), by the ids of serve mode (ServeResult):
  /// the same program gives the same ids in every process, so files of
  /// several runs can be joined (utils/fuzz-par.py).
  std::string coverageOut;
  /// Call onProgress every progressSeconds of wall clock (0: never), after
  /// the trial that crossed the time.
  double progressSeconds = 0;
  std::function<void(const FuzzProgress &)> onProgress;
  /// Per-trial interpreter options (maxSteps; prints are off in trials).
  uint64_t maxSteps = 1'000'000;
  /// Reach coverage (sea-run --reach-targets, sea-vc --reach-corpus): the
  /// target ops (ReachTargets.h); FuzzReport::reachHits says which trial
  /// first reached the top of each (a sea.cover: with its condition 1;
  /// one op may be several targets). Not with deferMemoryErrors (past a
  /// substituted violation a run is not an execution of the program).
  std::vector<mlir::Operation *> reachTargets;
  /// Comparison coverage (sea-run --fuzz-cmp): per sea.icmp and
  /// sea.addr.cmp the runs evaluate, the distance buckets of its operands
  /// (FuzzCmpStats), and the branch distance of each run an assume of a
  /// comparison blocked (FuzzGateStats::bestDistance). A measure, not corpus
  /// feedback.
  bool cmpCoverage = false;
  /// Corpus feedback (FuzzKeep bits): why a trial joins the corpus.
  unsigned keep = kKeepBlocks;
  /// At most this many corpus entries (0: no bound). A trial kept when the
  /// corpus is full is not added (FuzzReport::corpusDropped counts it; its
  /// coverage still counts, and with outDir its file is still written).
  uint64_t corpusMax = 0;
  /// Corpus sync (sea-run --fuzz-sync): every syncSeconds of wall clock,
  /// the new-coverage files (`cov-*.txt`) of these directories (other
  /// processes' outDir) that this run has not read yet run as trials, and
  /// join the corpus by the keep rule. Not written to outDir (the peers
  /// read them where they were found). A file that does not read or parse
  /// is skipped and counted. outDir itself is never read.
  std::vector<std::string> syncDirs;
  double syncSeconds = 0;
  /// The input strategy of the trials after the seeds (FuzzStrategy).
  /// Mcmc needs cmpCoverage (the branch distances).
  FuzzStrategy strategy = FuzzStrategy::Corpus;
  /// Mcmc: a move that raises the cost by d > 0 is accepted with
  /// probability exp(-mcmcBeta * d) (one gate fewer passed: d >= 1), decided
  /// by an integer threshold per d (exp evaluated once per d, rounded to 64
  /// bits). Not tuned.
  double mcmcBeta = 1;
  /// Mcmc: the chain restarts after this many moves without a cost below
  /// the chain's best since its start (0: never), from a corpus entry or
  /// the empty one (as the corpus strategy picks, unmutated). Not tuned.
  uint64_t mcmcRestart = 1000;
  /// Mcmc: the probability that a trial is a chain move; the others are
  /// corpus-strategy trials (they do not move the chain). One draw of the
  /// random stream per trial only when 0 < mcmcShare < 1.
  double mcmcShare = 1;
};

/// The chain of FuzzStrategy::Mcmc. A move is a trial on the current
/// input with one value mutated; a restart is a trial on a corpus entry
/// (or the empty one), accepted whatever its cost. A failing trial ends
/// the chain (with keepGoing the next trial restarts: the failure is
/// found); a trial that stops with an error (a limit) is a rejected move.
struct FuzzMcmcStats {
  uint64_t moves = 0, accepted = 0;
  /// accepted moves that raised the cost
  uint64_t uphill = 0;
  /// restarts after mcmcRestart moves without a new chain best, and after
  /// a failing trial
  uint64_t restarts = 0, failureRestarts = 0;
  /// restarts whose trial erred or hit a limit (no state: the next trial
  /// restarts again)
  uint64_t restartsRejected = 0;
  /// the least cost of a chain state, its trial and its frontier
  /// (McmcCost against the deepest frontier at the end)
  std::optional<int64_t> bestCost;
  uint64_t bestTrial = 0;
  unsigned bestFrontier = 0;
  int64_t bestDistance = 0;
};

/// The operand distance buckets of a comparison: d = lhs - rhs, exact (as
/// signed values for a signed predicate, else as unsigned), by sign and
/// |d|: > 16, 2..16, 1; 0. Index order: -L -S -1 0 +1 +S +L.
constexpr unsigned kCmpBuckets = 7;
/// The bucket names, in index order.
extern const char *const kCmpBucketNames[kCmpBuckets];

/// What a comparison decides: the condition of a sea.assume (directly or
/// through `sea.xor` with true), of a sea.cond_br, or neither.
enum class CmpRole { Assume, Branch, Value };
llvm::StringRef stringifyCmpRole(CmpRole r);

/// One comparison of the program, a sea.icmp or sea.addr.cmp
/// (FuzzOptions::cmpCoverage; sea.ptr.cmp of abstract pointers is not
/// one); its id is its position among the program's comparisons in
/// program order.
struct FuzzCmpStats {
  mlir::Operation *op = nullptr;
  CmpRole role = CmpRole::Value;
  /// evaluations per bucket (kCmpBuckets)
  uint64_t counts[kCmpBuckets] = {};
  /// Which of true / false the evaluations gave (derived from the buckets).
  bool sawTrue = false, sawFalse = false;
};

/// One op that can block a run (blockingOpsOf order: its id).
struct FuzzGateStats {
  mlir::Operation *op = nullptr;
  /// Trials that passed it (a sea.assume whose condition held; once per
  /// trial), and trials it blocked.
  uint64_t passed = 0, blocked = 0;
  /// The comparison its condition is (an id of FuzzReport::cmps), through
  /// `sea.xor` with true (negated: an odd number of them); none: the
  /// condition is not a comparison (or a sea.unreachable).
  std::optional<unsigned> cmp;
  bool negated = false;
  /// isAssumeBeforeAssertFalse: in SeaHorn's export form, the assume of a
  /// check's failure (passing it reaches the failure).
  bool beforeAssertFalse = false;
  /// FuzzOptions::cmpCoverage: the least branch distance of a blocked
  /// trial (how far one operand had to move for the condition to hold:
  /// eq: |lhs - rhs| modulo 2^w the short way; ne: 1; ult: lhs - rhs + 1;
  /// ule: lhs - rhs; ugt: rhs - lhs + 1; uge: rhs - lhs; signed alike; at
  /// most 2^64 - 1), and the blocked trials it was measured on.
  std::optional<uint64_t> bestDistance;
  uint64_t distanceRuns = 0;
  /// FuzzStrategy::Mcmc: the moves proposed while the chain's current
  /// trial was blocked here, and of those the ones that lowered the cost
  /// (moves - improved: where the chain stalls).
  uint64_t mcmcMoves = 0, mcmcImproved = 0;
};

/// The first trial that reached a reach target (FuzzOptions::reachTargets):
/// it was about to execute the target's op, every earlier assume having
/// held. The run's prefix up to there is exact, whatever it did after (a
/// failing assume or assert, a memory-safety stop, a limit).
struct ReachHit {
  /// 1-based; 0: no trial reached the target
  uint64_t trial = 0;
  /// a seed trial: its corpus file (CorpusEntryText::name), else empty
  std::string seed;
  /// the values the run read (a corpus file of them replays it)
  std::vector<Assignment> input;
  /// the run's uses of addr0-is-null, of memhavoc(null) = no-op and of the
  /// FP over-definitions (fp-nan-bits, fp-to-int-in-range)
  uint64_t addr0IsNullUses = 0, memhavocNullNoopUses = 0;
  uint64_t fpNanBitsUses = 0, fpToIntInRangeUses = 0;
  /// the run took a value of a sea.uf function before it reached the
  /// target: the hit depends on those values (sea-vc --reach: uf=model)
  bool ufDependent = false;
};

/// The trials that failed at one op (a failing assert, a reached memory-safety
/// violation) or stopped with an error at one op: the first, and how many.
struct FuzzFailure {
  uint64_t trial = 0;
  RunStatus status = RunStatus::Error;
  mlir::Operation *at = nullptr;
  std::string message;
  std::vector<Assignment> input;
  std::string file;   // in FuzzOptions::outDir, if set
  uint64_t count = 0; // trials that stopped the same way
  double seconds = 0; // wall clock of the run at the first
};

/// fuzzWith (FuzzExecutor.h): the executor whose trials a report counts,
/// and the trials the interpreter replayed (docs/design/FuzzGuidance.md,
/// "Replays"). The ledger (FuzzReport::assumptions) counts the replays
/// only.
struct FuzzExecutorStats {
  std::string name;
  uint64_t replays = 0;
};

/// The number of RunStatus values.
constexpr unsigned kRunStatusCount =
    static_cast<unsigned>(RunStatus::Error) + 1;

struct FuzzReport {
  uint64_t trials = 0;
  uint64_t seedTrials = 0; // of which the corpus seeds' runs
  double seconds = 0;
  /// Interpreter steps (ops executed, RunResult::steps) over all trials:
  /// the cost unit (a trial an early assume blocks is cheap).
  uint64_t steps = 0;
  /// Distinct paths: 64-bit hashes of the trials' block sequences (each
  /// block entered, by id, whatever ended the trial; collisions possible,
  /// so a lower bound). In a loop-free program finite; capped at
  /// kFuzzPathCap (pathsCapped: the cap was hit, later paths not counted).
  /// Not corpus feedback: a trial that reaches only a new path is not kept.
  uint64_t paths = 0;
  bool pathsCapped = false;
  /// Runs per status (RunStatus order).
  uint64_t statusCount[kRunStatusCount] = {};
  unsigned blocksHit = 0, blocksTotal = 0;
  unsigned edgesHit = 0;
  unsigned assumesPassed = 0, assumesTotal = 0;
  uint64_t corpusSize = 0; // entries in the corpus at the end
  /// Entries kept per reason (kKeepNames order; an entry with several
  /// reasons counts under its first), and the kept trials not added
  /// because the corpus was full (FuzzOptions::corpusMax).
  uint64_t keptBy[kKeepReasons] = {};
  uint64_t corpusDropped = 0;
  /// Corpus sync (FuzzOptions::syncDirs): the polls, the files run as
  /// trials (also counted in trials), of those the ones that joined the
  /// corpus, the files skipped (unreadable, not a corpus file, or a value
  /// that does not fit its site), and the directories that did not exist
  /// at the last poll.
  uint64_t syncPolls = 0, syncImported = 0, syncKept = 0, syncSkipped = 0;
  unsigned syncDirsMissing = 0;
  /// Range draws (FuzzOptions::ranges): value sites, sites with a range,
  /// the assumes the ranges came from, recognized range assumes not used
  /// (RangeStats), and the values drawn from a range.
  unsigned valueSites = 0;
  RangeStats ranges;
  uint64_t rangeDraws = 0;
  /// The trials that used range draws (FuzzOptions::rangeShare).
  uint64_t rangeTrials = 0;
  /// Runs blocked at an assume that is directly followed by `assert false`
  /// (isAssumeBeforeAssertFalse), and the number of such assumes. In
  /// SeaHorn's export form (a check is an assume of its failure, then
  /// assert false; halt) these are the runs that passed the check. Also
  /// counted in statusCount (assume-blocked) and blocked.
  uint64_t blockedBeforeAssertFalse = 0;
  /// Of those, the runs that went past a deferred memory-safety violation
  /// first (FuzzOptions::deferMemoryErrors): not executions of the program,
  /// so not passed checks.
  uint64_t blockedBeforeAssertFalseDeferred = 0;
  unsigned assumesBeforeAssertFalse = 0;
  uint64_t filesWritten = 0; // in outDir
  unsigned dictionarySize = 0;
  /// Failures, by the op that ended the run, in order found: assert
  /// failures (status assert-failed) and, with deferMemoryErrors,
  /// memory-safety findings (status memory-error, at the violation); the
  /// fuzzer stops at the first unless keepGoing.
  std::vector<FuzzFailure> failures;
  /// Runs that stopped (status error) at a memory-safety check, by op:
  /// without deferMemoryErrors, so not classified (a later assume might
  /// block the run). Never stop the fuzzer.
  std::vector<FuzzFailure> memoryChecks;
  /// Runs that stopped (status error) at an interpreter limit or a layout
  /// error, by op. Never findings; never stop the fuzzer.
  std::vector<FuzzFailure> limits;
  /// deferMemoryErrors: the runs that went past a violation, per final
  /// status (memory-error: findings; assume-blocked: infeasible;
  /// step-limit, error: not classified).
  uint64_t deferredStatusCount[kRunStatusCount] = {};
  /// Per blocking site (sea.assume, sea.unreachable): the runs it
  /// blocked; most first, then program order.
  std::vector<std::pair<mlir::Operation *, uint64_t>> blocked;
  /// The named assumption and the open decision the trials rested on:
  /// each trial's RunResult uses (Ledger::useRun: totals and the runs with
  /// any).
  assume::Ledger assumptions;
  /// Parallel to FuzzOptions::reachTargets.
  std::vector<ReachHit> reachHits;
  /// The covered blocks, by id (position in cfgBlocks), ascending.
  std::vector<unsigned> coveredBlocks;
  /// The covered edges (FuzzMap::edges ids), the assumes passed (ids of
  /// `gates`) and the distinct path hashes, ascending (the coverage file,
  /// FuzzOptions::coverageOut).
  std::vector<unsigned> coveredEdges, coveredAssumes;
  std::vector<uint64_t> pathHashes;
  /// Per blocking op (blockingOpsOf order).
  std::vector<FuzzGateStats> gates;
  /// The assume frontier (approach level): the distinct sea.assume ops a
  /// trial passed. The most of any trial, the first trial that passed that
  /// many, how it ended (and its blocking op: an id of `gates`), and the
  /// sum over the trials (mean = sum / trials).
  unsigned frontierDeepest = 0;
  uint64_t frontierTrial = 0;
  RunStatus frontierStatus = RunStatus::Halted;
  std::optional<unsigned> frontierGate;
  uint64_t frontierSum = 0;
  /// Every comparison of the program, by id (counts: with
  /// FuzzOptions::cmpCoverage); the buckets covered (of kCmpBuckets per
  /// comparison), the comparisons evaluated, the outcomes covered (of 2
  /// per comparison).
  std::vector<FuzzCmpStats> cmps;
  unsigned cmpBucketsHit = 0, cmpsReached = 0, cmpOutcomesHit = 0;
  /// FuzzStrategy::Mcmc
  FuzzMcmcStats mcmc;
  /// fuzzWith only: the executor (none: sea::fuzz, interpreter trials).
  std::optional<FuzzExecutorStats> executor;
};

/// Prints the `fuzz.*` lines of `report` (docs/agents/sea-run/output.md),
/// as sea-run --fuzz does after the trials: the failures, memory checks and
/// limits, then the totals and the model coverage; with `gateLines` one
/// `fuzz.gate` line per gate (sea-run --fuzz-gates). A report of fuzzWith
/// also gets its `fuzz.executor` line. `options` and `seeds` are the run's.
/// Not printed here: sea-run's replay of the first failure and its
/// --fuzz-reachable and --reach-targets lines.
void printFuzzReport(out::Emitter &out, const FuzzReport &report,
                     const FuzzOptions &options,
                     llvm::ArrayRef<CorpusEntryText> seeds, bool gateLines);

/// Emits `line` (a `key: <n> op=.. at=..` stat line of a blocking op); for
/// a sea.assume, with ` sites=<n,...>|- cond=<expr>` appended: the
/// condition over input sites (static). cond is last: it holds spaces, so
/// the stat record is built here, not parsed.
void emitFuzzBlockerLine(out::Emitter &out, const std::string &line,
                         mlir::Operation *op);

/// Fuzzes `program`: first the seeds, in order, then mutated entries.
/// Writes failure-<trial>.txt (the first of each failure),
/// memory-check-<trial>.txt / limit-<trial>.txt (the first of each error)
/// and cov-<trial>.txt (kept for new blocks), cov-cmp-<trial>.txt,
/// cov-frontier-<trial>.txt (kept for the other reasons, FuzzKeep) to
/// FuzzOptions::outDir, each whole (a temporary file renamed), and the
/// covered ids to FuzzOptions::coverageOut. Warns
/// fuzz.limit (once, then counted) when trials stop at a limit.
/// Fails (with `error`) on a seed value that does not fit its site, or an
/// output file that cannot be written.
mlir::FailureOr<FuzzReport> fuzz(ProgramOp program,
                                 llvm::ArrayRef<CorpusEntryText> seeds,
                                 const FuzzOptions &options,
                                 std::string &error);

/// Checks a row of a sea.uf function (Assignment::fn) against the module
/// of \p program: a sea.uf declaration of that name, one argument per
/// parameter, each fitting its width; or a function of a bounded math op
/// of the module (FpMath.md, 6.2: fpMathFnName without `fn.`), one
/// argument, its value within the op's bound (checkFpMathRow). Returns the
/// result's width, or fails with \p error and \p kind (when given):
/// `interp.fp-exact` for a row of a math op without `ulp` (its only value
/// is the reference), `interp.fp-bound` for a value outside the bound,
/// else `interp.input-fn`.
mlir::FailureOr<unsigned> ufRowWidth(ProgramOp program, const Assignment &a,
                                     std::string &error,
                                     std::string *kind = nullptr);

/// The --input-syntax text of an assignment: `<site>=<value>`,
/// `<site>@<cell>=<value>` or `fn.<name>@<args>=<value>`.
std::string formatAssignment(const Assignment &a);

/// Writes a corpus file: `header` (its lines are written as `# ` comments),
/// then one assignment per line, whole (a temporary file in the same
/// directory, renamed). Fails (with `error`) when the file cannot be
/// written.
mlir::LogicalResult writeCorpusFile(llvm::StringRef path,
                                    llvm::ArrayRef<std::string> header,
                                    llvm::ArrayRef<Assignment> input,
                                    std::string &error);

//===----------------------------------------------------------------------===//
// Serve mode (sea-run --fuzz-serve): runs on inputs chosen outside
// sea-mlir, one per request, with the fuzzer's trial source and coverage
// kept across requests. No mutation, no corpus.
//===----------------------------------------------------------------------===//

/// One request: the values it sets, and what the sites it does not set get.
struct ServeRequest {
  std::vector<Assignment> inputs;
  /// Error: the run stops (status error) at a site without a value, as
  /// plain sea-run does.
  InputSource::Missing missing = InputSource::Missing::Error;
  /// The seed of this run's random values; none: the server's stream
  /// (seeded by FuzzOptions::seed), so later requests get other values.
  std::optional<uint64_t> seed;
};

/// The coverage of all runs so far, as in FuzzReport.
struct ServeCoverage {
  unsigned blocksHit = 0, blocksTotal = 0;
  unsigned edgesHit = 0;
  unsigned assumesPassed = 0, assumesTotal = 0;
};

/// One run and what it reached first. Ids: a block's position in
/// cfgBlocks (the entry is 0); an assume's position in blockingOpsOf.
struct ServeResult {
  RunResult run;
  /// The values the run read, one per site or cell (as in a trial), in
  /// --input syntax: `sea-run --input-file` of these lines replays the run.
  /// Ordered by site, then cell. RunResult::reads / cellReads have the
  /// origin of each read: "input" (the request set it), "zero", "random".
  std::vector<Assignment> input;
  std::vector<unsigned> newBlocks;
  /// (from, to); from -1: the entry of the run.
  std::vector<std::pair<int64_t, unsigned>> newEdges;
  std::vector<unsigned> newAssumes;
  /// assume-blocked: the id of the blocking op.
  std::optional<unsigned> blocked;
};

class FuzzServerImpl;

class FuzzServer {
public:
  /// Uses FuzzOptions::seed, maxSteps and deferMemoryErrors. Fails only on
  /// a bug of the program map (FuzzMap.h, fuzz-map.postcondition).
  static mlir::FailureOr<std::unique_ptr<FuzzServer>>
  create(ProgramOp program, const FuzzOptions &options, std::string &error);
  ~FuzzServer();
  /// Runs `request`. Fails, without running (coverage unchanged), on a
  /// request that names no input site of the program, sets a memory
  /// site's value or a value site's cell, or gives a value that does not
  /// fit its site.
  mlir::FailureOr<ServeResult> run(const ServeRequest &request,
                                   std::string &error);
  ServeCoverage coverage() const;

private:
  explicit FuzzServer(std::unique_ptr<FuzzServerImpl> impl);
  std::unique_ptr<FuzzServerImpl> impl;
};

//===----------------------------------------------------------------------===//
// Introspection (FuzzIntrospect.cpp): what a strategy written outside
// sea-mlir needs to know about a program, computed statically.
//===----------------------------------------------------------------------===//

/// An input site: an op that reads values from the nondet source.
struct InputSite {
  uint64_t site = 0;
  /// sea.nondet / sea.struct.nondet: the callee; sea.mem.nondet: its name;
  /// sea.memhavoc: "-".
  std::string callee;
  /// A value: its width (a struct: the bits of its integer leaves); a
  /// memory: the cell width.
  unsigned width = 0;
  bool memory = false;
  mlir::Operation *op = nullptr;
};

/// The input sites of `program` in program order: sea.nondet,
/// sea.struct.nondet (values), sea.mem.nondet, sea.memhavoc (memory).
/// sea.ptr.nondet takes no input (a fresh object) and is not one.
std::vector<InputSite> inputSitesOf(ProgramOp program);

/// The ops that can block a run, in program order: sea.assume and
/// sea.unreachable. A blocking op's id is its index here (the id of
/// --fuzz-sites' fuzz.assume lines and of --fuzz-serve's responses).
std::vector<mlir::Operation *> blockingOpsOf(ProgramOp program);

/// The ranges of the value sites of `program`, by site ascending.
std::vector<InputRange> inputRangesOf(ProgramOp program, RangeStats &stats);

/// Whether `op` is a sea.assume directly followed by `sea.assert` of a
/// constant false: nothing but pure ops and unconditional `sea.br` hops
/// between them (SeaHorn's export form: a check becomes an assume of its
/// failure, then assert false; halt).
bool isAssumeBeforeAssertFalse(mlir::Operation *op);

/// The bounds of describeCondition: values more than this many ops below
/// the condition, and nodes past this many, render as `?`.
constexpr unsigned kConditionDepth = 6;
constexpr unsigned kConditionNodes = 40;

/// A condition written over input sites (docs/reference/fuzzing.md, "For
/// agents"): an s-expression with `s<N>` for the value of input site N,
/// constants in unsigned decimal, `(<op> args)` for pure ops (`(<pred> a
/// b)` for comparisons), `(load:<w> s<N>@<addr>)` for a load straight from
/// a sea.mem.nondet, and `?` where the backward walk stops. `sites`: the
/// input sites it names, ascending.
struct ConditionText {
  std::string text;
  std::vector<uint64_t> sites;
};

/// Walks back from `cond` through pure ops (and block arguments with one
/// incoming value) to input sites and constants. Static; no run needed.
ConditionText describeCondition(mlir::Value cond);

} // namespace sea

#endif // SEA_INTERP_FUZZ_H
