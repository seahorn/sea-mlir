// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %s -o %t.mlir 2>%t.err
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: sea-vc %t.mlir --program=meta --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=meta_off --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=meta_copy --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=rows --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=rows_claim --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=table --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=table_one --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=distinct --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=wrap --lower | FileCheck %s --check-prefix=WRAP
// RUN: sea-vc %t.mlir --program=dominating --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=operand --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=contradict --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.mlir --program=bad_witness --lower | FileCheck %s --check-prefix=WITNESS
// RUN: sea-vc %t.mlir --program=ptr_operand --lower | FileCheck %s --check-prefix=SAT

// Instances of sea.box.all preconditions on root input memories
// (docs/design/LoopWriteRules.md, section 5; uses 6 to 8 of section 1.2):
// an unsat is a proof under the universal assumption (Theorem I); a sat is
// a run of the instantiated program, replayed exactly, and a run of the
// source when the manifest says complete (Theorem I-c).

// UNSAT: result: unsat
// SAT: replay: assert-op: {{.*}}instantiate-assumes.mlir:{{[0-9]+}}:3{{$}}
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// WITNESS: replay: assert-op: {{.*}} name=sea.instances.witness
// WITNESS: validate: {{.*}} mismatches=0
// WITNESS: result: sat
// WRAP: replay: assert-op: {{.*}} name=sea.instances.domain
// WRAP: result: sat

// The manifest, per program (keys sorted).
// MAN-LABEL: "bad_witness": {
// MAN: "rests_on": [
// MAN-NEXT: "witness"
// MAN-NEXT: ],
// MAN-NEXT: "status": "complete",
// MAN-LABEL: "contradict": {
// MAN: "several-preconditions"
// MAN: "status": "incomplete",
// MAN: "several-preconditions"
// MAN: "status": "incomplete",
// MAN-LABEL: "distinct": {
// MAN: "reasons": [
// MAN-NEXT: "cross-cell"
// MAN-NEXT: ],
// MAN-NEXT: "status": "incomplete",
// MAN-LABEL: "dominating": {
// MAN: "reasons": [],
// MAN: "status": "complete",
// MAN: "pinned": "assumption",
// MAN-LABEL: "meta": {
// MAN: "basis": "analogy",
// MAN: "form": "keyed-cells",
// MAN: "reasons": [],
// MAN: "status": "complete",
// MAN-LABEL: "meta_copy": {
// MAN: "reasons": [
// MAN-NEXT: "range-read"
// MAN-NEXT: ],
// MAN-NEXT: "status": "incomplete",
// MAN-LABEL: "meta_off": {
// MAN: "status": "complete",
// MAN-LABEL: "operand": {
// MAN: "reasons": [
// MAN-NEXT: "cross-cell-operand"
// MAN-NEXT: ],
// MAN-LABEL: "ptr_operand": {
// MAN: "reasons": [
// MAN-NEXT: "witness-unsupported"
// MAN-NEXT: ],
// MAN-LABEL: "rows": {
// MAN: "status": "complete",
// MAN: "args": [
// MAN-NEXT: "i32",
// MAN-NEXT: "i64"
// MAN-LABEL: "rows_claim": {
// MAN: "status": "complete",
// MAN-LABEL: "table": {
// MAN: "basis": "sea-bed",
// MAN: "entry_bytes": 4,
// MAN: "form": "byte-entries",
// MAN: "rests_on": [
// MAN-NEXT: "domain",
// MAN-NEXT: "witness"
// MAN-NEXT: ],
// MAN-NEXT: "status": "complete",
// MAN-LABEL: "table_one": {
// MAN: "status": "complete",
// MAN-LABEL: "wrap": {

!k = !sea.mem<!sea.addr<64>, i64, keyed>
!k32 = !sea.mem<!sea.addr<64>, i32, keyed>
!m = !sea.mem<!sea.ptr<64>, i8>

// Use 6: a keyed i64 metadata memory with T[e] == e udiv 4 for e < N
// (symbolic), read at an arbitrary element: proved, complete.
sea.program @meta {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%e) = (0) to (%N) {
    %a = sea.addr.from_int %e : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %f = sea.udiv %e, %c4 : i64
    %eq = sea.icmp eq, %v, %f : i64
    sea.yield %eq
  } loc("meta")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %fj = sea.udiv %j, %c4 : i64
  %ok = sea.icmp eq, %x, %fj : i64
  sea.assert %ok
  sea.halt
}
sea.func @meta.pre.meta.witness(%e: i64) -> i64 {
  %c4 = sea.const 4 : i64
  %f = sea.udiv %e, %c4 : i64
  sea.return %f : i64
}

// The same with f off by one at the read: a replayed sat, complete.
sea.program @meta_off {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%e) = (0) to (%N) {
    %a = sea.addr.from_int %e : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %f = sea.udiv %e, %c4 : i64
    %eq = sea.icmp eq, %v, %f : i64
    sea.yield %eq
  } loc("meta")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %c1 = sea.const 1 : i64
  %j1 = sea.add %j, %c1 : i64
  %fj = sea.udiv %j1, %c4 : i64
  %ok = sea.icmp eq, %x, %fj : i64
  sea.assert %ok
  sea.halt
}
sea.func @meta_off.pre.meta.witness(%e: i64) -> i64 {
  %c4 = sea.const 4 : i64
  %f = sea.udiv %e, %c4 : i64
  sea.return %f : i64
}

// A copy out of the memory (a range read): the copied cells have no
// instance, the sat is spurious, and the manifest says incomplete.
sea.program @meta_copy {
  %T = sea.mem.nondet "T" [0] : !k
  %U = sea.mem.nondet "U" [1] : !k
  %N = sea.nondet "N" [2] : i64
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%e) = (0) to (%N) {
    %a = sea.addr.from_int %e : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %f = sea.udiv %e, %c4 : i64
    %eq = sea.icmp eq, %v, %f : i64
    sea.yield %eq
  } loc("meta")
  sea.assume %all
  %big = sea.icmp uge, %N, %c4 : i64
  sea.assume %big
  %z = sea.const 0 : i64
  %a0 = sea.addr.from_int %z : i64 to !sea.addr<64>
  %U1 = sea.memmove %U[%a0], %T[%a0], %c4 inplace : !k
  %j = sea.nondet "j" [3] : i64
  %in = sea.icmp ult, %j, %c4 : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %U1[%aj] : !k -> i64
  %ok = sea.icmp eq, %x, %z : i64
  sea.assert %ok
  sea.halt
}
sea.func @meta_copy.pre.meta.witness(%e: i64) -> i64 {
  %c4 = sea.const 4 : i64
  %f = sea.udiv %e, %c4 : i64
  sea.return %f : i64
}

// Use 7: a keyed i32 index table with 0 <= idx[j] < rows, read at two
// arbitrary rows: the claim the contract gives is proved; a claim it does
// not give (rows_claim) is a replayed sat, complete.
sea.program @rows {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %rows = sea.nondet "rows" [2] : i32
  %z = sea.const 0 : i32
  %pos = sea.icmp sgt, %rows, %z : i32
  sea.assume %pos
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k32 -> i32
    %ge = sea.icmp sle, %z, %v : i32
    %lt = sea.icmp slt, %v, %rows : i32
    %ok = sea.and %ge, %lt : i1
    sea.yield %ok
  } loc("range")
  sea.assume %all
  %p = sea.nondet "p" [3] : i64
  %q = sea.nondet "q" [4] : i64
  %pin = sea.icmp ult, %p, %N : i64
  %qin = sea.icmp ult, %q, %N : i64
  %pq = sea.and %pin, %qin : i1
  sea.assume %pq
  %ap = sea.addr.from_int %p : i64 to !sea.addr<64>
  %aq = sea.addr.from_int %q : i64 to !sea.addr<64>
  %xp = sea.load %T[%ap] : !k32 -> i32
  %xq = sea.load %T[%aq] : !k32 -> i32
  %d = sea.sub %xp, %xq : i32
  %lo = sea.sub %z, %rows : i32
  %c1 = sea.icmp slt, %lo, %d : i32
  %c2 = sea.icmp slt, %d, %rows : i32
  %ok = sea.and %c1, %c2 : i1
  sea.assert %ok
  sea.halt
}
sea.func @rows.pre.range.witness(%rows: i32, %t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

sea.program @rows_claim {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %rows = sea.nondet "rows" [2] : i32
  %z = sea.const 0 : i32
  %pos = sea.icmp sgt, %rows, %z : i32
  sea.assume %pos
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k32 -> i32
    %ge = sea.icmp sle, %z, %v : i32
    %lt = sea.icmp slt, %v, %rows : i32
    %ok = sea.and %ge, %lt : i1
    sea.yield %ok
  } loc("range")
  sea.assume %all
  %p = sea.nondet "p" [3] : i64
  %q = sea.nondet "q" [4] : i64
  %pin = sea.icmp ult, %p, %N : i64
  %qin = sea.icmp ult, %q, %N : i64
  %ne = sea.icmp ne, %p, %q : i64
  %pq = sea.and %pin, %qin : i1
  %pqn = sea.and %pq, %ne : i1
  sea.assume %pqn
  %ap = sea.addr.from_int %p : i64 to !sea.addr<64>
  %aq = sea.addr.from_int %q : i64 to !sea.addr<64>
  %xp = sea.load %T[%ap] : !k32 -> i32
  %xq = sea.load %T[%aq] : !k32 -> i32
  %ok = sea.icmp ne, %xp, %xq : i32
  sea.assert %ok
  sea.halt
}
sea.func @rows_claim.pre.range.witness(%rows: i32, %t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// Use 7, a byte data memory of i32 entries (stride 4): an unaligned load
// at 4j + 2 reads entries j and j + 1, both instantiated, so its upper
// half is below 64 << 16. With the second entry left out the claim would
// fail; table_one claims more (below 64 << 8): a replayed sat.
sea.program @table {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %c16 = sea.const 16 : i64
  %c = sea.alloca %c16 align 4 [1] : i64 -> !sea.ptr<64>
  %N = sea.const 4 : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  } loc("table")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %c3 = sea.const 3 : i64
  %in = sea.icmp ult, %j, %c3 : i64
  sea.assume %in
  %oj = sea.mul %j, %c4 : i64
  %c2 = sea.const 2 : i64
  %oj2 = sea.add %oj, %c2 : i64
  %pj = sea.ptr.add %c, %oj2 : !sea.ptr<64>, i64
  %x = sea.load %T[%pj] : !m -> i32
  %lim = sea.const 4194304 : i32
  %ok = sea.icmp ult, %x, %lim : i32
  sea.assert %ok
  sea.halt
}
sea.func @table.pre.table.witness(%t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

sea.program @table_one {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %c16 = sea.const 16 : i64
  %c = sea.alloca %c16 align 4 [1] : i64 -> !sea.ptr<64>
  %N = sea.const 4 : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  } loc("table")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %c3 = sea.const 3 : i64
  %in = sea.icmp ult, %j, %c3 : i64
  sea.assume %in
  %oj = sea.mul %j, %c4 : i64
  %c2 = sea.const 2 : i64
  %oj2 = sea.add %oj, %c2 : i64
  %pj = sea.ptr.add %c, %oj2 : !sea.ptr<64>, i64
  %x = sea.load %T[%pj] : !m -> i32
  %lim = sea.const 16384 : i32
  %ok = sea.icmp ult, %x, %lim : i32
  sea.assert %ok
  sea.halt
}
sea.func @table_one.pre.table.witness(%t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// Use 8: distinct rows, a two-index box (cross-cell), read at two rows:
// proved (sound), labelled incomplete.
sea.program @distinct {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %all = sea.box.all (%t, %u) = (0, 0) to (%N, %N) {
    %at = sea.addr.from_int %t : i64 to !sea.addr<64>
    %au = sea.addr.from_int %u : i64 to !sea.addr<64>
    %vt = sea.load %T[%at] : !k32 -> i32
    %vu = sea.load %T[%au] : !k32 -> i32
    %same = sea.icmp eq, %t, %u : i64
    %ne = sea.icmp ne, %vt, %vu : i32
    %ok = sea.or %same, %ne : i1
    sea.yield %ok
  }
  sea.assume %all
  %p = sea.nondet "p" [2] : i64
  %q = sea.nondet "q" [3] : i64
  %pin = sea.icmp ult, %p, %N : i64
  %qin = sea.icmp ult, %q, %N : i64
  %ne = sea.icmp ne, %p, %q : i64
  %pq = sea.and %pin, %qin : i1
  %pqn = sea.and %pq, %ne : i1
  sea.assume %pqn
  %ap = sea.addr.from_int %p : i64 to !sea.addr<64>
  %aq = sea.addr.from_int %q : i64 to !sea.addr<64>
  %xp = sea.load %T[%ap] : !k32 -> i32
  %xq = sea.load %T[%aq] : !k32 -> i32
  %ok = sea.icmp ne, %xp, %xq : i32
  sea.assert %ok
  sea.halt
}

// The domain assert does not wrap: entries of 4 bytes, N = 2^62 + 1, a
// 4-byte object. 4 * N wraps to 4, which a plain dereferenceable(c, 4 * N)
// would accept; the bound on N makes the domain assert fail.
sea.program @wrap {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %c = sea.alloca %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %N = sea.nondet "N" [2] : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  }
  sea.assume %all
  %big = sea.const 4611686018427387905 : i64
  %eq = sea.icmp eq, %N, %big : i64
  sea.assume %eq
  %t = sea.const true
  sea.assert %t
  sea.halt
}

// A load that dominates the assumption gets a term pinned at the
// assumption point: proved, complete.
sea.program @dominating {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %j = sea.nondet "j" [2] : i64
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  } loc("small")
  sea.assume %all
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %b = sea.const 10 : i64
  %ok = sea.icmp ult, %x, %b : i64
  sea.assert %ok
  sea.halt
}
sea.func @dominating.pre.small.witness(%t: i64) -> i64 {
  %z = sea.const 0 : i64
  sea.return %z : i64
}

// A body operand read from the memory before the assumption, T[t] ==
// T[0] + 1: two entries per index, labelled incomplete. The load of T[0]
// dominates the assumption, so it has a term and an instance at 0, which
// is infeasible: unsat, as the source.
sea.program @operand {
  %T = sea.mem.nondet "T" [0] : !k
  %z = sea.const 0 : i64
  %a0 = sea.addr.from_int %z : i64 to !sea.addr<64>
  %x = sea.load %T[%a0] : !k -> i64
  %c1 = sea.const 1 : i64
  %x1 = sea.add %x, %c1 : i64
  %c2 = sea.const 2 : i64
  %all = sea.box.all (%t) = (0) to (%c2) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %eq = sea.icmp eq, %v, %x1 : i64
    sea.yield %eq
  } loc("succ")
  sea.assume %all
  %f = sea.const false
  sea.assert %f
  sea.halt
}
sea.func @operand.pre.succ.witness(%x1: i64, %t: i64) -> i64 {
  sea.return %x1 : i64
}

// Two contradictory preconditions on one memory, each satisfiable alone:
// the source is infeasible (N > 0), the instantiated program reads no
// cell and is sat; both are labelled incomplete.
sea.program @contradict {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %z = sea.const 0 : i64
  %pos = sea.icmp ugt, %N, %z : i64
  sea.assume %pos
  %lo = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 5 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  } loc("lo")
  sea.assume %lo
  %hi = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %gt = sea.icmp ugt, %v, %b : i64
    sea.yield %gt
  } loc("hi")
  sea.assume %hi
  %f = sea.const false
  sea.assert %f
  sea.halt
}
sea.func @contradict.pre.lo.witness(%t: i64) -> i64 {
  %z = sea.const 0 : i64
  sea.return %z : i64
}
sea.func @contradict.pre.hi.witness(%t: i64) -> i64 {
  %z = sea.const 11 : i64
  sea.return %z : i64
}

// A wrong witness (rows is not below rows): the witness assert fails, a
// replayed sat that says nothing about the source.
sea.program @bad_witness {
  %T = sea.mem.nondet "idx" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %rows = sea.nondet "rows" [2] : i32
  %z = sea.const 0 : i32
  %pos = sea.icmp sgt, %rows, %z : i32
  sea.assume %pos
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k32 -> i32
    %ge = sea.icmp sle, %z, %v : i32
    %lt = sea.icmp slt, %v, %rows : i32
    %ok = sea.and %ge, %lt : i1
    sea.yield %ok
  } loc("range")
  sea.assume %all
  %t = sea.const true
  sea.assert %t
  sea.halt
}
sea.func @bad_witness.pre.range.witness(%rows: i32, %t: i64) -> i32 {
  sea.return %rows : i32
}

// The body uses the address of a pointer defined outside (ptr.to_int):
// no integer witness signature exists, witness-unsupported. The claim
// reads no cell: sat.
sea.program @ptr_operand {
  %T = sea.mem.nondet "T" [0] : !k
  %c16 = sea.const 16 : i64
  %p = sea.alloca %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %N = sea.nondet "N" [2] : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %pi = sea.ptr.to_int %p : !sea.ptr<64> to i64
    %ne = sea.icmp ne, %v, %pi : i64
    sea.yield %ne
  }
  sea.assume %all
  %f = sea.const false
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
