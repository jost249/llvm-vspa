//===-- VSPAHazards.cpp - Delay slots and pipeline nops for the VSPA ------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The VCPU does not interlock. Every line of the output is one bundle, issued
// one per cycle; a result is seen Lat bundles after the line that makes it
// (TSFlags, VSPAInstrInfo.td), and jmp/jsr/rts run the two bundles after
// them (delay slots). This pass, the last before printing, makes the code
// right for that machine:
//
// 1. Delay slots (when optimizing): up to two instructions right before a
//    branch, call or return move behind it, if the branch does not read what
//    they write and, for calls and returns, their results are seen by the
//    time the target starts.
// 2. Nops: walking each block in order, an instruction waits until every
//    register it reads has been written, and until its own write would land
//    after every earlier write of the same register (a late load must not
//    overwrite a newer value). What is still in flight at the end of a
//    block is carried to its successors (a fixed point over the CFG); calls
//    and returns wait until everything has landed, so a function starts and
//    a call returns with nothing in flight.
// 3. Bundles (when optimizing): an instruction that could issue in the
//    bundle of the one before it (nothing it reads or overwrites is still
//    in flight from it) joins that bundle if the operations fit one VCPU
//    word (VSPASlots, from the learned encodings). In order only: nothing
//    moves. Branches, delay slots, multi-line expansions, symbol operands
//    and inline asm stay alone; a store never shares a bundle with
//    another memory access, a load not with a store.
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/VSPAInstPrinter.h"
#include "VSPA.h"
#include "VSPAInstrInfo.h"
#include "VSPASlots.h"
#include "VSPASubtarget.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCInst.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Debug.h"
#include "llvm/Target/TargetMachine.h"
#include <optional>
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/CodeGen/LivePhysRegs.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/Function.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include <algorithm>
#include <climits>
#include <map>
#include <vector>

using namespace llvm;

#define DEBUG_TYPE "vspa-hazards"
#define PASS_NAME "VSPA delay slots and pipeline nops"

static cl::opt<bool> Schedule(
    "vspa-sched", cl::init(true), cl::Hidden,
    cl::desc("VSPA: reorder the operations between branches into bundles "
             "(else bundles in program order only)"));

static cl::opt<bool> VraRows(
    "vspa-vra-rows", cl::Hidden, cl::init(true),
    cl::desc("VSPA: VRA accesses depend on each other by row where the row "
             "is known"));
static cl::opt<bool> Modulo(
    "vspa-modulo", cl::Hidden, cl::init(true),
    cl::desc("VSPA: modulo-schedule hardware loop bodies post-RA"));
static cl::opt<int> ModuloGain(
    "vspa-modulo-gain", cl::Hidden, cl::init(1),
    cl::desc("VSPA: bundles per pass modulo scheduling has to gain (0 for "
             "testing: wherever a schedule of two stages or more exists)"));
static cl::opt<int> PadNops(
    "vspa-pad", cl::Hidden, cl::init(0),
    cl::desc("VSPA (testing): one operation per bundle in program order and "
             "this many nops after each AU operation, so that no latency "
             "rule matters: the reference for tests/rand_au.py"));
static cl::opt<unsigned> VraClear(
    "vspa-vra-clear", cl::Hidden, cl::init(2),
    cl::desc("VSPA: clr.VRA at entry and after calls before VRA port "
             "accesses: 0 never, 1 only where the function sets every "
             "pointer it uses itself, 2 always (the ABI: VRA state is "
             "unknown at entry and after a call)"));
static cl::opt<bool> VraNoRanges(
    "vspa-vra-assume-no-ranges", cl::Hidden, cl::init(false),
    cl::desc("VSPA: assume no VRA range is active at function entry (a "
             "pointer steps by its increment unless the function sets a "
             "range or calls)"));

// The VRA rows each access touches (bit r: row r), from the VRA pointers
// as program order leaves them (computeVraRows). Absent: all rows.
static DenseMap<const MachineInstr *, uint8_t> VraRowMask;
// The VRA pointers (bit p: rS0, rS1, rS2, rV, rSt) each access reads
// (first) and steps or sets (second), as the registers VRAP0-4: two
// accesses through the same pointer keep their order.
static DenseMap<const MachineInstr *, std::pair<uint8_t, uint8_t>> VraPorts;
static const unsigned VraPtrReg[5] = {VSPA::VRAP0, VSPA::VRAP1, VSPA::VRAP2,
                                      VSPA::VRAP3, VSPA::VRAP4};

// AU state the instruction descriptions do not carry, by opcode name
// (measured on the ISS; docs/DESIGN.md, "Machine rules beyond the slot
// table").
namespace {
static MachineInstr *setLoopFor(MachineBasicBlock *Body);
enum AUKind : uint8_t {
  AK_None,
  AK_SetPrec,  // set.prec: wr.* sees the V precision 7 bundles later
  AK_Wr,       // wr.*: reads that precision
  AK_SetMode,  // set.Smode, set.rot, ...: seen by its own bundle
  AK_Maf,      // reads the visible V, which an op reaches 4 bundles later
  AK_Sau,      // rcp, rrt, ...: the .sau operations read the result
  AK_SauNco,   // the same in a function that uses the NCO: from a nco to the
               // next rd S1, a SAU result also replaces the latched S1
  AK_AuOfSau,  // cmad.sau, ...: AU operations, V after 4 bundles
  AK_Nco,      // nco: as AK_Sau; also replaces the latched S1 (NcoS1Late),
               // and steps the generator
  AK_NcoSet,   // set.nco, mv/add nco_k, mv nco_freq: seen 3 bundles later
  AK_NcoPhase, // mv nco_phase, gX: 2 bundles later
  AK_NcoRead,  // mv gX, nco_phase
  AK_RdS1,     // may be an S1nco read, which steps the generator
  AK_ScalarLd, // its line also goes to the vector load's data register
  AK_Store,    // a store: changes a later ld.h2l's, ld.l2h's, ld.l2l's offset
  AK_Opaque,   // set.creg, ...: keeps its place among AU operations
};
} // namespace
// Whether the function writes or steps the NCO at all; if not, no order is
// kept for a possible S1nco read.
static bool UsesNco;
// Whether it commits a vector load with a shift (ld.h2l, ld.l2h, ...), whose
// offset every store changes; if not, a store is only a memory access.
static bool UsesShiftLd;
static bool isShiftLd(const MachineInstr &MI) {
  StringRef N =
      MI.getMF()->getSubtarget().getInstrInfo()->getName(MI.getOpcode());
  return N.contains("_ld_h2") || N.contains("_ld_l2");
}
// Every store writes the lowest bit of the vector load's offset, 3 bundles
// later, with the lowest bit of its own half-word address: an sth to an odd
// one sets it, any other store clears it.
static bool isOffsetStore(const MachineInstr &MI) {
  return MI.mayStore() && !MI.isInlineAsm() && !MI.isCall();
}
static AUKind auKindOf(const MachineInstr &MI) {
  const MachineFunction *MF = MI.getMF();
  unsigned Op = MI.getOpcode();
  if (Op == VSPA::MVNCO)
    return MI.getOperand(1).isImm() && MI.getOperand(1).getImm() == 1
               ? AK_NcoPhase
               : AK_NcoSet;
  if (Op == VSPA::VG_V_rd_S)
    return UsesNco &&
                   (!MI.getOperand(0).isImm() || (MI.getOperand(0).getImm() & 2))
               ? AK_RdS1
               : AK_None;
  if (MI.mayLoad() && !MI.isInlineAsm() && !MI.isCall() &&
      MI.getNumExplicitDefs() && !MI.modifiesRegister(VSPA::AULD, nullptr) &&
      !MF->getSubtarget().getInstrInfo()->getName(Op).contains("mvip"))
    return AK_ScalarLd;
  if (UsesShiftLd && isOffsetStore(MI))
    return AK_Store;
  static DenseMap<unsigned, uint8_t> Kinds;
  auto It = Kinds.find(Op);
  auto ForFn = [](AUKind K) {
    return K == AK_Sau && UsesNco ? AK_SauNco : K;
  };
  if (It != Kinds.end())
    return ForFn(AUKind(It->second));
  StringRef N = MF->getSubtarget().getInstrInfo()->getName(Op);
  AUKind K = AK_None;
  if (N.starts_with("VG_")) {
    StringRef M = N.drop_front(5); // VG_<family>_
    if (M.starts_with("set_prec"))
      K = AK_SetPrec;
    else if (M.starts_with("wr_"))
      K = AK_Wr;
    else if (M.starts_with("set_smode") || M.starts_with("set_rot") ||
             M.starts_with("set_xtrm"))
      K = AK_SetMode;
    else if (M.starts_with("maf"))
      K = AK_Maf;
    else if (M.starts_with("rcp") || M.starts_with("rrt") ||
             M.starts_with("srt") || M.starts_with("padd"))
      K = AK_Sau;
    else if (M.contains("_sau_"))
      K = AK_AuOfSau;
    else if (M == "nco_n")
      K = AK_Nco;
    else if (M.starts_with("set_nco") || M.starts_with("mv_id_") ||
             M.starts_with("add_id_"))
      K = AK_NcoSet;
    else if (M == "mv_ag_p_id")
      K = AK_NcoRead;
    else if (M.starts_with("set_creg"))
      K = AK_Opaque;
  }
  Kinds[Op] = K;
  return ForFn(K);
}
// The samples of an nco replace the latched S1 operand 2 bundles later on the
// ISS; on the chip an operation 2 or 3 bundles behind it gives another result.
// So no operation that reads S1 may stand there: one that wants the samples
// counts them as landed after NcoS1Late bundles, one that wants the old
// operand, and a write that must land later, after NcoS1Early.
static const int NcoS1Early = 2, NcoS1Late = 4;
// The latency of MI's write of R (L), as those that must not see it count it.
static int earliestLat(AUKind K, unsigned R, int L) {
  return R == VSPA::AUS1 && (K == AK_Nco || K == AK_SauNco)
             ? std::min(L, NcoS1Early)
             : L;
}
// What it adds to the registers read and written (with the latency).
static void auExtra(AUKind K, bool Defs,
                    SmallVectorImpl<std::pair<unsigned, int>> &Out) {
  switch (K) {
  case AK_SetPrec:
    if (Defs)
      Out.push_back({VSPA::VPREC, 7});
    break;
  case AK_Wr:
    if (!Defs)
      Out.push_back({VSPA::VPREC, 0});
    break;
  case AK_Maf:
    if (!Defs)
      Out.push_back({VSPA::AUV, 0});
    break;
  case AK_Sau:
    if (Defs)
      Out.push_back({VSPA::SAUR, 2});
    break;
  case AK_AuOfSau:
    if (Defs)
      Out.push_back({VSPA::AUV, 4});
    else
      Out.push_back({VSPA::SAUR, 1});
    break;
  case AK_SauNco:
    if (Defs) {
      Out.push_back({VSPA::AUS1, NcoS1Late});
      Out.push_back({VSPA::SAUR, 2});
    }
    break;
  case AK_Nco:
    if (Defs) {
      Out.push_back({VSPA::AUS1, NcoS1Late});
      Out.push_back({VSPA::SAUR, 2});
    }
    Out.push_back({VSPA::NCOS, 1});
    break;
  case AK_NcoSet:
    if (Defs)
      Out.push_back({VSPA::NCOS, 3});
    break;
  case AK_NcoPhase:
    if (Defs)
      Out.push_back({VSPA::NCOS, 2});
    break;
  case AK_RdS1:
    Out.push_back({VSPA::NCOS, 1});
    break;
  case AK_ScalarLd:
  case AK_Store:
    if (Defs)
      Out.push_back({VSPA::AULD, 3});
    break;
  case AK_NcoRead:
    if (!Defs)
      Out.push_back({VSPA::NCOS, 0});
    break;
  case AK_None:
  case AK_SetMode:
  case AK_Opaque:
    break;
  }
}

static cl::opt<bool> PackBundles(
    "vspa-bundles", cl::init(true), cl::Hidden,
    cl::desc("VSPA: put independent operations into one bundle"));

namespace {

constexpr int Ready = -64; // long landed

class VSPAHazards : public MachineFunctionPass {
public:
  static char ID;
  bool Fill = true;
  VSPAHazards(bool Fill = true) : MachineFunctionPass(ID), Fill(Fill) {}
  StringRef getPassName() const override { return PASS_NAME; }
  bool runOnMachineFunction(MachineFunction &MF) override;

private:
  using State = std::vector<int>; // per register: bundle its last write lands
  const VSPAInstrInfo *TII = nullptr;
  unsigned NumRegs = 0;
  DenseMap<const MachineInstr *, SmallVector<MachineInstr *, 2>> Slots;
  SmallPtrSet<const MachineBasicBlock *, 4> LoopHeaders;
  void orderLoops(MachineFunction &MF);
  void finishLoops(MachineFunction &MF);
  SmallPtrSet<const MachineInstr *, 16> InSlot;
  std::unique_ptr<VSPAInstPrinter> Printer;
  // stable: the scheduler keeps pointers while the map grows
  DenseMap<const MachineInstr *, std::unique_ptr<VSPASlots::Op>> OpCache;
  SmallVector<MachineInstr *, 16> Joined;
  // Operations that must issue at fixed distances from a head (an
  // unaligned line load: a commit takes the line that lands in its own
  // bundle): member -> (head, distance); the head maps to itself, 0.
  DenseMap<const MachineInstr *, std::pair<const MachineInstr *, int>> Rigid;
  void splitRigid(MachineFunction &MF);
  bool regionOp(const MachineInstr &MI) const;
  int estimate(MachineBasicBlock &MBB, ArrayRef<MachineInstr *> L);
  struct Node {
    MachineInstr *MI;
    const VSPASlots::Op *Op;
    int Lines, Early;
    bool Load, Store, SideFx, Effects;
    AUKind Kind;
    bool LateRow = false; // mv.w, mv.h gX, [rS0]
    SmallVector<unsigned, 6> Uses;
    SmallVector<std::pair<unsigned, int>, 4> Defs;
    SmallVector<std::pair<unsigned, int>, 8> Preds; // (node, distance)
    int Earliest = 0, Height = 0, Issue = -1;
    int Head = -1, Dist = 0; // rigid group: its head's node and distance
    SmallVector<std::pair<unsigned, int>, 4> Members; // of a head
  };
  struct Rel {
    unsigned From, To;
    int D; // Issue(To) >= Issue(From) + D, D < 0
  };
  // A hardware loop the post-RA loop transformations understand.
  struct LoopShape {
    SmallVector<MachineInstr *, 32> L; // the body's operations
    MachineBasicBlock *P = nullptr;    // holds the set.loop, falls into it
    MachineBasicBlock *Out = nullptr;  // where the loop exits to
    MachineInstr *OutJmp = nullptr;    // by this jump, or falling through
    MachineInstr *SL = nullptr;        // the set.loop
    SmallVector<MachineInstr *, 4> After; // between it and the loop
    // pointers set up there: (register, half-words) at the loop's start
    DenseMap<unsigned, std::pair<unsigned, int64_t>> Derived;
    Register Cnt;                      // its count
    std::optional<int64_t> Known;      // the count's value
  };
  bool loopShape(MachineBasicBlock &Body, LoopShape &S);
  bool moduloTimes(const std::vector<Node> &G, ArrayRef<Rel> Relaxed,
                   unsigned N, int II, SmallVectorImpl<int> &Time);
  // A loop body's memory access: its address is what register Base holds
  // at the start of the iteration, plus Off (half-words; Base 0: unknown).
  struct Access {
    unsigned Base = 0;
    int64_t Off = 0;
    int Size = 0; // half-words; 0: the 64 half-word line around the address
    bool Store = false;
  };
  void loopAddresses(const LoopShape &S, std::vector<Access> &Acc,
                     DenseMap<unsigned, int64_t> &Stride,
                     DenseMap<const MachineInstr *, std::pair<unsigned, int64_t>>
                         &Copies);
  void splitPointers(MachineBasicBlock &Body, LoopShape &S);
  bool pipelineLoop(MachineBasicBlock &Body);
  void cloneAt(MachineBasicBlock &MBB, MachineBasicBlock::iterator At,
               ArrayRef<MachineInstr *> Ops);
  // Modulo-scheduled kernels: bundles per pass, and each operation's cycle.
  // Such a loop is entered with no more in flight than its own back edge
  // leaves: KernelIn is what the block before it leaves, LoopPad the nops
  // that block needs at its end for that.
  DenseMap<MachineBasicBlock *, int> KernelII;
  DenseMap<const MachineInstr *, int> Hint;
  // memory accesses in a kernel (the first from an older or the same
  // iteration) known not to touch the same words
  DenseSet<std::pair<const MachineInstr *, const MachineInstr *>> KernelFree;
  DenseMap<const MachineBasicBlock *, State> KernelIn;
  DenseMap<const MachineBasicBlock *, int> LoopPad;
  DenseMap<const MachineBasicBlock *, BitVector> KernelRegs;
  const BitVector &kernelRegs(MachineBasicBlock &Body) {
    BitVector &B = KernelRegs[&Body];
    if (B.empty()) {
      B.resize(NumRegs);
      SmallVector<unsigned, 8> Rs;
      SmallVector<std::pair<unsigned, int>, 8> Ds;
      for (MachineInstr &MI : Body) {
        Rs.clear();
        regs(MI, false, false, Rs);
        for (unsigned R : Rs)
          B.set(R);
        defsOf(MI, Ds);
        for (auto [R, Lat] : Ds)
          B.set(R);
      }
    }
    return B;
  }
  const VSPASlots::Op *opOf(const MachineInstr &MI);

  static bool isSkipped(const MachineInstr &MI) {
    return MI.isMetaInstruction() || MI.isDebugInstr();
  }
  // The first explicit def has the instruction's latency; a second one (the
  // address register of a post-modify access) is seen in the next bundle.
  // xtrm's latency (ISS: N half-words, M of them searched: N at
  // half precision, halved in even mode; B = 32):
  //   L = log2(min(M, B)) + max(2 + ceil(M / B), 1 + ceil(N / 32)).
  // N and the mode come from the last set.xtrm before it in the block; the
  // precision is taken as half (single searches fewer, so less). Without a
  // set.xtrm in the block: the longest, N = 2048.
  static int xtrmLatency(const MachineInstr &MI) {
    int64_t N = 2048;
    bool Even = false;
    for (const MachineInstr *P = MI.getPrevNode(); P; P = P->getPrevNode())
      if (P->getOpcode() == VSPA::VG_B_set_xtrm_id_p_id_p_id_p_id_p_num ||
          P->getOpcode() == VSPA::VG_B_set_xtrm_id_p_id_p_id_p_id_p_num_1) {
        Even = P->getOperand(2).getImm() == 1;
        N = P->getOperand(4).getImm();
        break;
      }
    int64_t M = std::max<int64_t>(1, Even ? N / 2 : N);
    int64_t MB = std::min<int64_t>(M, 32);
    int Lg = 0;
    while ((int64_t(1) << Lg) < MB)
      ++Lg;
    return Lg + std::max<int64_t>(2 + (M + 31) / 32, 1 + (N + 31) / 32);
  }
  // An IP register read (`mvip gX, #i`) of a word in the slow range
  // 0x40..0xFF reaches gX one bundle later than other reads (vspa-check
  // RULES.md T17-mvip-slow: silicon and ISS); `mvip gX, [gZ]` may read
  // any word, so it counts as slow too.
  static int mvipReadLatency(const MachineInstr &MI) {
    switch (MI.getOpcode()) {
    case VSPA::VG_S_mvip_ag_p_num:
    case VSPA::VG_S_mvip_ag_p_num_p_ag:
    case VSPA::VG_D_mvip_ag_p_num_p_num: {
      int64_t W = MI.getOperand(1).isImm() ? MI.getOperand(1).getImm() : -1;
      return W < 0 || (W >= 0x40 && W <= 0xFF) ? 2 : 1;
    }
    case VSPA::VG_S_mvip_ag_p_p_ag_p:
    case VSPA::VG_S_mvip_ag_p_p_ag_p_p_ag:
      return 2;
    default:
      return 0;
    }
  }
  // An inline asm's outputs: when the last late result of its text lands,
  // counted from the asm's last bundle (one bundle per line). The asm
  // names no latencies, so the late g/a results are read off the
  // mnemonics: ld and mpy 4, div and mod 7, a VRA element read
  // (`mv.w g, [rS0]`, vspa-check T17-vra-read-use) and an IP read 2.
  static int asmLatency(const MachineInstr &MI) {
    StringRef Str = MI.getOperand(0).getSymbolName();
    SmallVector<StringRef, 8> Ls, Ops;
    Str.split(Ls, '\n');
    SmallVector<int, 8> Lat;
    for (StringRef L : Ls) {
      L = L.split("//").first.trim();
      if (L.empty() || L.starts_with(".") || L.ends_with(":"))
        continue;
      int Max = 1;
      Ops.clear();
      L.split(Ops, ';');
      for (StringRef O : Ops) {
        O = O.trim();
        auto [M, Rest] = O.split(' ');
        Rest = Rest.trim();
        bool ToGA = Rest.starts_with("g") || Rest.starts_with("a") ||
                    Rest.starts_with("$");
        int X = 1;
        if (!ToGA)
          ;
        else if (M == "ld" || M.starts_with("ld.") || M == "mpy" ||
                 M.starts_with("mpy."))
          X = 4;
        else if (M == "div" || M == "mod" || M.starts_with("div.") ||
                 M.starts_with("mod."))
          X = 7;
        else if ((M.starts_with("mv.") && Rest.contains("[rS")) ||
                 M == "mvip")
          X = 2;
        Max = std::max(Max, X);
      }
      Lat.push_back(Max);
    }
    int N = Lat.size(), R = 1;
    for (int K = 0; K < N; ++K)
      R = std::max(R, K + Lat[K] - (N - 1));
    return R;
  }
  static int defLat(const MachineInstr &MI, const MachineOperand &MO) {
    if (MI.isInlineAsm())
      return asmLatency(MI);
    if (MI.getOpcode() == VSPA::VG_B_xtrm_ag ||
        MI.getOpcode() == VSPA::VG_B_xtrm_ag_p_ag)
      return xtrmLatency(MI);
    if (int L = mvipReadLatency(MI))
      if (!MO.isImplicit() && MI.getOperandNo(&MO) == 0)
        return L;
    unsigned Lat = VSPAII::lat(MI.getDesc().TSFlags);
    if (!MO.isImplicit() && MI.getOperandNo(&MO) != 0)
      return 1;
    return Lat;
  }
  static bool drains(const MachineInstr &MI) {
    return MI.isCall() || MI.isReturn();
  }
  // The latched AU operands are three registers, one per port: `rd S1`
  // writes S1's (its operand: 1, 2, 4 for S0, S1, S2), the AU operations
  // read all three (AUS in the instruction description).
  static void expand(const MachineInstr &MI, unsigned R,
                     SmallVectorImpl<unsigned> &Out) {
    if (R == VSPA::VRA) {
      static const unsigned Row[8] = {VSPA::VRA0, VSPA::VRA1, VSPA::VRA2,
                                      VSPA::VRA3, VSPA::VRA4, VSPA::VRA5,
                                      VSPA::VRA6, VSPA::VRA7};
      auto It = VraRowMask.find(&MI);
      unsigned M = It == VraRowMask.end() ? 0xFF : It->second;
      for (unsigned K = 0; K < 8; ++K)
        if (M >> K & 1)
          Out.push_back(Row[K]);
      return;
    }
    // only `rd S1` can draw from the NCO (auExtra)
    if (R == VSPA::NCOS && MI.getOpcode() == VSPA::VG_V_rd_S)
      return;
    if (R != VSPA::AUS) {
      Out.push_back(R);
      return;
    }
    static const unsigned Port[3] = {VSPA::AUS0, VSPA::AUS1, VSPA::AUS2};
    unsigned Mask = 7;
    if (MI.getOpcode() == VSPA::VG_V_rd_S && MI.getOperand(0).isImm())
      Mask = MI.getOperand(0).getImm() & 7;
    for (unsigned K = 0; K < 3; ++K)
      if (Mask >> K & 1)
        Out.push_back(Port[K]);
  }
  static void regs(const MachineInstr &MI, bool Defs, bool ExplicitOnly,
                   SmallVectorImpl<unsigned> &Out) {
    for (const MachineOperand &MO : MI.operands()) {
      if (!MO.isReg() || !MO.getReg().isPhysical())
        continue;
      if (ExplicitOnly && MO.isImplicit())
        continue;
      if (Defs ? MO.isDef() : MO.isUse())
        expand(MI, MO.getReg().id(), Out);
    }
    if (ExplicitOnly)
      return;
    SmallVector<std::pair<unsigned, int>, 2> X;
    auExtra(auKindOf(MI), Defs, X);
    for (auto [R, L] : X)
      if (!is_contained(Out, R))
        Out.push_back(R);
    auto It = VraPorts.find(&MI);
    if (It != VraPorts.end())
      for (unsigned P = 0; P < 5; ++P)
        if ((Defs ? It->second.second : It->second.first) >> P & 1)
          Out.push_back(VraPtrReg[P]);
  }
  // Each register MI writes, with the bundles until it is seen.
  static void defsOf(const MachineInstr &MI,
                     SmallVectorImpl<std::pair<unsigned, int>> &Out) {
    Out.clear();
    for (const MachineOperand &MO : MI.operands())
      if (MO.isReg() && MO.isDef() && MO.getReg().isPhysical()) {
        SmallVector<unsigned, 3> Rs;
        expand(MI, MO.getReg().id(), Rs);
        for (unsigned R : Rs)
          Out.push_back({R, defLat(MI, MO)});
      }
    SmallVector<std::pair<unsigned, int>, 2> X;
    auExtra(auKindOf(MI), true, X);
    for (auto [R, L] : X) {
      auto Old = find_if(Out, [R = R](auto &D) { return D.first == R; });
      if (Old != Out.end())
        Old->second = L;
      else
        Out.push_back({R, L});
    }
    auto It = VraPorts.find(&MI);
    if (It != VraPorts.end())
      for (unsigned P = 0; P < 5; ++P)
        if (It->second.second >> P & 1)
          Out.push_back({VraPtrReg[P], 1});
  }
  // Registers the branch itself reads at issue: for calls and returns only
  // the explicit ones (arguments and results only have to have landed when
  // the target starts, which draining ensures).
  static void branchUses(const MachineInstr &MI,
                         SmallVectorImpl<unsigned> &Out) {
    regs(MI, false, drains(MI), Out);
  }

  bool slotCandidate(const MachineInstr &P, const MachineInstr &Br) const;
  void fillSlots(MachineBasicBlock &MBB);
  void buildGraph(ArrayRef<MachineInstr *> R, unsigned Copies,
                  std::vector<Node> &G, std::vector<Rel> &Relaxed,
                  function_ref<bool(unsigned, unsigned)> Free = nullptr);
  void scheduleRegion(MachineBasicBlock &MBB, ArrayRef<MachineInstr *> R,
                      MachineBasicBlock::iterator At, State &Avail, int &T,
                      bool Emit);
  void walk(MachineBasicBlock &MBB, State Avail, bool Emit,
            DenseMap<MachineBasicBlock *, State> *Out);
};

char VSPAHazards::ID = 0;

bool VSPAHazards::slotCandidate(const MachineInstr &P,
                                const MachineInstr &Br) const {
  if (isSkipped(P) || P.isTerminator() || P.isCall() || P.isReturn() ||
      P.isBranch() || P.isInlineAsm() || P.hasUnmodeledSideEffects() ||
      P.getOpcode() == VSPA::NOP || InSlot.count(&P))
    return false;
  uint64_t F = P.getDesc().TSFlags;
  if (VSPAII::lines(F) != 1 || VSPAII::delay(F))
    return false;
  SmallVector<unsigned, 4> Defs, BrUses, Uses, BrDefs;
  regs(P, true, false, Defs);
  branchUses(Br, BrUses);
  for (unsigned D : Defs)
    if (is_contained(BrUses, D))
      return false;
  // Nor may it read what the branch writes (the flags of a cmp; jmp.<c>).
  regs(P, false, false, Uses);
  regs(Br, true, false, BrDefs);
  for (unsigned U : Uses)
    if (is_contained(BrDefs, U))
      return false;
  return true;
}

void VSPAHazards::fillSlots(MachineBasicBlock &MBB) {
  SmallVector<MachineInstr *, 8> Branches;
  bool SeenTerminator = false;
  for (MachineInstr &MI : MBB) {
    // A second terminator (jmp after jmp.<c> or after a hardware loop's end)
    // runs only on one path: what stood before the first may not move
    // behind it.
    bool Second = MI.isTerminator() && SeenTerminator;
    SeenTerminator |= MI.isTerminator();
    if (!VSPAII::delay(MI.getDesc().TSFlags) || Second)
      continue;
    Branches.push_back(&MI);
  }
  for (MachineInstr *Br : Branches) {
    // The two instructions right before the branch, nearest first.
    SmallVector<MachineInstr *, 2> C;
    MachineBasicBlock::iterator I = Br->getIterator();
    while (C.size() < 2 && I != MBB.begin()) {
      --I;
      if (isSkipped(*I))
        continue;
      if (!slotCandidate(*I, *Br))
        break;
      C.push_back(&*I);
    }
    bool Drain = drains(*Br);
    auto Lat = [](const MachineInstr *M) {
      AUKind K = auKindOf(*M);
      return std::max({(int)VSPAII::lat(M->getDesc().TSFlags),
                       mvipReadLatency(*M),
                       K == AK_Nco || K == AK_SauNco ? NcoS1Late : 0});
    };
    // Slot 1 (and 2): the result must have landed by the target's start
    // for calls and returns: Lat <= 3 - slot.
    if (!C.empty() && Drain && Lat(C[0]) > 2)
      C.clear();
    if (C.size() == 2) {
      bool Ok = !Drain || (Lat(C[0]) <= 1 && Lat(C[1]) <= 2);
      // The later one reads the earlier one's result one bundle on.
      SmallVector<unsigned, 4> D1, U0;
      regs(*C[1], true, false, D1);
      regs(*C[0], false, false, U0);
      for (unsigned R : D1)
        if (is_contained(U0, R) && Lat(C[1]) > 1)
          Ok = false;
      if (!Ok)
        C.pop_back();
    }
    if (C.empty())
      continue;
    std::reverse(C.begin(), C.end()); // program order
    MachineBasicBlock::iterator After = std::next(Br->getIterator());
    for (MachineInstr *M : C) {
      MBB.splice(After, &MBB, M->getIterator());
      InSlot.insert(M);
    }
    Slots[Br] = C;
  }
}

// The bundles an inline asm statement takes: its non-empty lines (a line
// is one bundle, `op; op;` included).
static int asmBundles(const MachineInstr &MI) {
  StringRef Str = MI.getOperand(0).getSymbolName();
  int N = 0;
  SmallVector<StringRef, 8> Ls;
  Str.split(Ls, '\n');
  for (StringRef L : Ls) {
    L = L.split("//").first.trim();
    if (!L.empty() && !L.starts_with(".") && !L.ends_with(":"))
      ++N;
  }
  return N;
}

// The operation of MI for bundling, if it may share a bundle at all.
const VSPASlots::Op *VSPAHazards::opOf(const MachineInstr &MI) {
  auto It = OpCache.find(&MI);
  if (It != OpCache.end())
    return It->second.get();
  It = OpCache.try_emplace(&MI).first;
  if (!Printer || isSkipped(MI) || MI.isTerminator() || MI.isCall() ||
      MI.isReturn() || MI.isBranch() || MI.isInlineAsm() ||
      InSlot.count(&MI) || MI.getOpcode() == VSPA::NOP ||
      MI.getOpcode() == VSPA::LOOPEND || MI.getOpcode() == VSPA::VLDPAIR ||
      MI.getOpcode() == VSPA::VLDU || MI.getOpcode() == VSPA::SETLOOP)
    return nullptr;
  uint64_t F = MI.getDesc().TSFlags;
  if (VSPAII::lines(F) > 1 || VSPAII::delay(F))
    return nullptr;
  MCInst I;
  I.setOpcode(MI.getOpcode());
  for (const MachineOperand &MO : MI.operands()) {
    if (MO.isReg()) {
      if (!MO.isImplicit())
        I.addOperand(MCOperand::createReg(MO.getReg()));
    } else if (MO.isImm()) {
      I.addOperand(MCOperand::createImm(MO.getImm()));
    } else if (!MO.isRegMask()) {
      return nullptr; // symbols, blocks: stay alone
    }
  }
  std::string Text;
  raw_string_ostream OS(Text);
  Printer->printInstruction(&I, 0, OS);
  if (StringRef(Text).contains('\n'))
    return nullptr;
  VSPASlots::Op O = VSPASlots::makeOp(Text);
  if (O.Cands.empty() || O.HasSym || O.IsFnop || O.IsPseudo)
    return nullptr;
  It->second = std::make_unique<VSPASlots::Op>(std::move(O));
  return It->second.get();
}

// The dependences between the operations R, each to the later ones; with
// Copies = 2, R is repeated, which gives a loop's dependences on the next
// iteration. Free(I, J): the memory accesses I and J touch different words.
void VSPAHazards::buildGraph(ArrayRef<MachineInstr *> R, unsigned Copies,
                             std::vector<Node> &G, std::vector<Rel> &Relaxed,
                             function_ref<bool(unsigned, unsigned)> Free) {
  unsigned N0 = R.size(), N = N0 * Copies;
  G.assign(N, Node());
  for (unsigned I = 0; I < N; ++I) {
    Node &X = G[I];
    X.MI = R[I % N0];
    X.Op = opOf(*X.MI);
    uint64_t F = X.MI->getDesc().TSFlags;
    X.Lines = std::max(1u, VSPAII::lines(F));
    X.Early = VSPAII::earlyRead(F);
    X.Load = X.MI->mayLoad() || (X.Op && !X.Op->Store && X.Op->Base >= 0);
    X.Store = X.MI->mayStore() || (X.Op && X.Op->Store);
    // The AU operations (VG_*) state what they read and write of the AU
    // as registers (VSPAInstrInfoAU.td); other effects keep their order.
    X.SideFx = X.MI->hasUnmodeledSideEffects();
    X.Kind = auKindOf(*X.MI);
    X.LateRow = X.MI->getOpcode() == VSPA::VG_B_mv_w_ag_p_p_r_p ||
                X.MI->getOpcode() == VSPA::VG_B_mv_h_ag_p_p_r_p;
    StringRef Name = TII->getName(X.MI->getOpcode());
    X.Effects = X.SideFx && !(X.Op && X.Lines == 1 && Name.starts_with("VG_"));
    // An IP register access (mvip) is a device access: IP writes keep
    // their order (a configuration write may reset the others, the control
    // write starts the engine), and since the engine reads and writes data
    // memory, they keep their order with loads and stores too.
    if (Name.contains("_mvip_")) {
      X.Effects = true;
      X.Load = X.Store = true;
    }
    regs(*X.MI, false, false, X.Uses);
    defsOf(*X.MI, X.Defs);
  }
  // rigid groups: all of a group is in the region (its operations are
  // consecutive and none ends a region)
  {
    DenseMap<const MachineInstr *, unsigned> Idx;
    for (unsigned I = 0; I < N0; ++I)
      Idx[G[I].MI] = I;
    for (unsigned I = 0; I < N; ++I) {
      auto It = Rigid.find(G[I].MI);
      if (It == Rigid.end())
        continue;
      auto H = Idx.find(It->second.first);
      if (H == Idx.end())
        report_fatal_error("VSPAHazards: rigid group split across regions");
      G[I].Head = H->second + I / N0 * N0;
      G[I].Dist = It->second.second;
      G[G[I].Head].Members.push_back({I, G[I].Dist});
    }
  }
  auto SameGroup = [&](unsigned I, unsigned J) {
    return G[I].Head >= 0 && G[I].Head == G[J].Head;
  };
  auto Land = [](const Node &X, int L) { return X.Lines - 1 + L; };
  // dependences, from each operation to the later ones
  for (unsigned J = 0; J < N; ++J) {
    Node &Y = G[J];
    auto Add = [&](unsigned I, int D) {
      for (auto &[P, PD] : Y.Preds)
        if (P == I) {
          PD = std::max(PD, D);
          return;
        }
      Y.Preds.push_back({I, D});
    };
    for (unsigned I = 0; I < J; ++I) {
      const Node &X = G[I];
      if (SameGroup(I, J)) // their distances are fixed
        continue;
      for (auto [Rg, L] : X.Defs) {
        if (is_contained(Y.Uses, Rg)) // read after write
          Add(I, Land(X, L) + Y.Early);
        for (auto [Rg2, L2] : Y.Defs)
          if (Rg2 == Rg) { // write after write: lands later
            int D = std::max(
                0, Land(X, L) - Land(Y, earliestLat(Y.Kind, Rg, L2)) + 1);
            if (VSPA::GPRRegClass.contains(Rg) ||
                VSPA::ARRegClass.contains(Rg))
              D = std::max(D, Land(X, L) - 1);
            Add(I, D);
          }
      }
      for (unsigned Rg : X.Uses)
        for (auto [Rg2, L2] : Y.Defs)
          if (Rg2 == Rg) { // write after read: lands after the read
            // The AU's latched operands and result are pipeline registers:
            // a write landing after the read may issue before it (NXP's
            // `rd S1; rd S2` / `rd S1; rd S2` / `cmad` / `cmad`). Such an
            // edge is a constraint to check, not a precedence: see Relaxed.
            int D = 1 - Land(Y, earliestLat(Y.Kind, Rg, L2)) - X.Early;
            if (Rg == VSPA::NCOS || Rg == VSPA::SAUR ||
                (Rg == VSPA::AUCFG && Y.Kind == AK_SetMode))
              Add(I, 1); // seen by operations of its own bundle
            else if (X.LateRow && Rg >= VSPA::VRA0 && Rg <= VSPA::VRA7)
              Add(I, 1); // mv.w gX, [rS0] sees its own bundle's row write
            else if (D < 0 && (Rg == VSPA::AUS0 || Rg == VSPA::AUS1 ||
                          Rg == VSPA::AUS2 || Rg == VSPA::AUV ||
                          Rg == VSPA::AULD))
              Relaxed.push_back({I, J, D});
            else
              Add(I, 0);
          }
      if (((X.Store && (Y.Load || Y.Store)) || (X.Load && Y.Store)) &&
          !(Free && !X.Effects && !Y.Effects && Free(I, J)))
        Add(I, 1);
      if (X.Effects && Y.Effects)
        Add(I, 0);
      if ((X.Kind == AK_Opaque && Y.SideFx) ||
          (Y.Kind == AK_Opaque && X.SideFx))
        Add(I, 1);
      if (X.Lines > 1 || Y.Lines > 1 || !X.Op || !Y.Op)
        if (X.SideFx || Y.SideFx || X.Load || X.Store || Y.Load || Y.Store)
          Add(I, 0);
    }
  }
}

// The operations between two branches (calls, loop ends, inline asm),
// scheduled into bundles from T on: a list scheduler over the dependences
// the nop rules state (a read waits for the write it sees, a write lands
// after the write before it and after every read of the old value, memory
// accesses keep their order around a store, operations with effects beyond
// their operands keep their order), each cycle filled by priority (longest
// path to the region's end) with operations that fit the bundle
// (VSPASlots). An operation without a known encoding, or of several lines,
// takes its bundles alone.
void VSPAHazards::scheduleRegion(MachineBasicBlock &MBB,
                                 ArrayRef<MachineInstr *> R,
                                 MachineBasicBlock::iterator At, State &Avail,
                                 int &T, bool Emit) {
  unsigned N = R.size();
  std::vector<Node> G;
  std::vector<Rel> Relaxed;
  auto Free = [&](unsigned I, unsigned J) {
    return KernelFree.count({R[I], R[J]}) != 0;
  };
  if (KernelII.count(&MBB))
    buildGraph(R, 1, G, Relaxed, Free);
  else
    buildGraph(R, 1, G, Relaxed);
  auto Land = [](const Node &X, int L) { return X.Lines - 1 + L; };
  // a modulo-scheduled kernel: every operation at its cycle of the schedule
  int KernelLen = 0;
  if (auto It = KernelII.find(&MBB); It != KernelII.end() && N &&
                                     all_of(R, [&](const MachineInstr *MI) {
                                       return Hint.count(MI);
                                     }))
    KernelLen = It->second;
  for (Node &X : G) {
    // what is still in flight from before the region
    int E = T;
    for (unsigned Rg : X.Uses)
      E = std::max(E, Avail[Rg] + X.Early);
    for (auto [Rg, L] : X.Defs) {
      E = std::max(E, Avail[Rg] - L + 1);
      if (VSPA::GPRRegClass.contains(Rg) || VSPA::ARRegClass.contains(Rg))
        E = std::max(E, Avail[Rg] - 1);
    }
    X.Earliest = KernelLen ? std::max(E, T + Hint.lookup(X.MI)) : E;
  }
  // priority: the longest path to the end of the region
  for (unsigned I = N; I-- > 0;) {
    G[I].Height = std::max(G[I].Height, G[I].Lines);
    for (auto [P, D] : G[I].Preds)
      G[P].Height = std::max(G[P].Height, D + G[I].Height);
    if (G[I].Head >= 0) {
      Node &H = G[G[I].Head];
      H.Height = std::max(H.Height, G[I].Dist + G[I].Height);
    }
  }

  LLVM_DEBUG({
    if (Emit)
      for (unsigned I = 0; I < N; ++I) {
        dbgs() << I << " h" << G[I].Height << " e" << G[I].Earliest
               << (G[I].Op ? "" : " noop") << " L" << G[I].Lines << ":";
        for (auto [P, D] : G[I].Preds)
          dbgs() << " " << P << "+" << D;
        dbgs() << "  " << *G[I].MI;
      }
  });
  // cycle by cycle
  unsigned Placed = 0;
  int C = T, Busy = T; // multi-line operations hold their bundles alone
  std::vector<std::vector<unsigned>> Bundles;
  // the members of rigid groups placed ahead, by cycle
  std::map<int, std::vector<unsigned>> Reserved;
  for (unsigned Try = 0;; ++Try) {
    Placed = 0;
    C = Busy = T;
    Bundles.clear();
    Reserved.clear();
    for (Node &X : G)
      X.Issue = -1;
    auto ReadyAt = [&](const Node &X, int Cyc) {
      if (X.Earliest > Cyc)
        return false;
      for (auto [P, D] : X.Preds)
        if (G[P].Issue < 0 || G[P].Issue + D > Cyc)
          return false;
      return true;
    };
    auto ReservedIn = [&](int From, int To) {
      auto It = Reserved.lower_bound(From);
      return It != Reserved.end() && It->first < To;
    };
    // whether X fits a bundle of Ops (all single-line operations)
    auto FitsWith = [&](const Node &X, SmallVectorImpl<const VSPASlots::Op *> &Ops,
                        ArrayRef<unsigned> In) {
      if (!X.Op || X.Lines > 1)
        return false;
      if (!all_of(In, [&](unsigned K) { return G[K].Op; }))
        return false;
      Ops.push_back(X.Op);
      bool F = VSPASlots::legalBundle(Ops) && VSPASlots::issBundleOk(Ops);
      Ops.pop_back();
      return F;
    };
    while (Placed < N || ReservedIn(C, INT_MAX)) {
      if (C < Busy) {
        ++C;
        continue;
      }
      std::vector<unsigned> B;
      SmallVector<const VSPASlots::Op *, 6> Ops;
      if (auto It = Reserved.find(C); It != Reserved.end()) {
        B = It->second;
        for (unsigned K : B)
          Ops.push_back(G[K].Op);
        Reserved.erase(It);
      }
      bool Alone = false;
      for (bool More = true; More && !Alone;) {
        More = false;
        SmallVector<unsigned, 16> Cands;
        for (unsigned I = 0; I < N; ++I)
          if (G[I].Issue < 0 && (G[I].Head < 0 || G[I].Head == (int)I) &&
              ReadyAt(G[I], C))
            Cands.push_back(I);
        llvm::stable_sort(Cands, [&](unsigned A, unsigned Bn) {
          if (KernelLen) {
            int HA = Hint.lookup(G[A].MI), HB = Hint.lookup(G[Bn].MI);
            if (HA != HB)
              return HA < HB;
          }
          return G[A].Height > G[Bn].Height;
        });
        for (unsigned I : Cands) {
          Node &X = G[I];
          bool Fits;
          if (!X.Members.empty()) {
            // the whole group: each member at its distance, ready then and
            // fitting the bundle there
            Fits = FitsWith(X, Ops, B);
            for (auto [M, D] : X.Members) {
              if (!Fits || D == 0)
                continue;
              const Node &Y = G[M];
              bool Ok = true;
              for (auto [P, PD] : Y.Preds)
                Ok &= G[P].Issue >= 0 && G[P].Issue + PD <= C + D;
              Ok &= Y.Earliest <= C + D;
              if (Ok) {
                SmallVector<const VSPASlots::Op *, 6> F;
                auto It = Reserved.find(C + D);
                std::vector<unsigned> In;
                if (It != Reserved.end())
                  In = It->second;
                for (unsigned K : In)
                  F.push_back(G[K].Op);
                Ok = FitsWith(Y, F, In);
              }
              Fits &= Ok;
            }
            if (Fits && C + 1 < Busy)
              Fits = false;
          } else if (!X.Op || X.Lines > 1) {
            Fits = B.empty() && !ReservedIn(C + 1, C + X.Lines);
          } else {
            Ops.push_back(X.Op);
            Fits = all_of(B, [&](unsigned K) { return G[K].Op; }) &&
                   VSPASlots::legalBundle(Ops) && VSPASlots::issBundleOk(Ops);
            Ops.pop_back();
          }
          if (!Fits)
            continue;
          X.Issue = C;
          B.push_back(I);
          ++Placed;
          More = true;
          for (auto [M, D] : X.Members)
            if (M != I) {
              G[M].Issue = C + D;
              Reserved[C + D].push_back(M);
              ++Placed;
            }
          if (!X.Op || X.Lines > 1) {
            Alone = true;
            Busy = C + X.Lines;
            break;
          }
          Ops.push_back(X.Op);
          break; // others may now be ready in this cycle
        }
      }
      while ((int)Bundles.size() < C - T)
        Bundles.emplace_back();
      Bundles.push_back(B);
      ++C;
      if (Busy < C)
        Busy = C;
    }
    // the relaxed write-after-read edges: a broken one raises the writer's
    // earliest cycle to what the reader's last placement asks, and the
    // region is scheduled again; after 16 passes a broken edge becomes a
    // precedence (each such pass removes one, so this ends)
    bool Broken = false;
    for (unsigned K = 0; K < Relaxed.size();) {
      Rel E = Relaxed[K];
      if (G[E.To].Issue >= G[E.From].Issue + E.D) {
        ++K;
        continue;
      }
      Broken = true;
      if (Try < 16) {
        G[E.To].Earliest = std::max(G[E.To].Earliest, G[E.From].Issue + E.D);
        ++K;
        continue;
      }
      G[E.To].Preds.push_back({E.From, 0});
      Relaxed.erase(Relaxed.begin() + K);
    }
    if (!Broken)
      break;
  }
  int End = std::max({C, Busy, T + KernelLen});
  for (const Node &X : G)
    for (auto [Rg, L] : X.Defs)
      Avail[Rg] = std::max(Avail[Rg], X.Issue + Land(X, L));
  if (Emit) {
    for (int K = 0; K < End - T; ++K) {
      if (K < (int)Bundles.size() && !Bundles[K].empty()) {
        bool First = true;
        for (unsigned I : Bundles[K]) {
          MBB.splice(At, &MBB, G[I].MI->getIterator());
          if (!First)
            Joined.push_back(G[I].MI);
          First = false;
        }
        continue;
      }
      // the bundles a multi-line operation spans are its own
      bool Inside = false;
      for (const Node &X : G)
        Inside |= X.Lines > 1 && X.Issue >= 0 && X.Issue < T + K &&
                  T + K < X.Issue + X.Lines;
      if (!Inside)
        BuildMI(MBB, At, DebugLoc(), TII->get(VSPA::NOP));
    }
  }
  T = End;
}

void VSPAHazards::walk(MachineBasicBlock &MBB, State Avail, bool Emit,
                       DenseMap<MachineBasicBlock *, State> *Out) {
  auto Send = [&](MachineBasicBlock *To, int T) {
    if (!Out)
      return;
    State S(NumRegs);
    for (unsigned R = 0; R < NumRegs; ++R)
      S[R] = std::max(Ready, Avail[R] - T);
    // a modulo-scheduled kernel waits for nothing the block before it
    // started (KernelIn, LoopPad)
    if (To != &MBB && KernelII.count(To)) {
      State &K = KernelIn[To];
      K.resize(NumRegs, Ready);
      const BitVector &Own = kernelRegs(*To);
      for (unsigned R = 0; R < NumRegs; ++R)
        if (Own[R]) {
          K[R] = std::max(K[R], S[R]);
          S[R] = Ready;
        }
    }
    State &D = (*Out)[To];
    if (D.empty())
      D.assign(NumRegs, Ready);
    for (unsigned R = 0; R < NumRegs; ++R)
      D[R] = std::max(D[R], S[R]);
  };
  auto Nops = [&](MachineBasicBlock::iterator At, int N) {
    if (Emit)
      for (int K = 0; K < N; ++K)
        BuildMI(MBB, At, DebugLoc(), TII->get(VSPA::NOP));
  };

  SmallVector<MachineInstr *, 32> List;
  for (MachineInstr &MI : MBB)
    List.push_back(&MI);

  int T = 0;
  bool FallsThrough = true;
  bool First = true;
  SmallVector<unsigned, 8> Uses, Defs;
  SmallVector<std::pair<unsigned, int>, 8> DL;
  // The last bundle (at T - 1), while operations may still join it.
  SmallVector<const VSPASlots::Op *, 4> CurOps;
  MachineInstr *CurLast = nullptr;
  bool CurMem = false, CurStore = false;
  bool Sched = Printer && Schedule && !PadNops;
  SmallVector<MachineInstr *, 32> Region;
  auto Flush = [&](MachineBasicBlock::iterator At) {
    if (!Region.empty())
      scheduleRegion(MBB, Region, At, Avail, T, Emit);
    Region.clear();
  };
  for (MachineInstr *MI : List) {
    if (isSkipped(*MI) || InSlot.count(MI))
      continue;
    if (Sched && MI->getOpcode() != VSPA::LOOPEND &&
        MI->getOpcode() != VSPA::SETLOOP && MI->getOpcode() != VSPA::NOP &&
        // frame references ([sp-k]) do not name sp: nothing crosses a
        // change of sp
        !MI->modifiesRegister(VSPA::SP, nullptr) && !MI->isInlineAsm() &&
        !MI->isTerminator() && !MI->isCall() && !MI->isReturn() &&
        !VSPAII::delay(MI->getDesc().TSFlags)) {
      Region.push_back(MI);
      continue;
    }
    Flush(MI->getIterator());
    // A hardware loop's end takes no time: the machine goes back to the
    // first bundle after the last one.
    if (MI->getOpcode() == VSPA::LOOPEND) {
      Send(MI->getOperand(0).getMBB(), T);
      CurLast = nullptr;
      continue;
    }
    const VSPASlots::Op *MO0 = opOf(*MI);
    bool Load = MI->mayLoad() || (MO0 && !MO0->Store && MO0->Base >= 0);
    bool Store = MI->mayStore() || (MO0 && MO0->Store);
    if (!PadNops && MO0 && CurLast && MI->getPrevNode() == CurLast &&
        !(Store && CurMem) && !(Load && CurStore)) {
      // Could it issue at T - 1, beside the last bundle?
      uint64_t F0 = MI->getDesc().TSFlags;
      int Early0 = VSPAII::earlyRead(F0);
      int E0 = T - 1;
      Uses.clear();
      regs(*MI, false, false, Uses);
      for (unsigned R : Uses)
        E0 = std::max(E0, Avail[R] + Early0);
      defsOf(*MI, DL);
      for (auto [R, L] : DL) {
        E0 = std::max(E0, Avail[R] - earliestLat(auKindOf(*MI), R, L) + 1);
        if (VSPA::GPRRegClass.contains(R) || VSPA::ARRegClass.contains(R))
          E0 = std::max(E0, Avail[R] - 1);
      }
      SmallVector<const VSPASlots::Op *, 5> Try(CurOps.begin(), CurOps.end());
      Try.push_back(MO0);
      LLVM_DEBUG(if (Emit) dbgs() << "join? E0=" << E0 << " T-1=" << T - 1
                                  << " legal=" << VSPASlots::legalBundle(Try)
                                  << " " << *MI);
      if (E0 == T - 1 && VSPASlots::legalBundle(Try) &&
          VSPASlots::issBundleOk(Try)) {
        for (auto [R, L] : DL)
          Avail[R] = E0 + L;
        CurOps.push_back(MO0);
        CurLast = MI;
        CurMem |= Load || Store;
        CurStore |= Store;
        if (Emit)
          Joined.push_back(MI);
        continue;
      }
    }
    CurLast = nullptr;
    uint64_t F = MI->getDesc().TSFlags;
    int Lines = std::max(1u, VSPAII::lines(F));
    if (MI->isInlineAsm()) {
      // one bundle per line of text; an empty asm (a compiler barrier)
      // takes no time
      Lines = asmBundles(*MI);
      if (Lines == 0)
        continue;
    }
    int Early = VSPAII::earlyRead(F);
    bool Delay = VSPAII::delay(F) != 0;
    int E = T;
    // A hardware loop's first bundle is not next to its set.loop: a
    // branch into one waits for that (the fall-through case is at the end).
    if (Delay && !drains(*MI))
      for (const MachineOperand &MO : MI->operands())
        if (MO.isMBB() && LoopHeaders.count(MO.getMBB()) &&
            MO.getMBB() != &MBB)
          E = std::max(E, Avail[VSPA::LC] - Lines - 2);
    (void)First;

    Uses.clear();
    Defs.clear();
    if (Delay)
      branchUses(*MI, Uses);
    else
      regs(*MI, false, false, Uses);
    regs(*MI, true, false, Defs);
    for (unsigned R : Uses)
      E = std::max(E, Avail[R] + Early);
    defsOf(*MI, DL);
    for (auto [R, L] : DL) {
      E = std::max(E, Avail[R] - earliestLat(auKindOf(*MI), R, L) + 1);
      // A late result (ld, mpy: 4; div, mod: 7) also overwrites a younger
      // late write of the same g or a register issued 1 .. L-2 bundles
      // after it (vspa-check T18, ISS-measured): wait until L-1.
      if (VSPA::GPRRegClass.contains(R) || VSPA::ARRegClass.contains(R))
        E = std::max(E, Avail[R] - 1);
    }

    ArrayRef<MachineInstr *> S;
    if (Delay) {
      auto It = Slots.find(MI);
      if (It != Slots.end())
        S = It->second;
      // Slot k issues at E + Lines - 1 + k.
      for (unsigned K = 0; K < S.size(); ++K) {
        int Off = Lines - 1 + (int)K + 1;
        int SLat = std::max((int)VSPAII::lat(S[K]->getDesc().TSFlags),
                            mvipReadLatency(*S[K]));
        SmallVector<unsigned, 4> SU, SD;
        regs(*S[K], false, false, SU);
        regs(*S[K], true, false, SD);
        for (unsigned R : SU) {
          bool FromSlot = false;
          for (unsigned J = 0; J < K; ++J) {
            SmallVector<unsigned, 4> PD;
            regs(*S[J], true, false, PD);
            FromSlot |= is_contained(PD, R);
          }
          if (!FromSlot)
            E = std::max(E, Avail[R] - Off);
        }
        for (unsigned R : SD) {
          E = std::max(E, Avail[R] - SLat + 1 - Off);
          if (VSPA::GPRRegClass.contains(R) || VSPA::ARRegClass.contains(R))
            E = std::max(E, Avail[R] - 1 - Off); // T18, as above
        }
      }
      // Calls and returns: everything lands before the target starts.
      if (drains(*MI))
        for (unsigned R = 0; R < NumRegs; ++R)
          E = std::max(E, Avail[R] - Lines - 2);
    }

    Nops(MI->getIterator(), E - T);
    for (auto [R, L] : DL)
      Avail[R] = E + Lines - 1 + L;
    if (!Delay) {
      T = E + Lines;
      if (PadNops > 0 && TII->getName(MI->getOpcode()).starts_with("VG_")) {
        Nops(std::next(MI->getIterator()), PadNops);
        T += PadNops;
      }
      if (MO0) {
        CurOps.assign(1, MO0);
        CurLast = MI;
        CurMem = Load || Store;
        CurStore = Store;
      }
      continue;
    }

    for (unsigned K = 0; K < S.size(); ++K) {
      int Issue = E + Lines + (int)K;
      SmallVector<std::pair<unsigned, int>, 4> SL;
      defsOf(*S[K], SL);
      for (auto [R, L] : SL)
        Avail[R] = Issue + L;
    }
    MachineBasicBlock::iterator AfterSlots = std::next(MI->getIterator());
    for (unsigned K = 0; K < S.size(); ++K)
      AfterSlots = std::next(S[K]->getIterator());
    Nops(AfterSlots, 2 - (int)S.size());
    T = E + Lines + 2;

    if (MI->isCall()) {
      std::fill(Avail.begin(), Avail.end(), Ready);
      continue;
    }
    if (MI->isReturn()) {
      FallsThrough = false;
      break;
    }
    for (const MachineOperand &MO : MI->operands())
      if (MO.isMBB())
        Send(MO.getMBB(), T);
    if (MI->isBarrier()) {
      FallsThrough = false;
      break;
    }
  }
  if (FallsThrough)
    Flush(MBB.end());
  if (FallsThrough) {
    MachineFunction::iterator Next = std::next(MBB.getIterator());
    if (Next != MBB.getParent()->end()) {
      if (LoopHeaders.count(&*Next) && &*Next != &MBB &&
          Avail[VSPA::LC] > T) {
        Nops(MBB.end(), Avail[VSPA::LC] - T);
        T = Avail[VSPA::LC];
      }
      if (int Pad = LoopPad.lookup(&*Next); Pad && &*Next != &MBB) {
        Nops(MBB.end(), Pad);
        T += Pad;
      }
      Send(&*Next, T);
    }
  }
}

// VRA rows. The VRA is 8 rows of 64 half-words. The machine model
// (vspa-model Machine/Step.lean readPort, Run.lean phaseVra, State.lean
// Rag.step) gives the row each access touches:
//   rd Sn                  reads row (rSn / 64) % 8, then rSn steps; at
//                          single precision lanes 32..63 come from the
//                          odd row of the pair (r | 1), which modes that
//                          pass the whole line through hand on (wide())
//   wr.*                   writes row (rV / 64) % 8, then rV steps
//   fill.w / mv.w [rV], g  write row (rV / 64) % 8, then rV steps
//   mv.w / mv.h g, [rS0]   read row (rS0 / 64) % 8, then rS0 steps (ISS)
//   ld.<mode> Rx, clr Rx   write row x
// A step adds the pointer's increment modulo 2^9, unless the pointer is at
// the wrap address of an active range (it then jumps to the range start).
// Pointers are known after set.VRAptr with a number until an access steps
// them with an unknown increment or possibly active range, and after
// clr.VRA (everything 0, no range). Ranges are unknown at function entry;
// -vspa-vra-assume-no-ranges takes them as off unless the function sets
// one or calls. Every other access to the VRA counts as all rows and makes
// the pointers unknown; so do calls and inline asm. Rows are computed per
// block in program order, before any instruction moves.
namespace {
struct VraPtrs {
  int Ptr[5], Incr[5]; // rS0, rS1, rS2, rV, rSt; -1 unknown / INT_MIN
  bool NoRange[5];
  // Whether a rd of the port may read the pair's odd row too: source
  // precision and mode (-1: unknown)
  int Prec[3] = {-1, -1, -1}, Mode[3] = {-1, -1, -1};
  bool wide(int P) const {
    if (Prec[P] == 0 || Prec[P] == 1) // half_fixed, half: one row
      return false;
    int M = Mode[P];
    if (P == 0) // hlinecplx .. i1i1r1r1, real1 .. word, cplx1
      return !((M >= 1 && M <= 4) || (M >= 6 && M <= 10) || M == 14);
    if (P == 1) // hlinecplx, cplx1 .. r2c_conj, nco .. r2c_re0
      return !(M == 1 || (M >= 6 && M <= 9) || (M >= 11 && M <= 14));
    return !(M >= 1 && M <= 4) && M != 6; // S2: not straight, i1i2r1r2
  }
  void forgetModes() {
    for (int P = 0; P < 3; ++P)
      Prec[P] = Mode[P] = -1;
  }
  void forget(bool RangesOff) {
    for (int P = 0; P < 5; ++P) {
      Ptr[P] = -1;
      Incr[P] = INT32_MIN;
      NoRange[P] = RangesOff;
    }
  }
  static int bits(int P) { return P == 4 ? 3 : 9; }
  int row(int P) const {
    if (Ptr[P] < 0)
      return -1;
    return P == 4 ? Ptr[P] % 8 : (Ptr[P] / 64) % 8;
  }
  void step(int P) {
    if (Ptr[P] < 0)
      return;
    if (Incr[P] == INT32_MIN || !NoRange[P]) {
      Ptr[P] = -1;
      return;
    }
    int M = 1 << bits(P);
    Ptr[P] = ((Ptr[P] + Incr[P]) % M + M) % M;
  }
};
} // namespace

// The pointers an operation reads and steps or sets (VraPorts).
static std::pair<uint8_t, uint8_t> vraPortsOf(const MachineInstr &MI,
                                              const VSPAInstrInfo *TII) {
  const std::pair<uint8_t, uint8_t> None = {0, 0}, All = {0x1F, 0x1F};
  unsigned Op = MI.getOpcode();
  StringRef N = TII->getName(Op);
  if (Op == VSPA::VLDPAIR)
    return All; // its filler may be an rd
  if (!N.starts_with("VG_"))
    return None;
  auto One = [](int P, bool Read) -> std::pair<uint8_t, uint8_t> {
    return {uint8_t(Read ? 1 << P : 0), uint8_t(1 << P)};
  };
  if (Op == VSPA::VG_V_rd_S) {
    int64_t M = MI.getOperand(0).isImm() ? MI.getOperand(0).getImm() : 0;
    int P = M == 1 ? 0 : M == 2 ? 1 : M == 4 ? 2 : -1;
    return P < 0 ? All : One(P, true);
  }
  if (N.contains("vraptr_") || N.contains("vraincr_")) {
    if (N.contains("_num_p_num_p_num_p_num_p_num") || N.contains("_mv_vraptr_"))
      return All;
    if (N.ends_with("_1"))
      return One(0, false);
    if (!MI.getOperand(0).isImm())
      return All;
    static const int P[4] = {4, 3, 2, 1};
    int64_t V = MI.getOperand(0).getImm();
    return V >= 0 && V < 4 ? One(P[V], false) : All;
  }
  if (Op == VSPA::VG_B_clr_vra_n || N.contains("vrarange") ||
      N.contains("_xtrm_") || N.contains("_rol_") || N.contains("_ror_"))
    return All;
  if (N.starts_with("VG_V_ld_") || Op == VSPA::VG_V_clr_R)
    return None;
  if (N.starts_with("VG_V_wr_"))
    return One(3, true);
  if (Op == VSPA::VG_B_mv_w_ag_p_p_r_p || Op == VSPA::VG_B_mv_h_ag_p_p_r_p)
    return One(0, true); // reads through rS0 and steps it, like rd
  bool R = MI.readsRegister(VSPA::VRA, nullptr),
       W = MI.modifiesRegister(VSPA::VRA, nullptr);
  if (W && !R && (N.contains("_fill_") || N.contains("_mv_")))
    return One(3, true); // fill / mv [rV]
  if (R && !W && N.contains("_st"))
    return One(4, true); // vector stores through rSt
  if (R || W)
    return All;
  return None;
}

// VRA state at entry and after a call is unknown (the ABI, docs/DESIGN.md:
// NXP's code clears it in the callee and returns with ranges set). A
// clr.VRA there, before a port access is reachable, makes the pointers,
// increments and ranges known. -vspa-vra-clear=2 (default) puts it in
// wherever a port access follows. =1 only where it cannot change what the
// function computes even for code that relies on inherited state: every
// port access reachable from there is preceded, on every path, by the
// function's own set.VRAptr of that port (and set.VRAincr when the access
// steps it), and not after a call in a function that sets a range. Never
// in a function with inline asm (its accesses are not seen).
namespace {
struct VraNeed {
  uint8_t NeedPtr = 0, NeedIncr = 0, SetPtr = 0, SetIncr = 0;
};
} // namespace
static VraNeed vraNeedOf(const MachineInstr &MI, const VSPAInstrInfo *TII) {
  VraNeed R;
  unsigned Op = MI.getOpcode();
  StringRef N = TII->getName(Op);
  if (Op == VSPA::VG_B_clr_vra_n) {
    R.SetPtr = R.SetIncr = 0x1F;
    return R;
  }
  bool Ptr = N.starts_with("VG_") && !N.contains("_mv_vraptr_") &&
             N.contains("vraptr_"),
       Incr = N.starts_with("VG_") && N.contains("vraincr_");
  if (Ptr || Incr) {
    auto P = vraPortsOf(MI, TII).second;
    (Ptr ? R.SetPtr : R.SetIncr) = P;
    return R;
  }
  if (N.contains("vrarange") || N.contains("_mv_vraptr_"))
    return R;
  auto [Rd, Wr] = vraPortsOf(MI, TII);
  R.NeedPtr = Rd;
  R.NeedIncr = Rd & Wr;
  return R;
}

// Whether the function owns its VRA state from (MBB, From) on (above), and
// whether any port access is reachable from there at all.
static bool ownsVraState(MachineBasicBlock &Start,
                         MachineBasicBlock::iterator From,
                         const VSPAInstrInfo *TII, bool &Any) {
  Any = false;
  using St = std::pair<uint8_t, uint8_t>; // ptr set, incr set
  DenseMap<MachineBasicBlock *, St> In;
  SmallVector<MachineBasicBlock *, 8> Work;
  auto Run = [&](MachineBasicBlock &MBB, MachineBasicBlock::iterator I,
                 St S) -> bool {
    for (; I != MBB.end(); ++I) {
      VraNeed N = vraNeedOf(*I, TII);
      if (N.NeedPtr || N.NeedIncr) {
        Any = true;
        if ((N.NeedPtr & ~S.first) || (N.NeedIncr & ~S.second))
          return false;
      }
      S.first |= N.SetPtr;
      S.second |= N.SetIncr;
    }
    for (MachineBasicBlock *Succ : MBB.successors()) {
      auto It = In.find(Succ);
      if (It == In.end()) {
        In[Succ] = S;
        Work.push_back(Succ);
      } else if ((It->second.first & S.first) != It->second.first ||
                 (It->second.second & S.second) != It->second.second) {
        It->second.first &= S.first;
        It->second.second &= S.second;
        Work.push_back(Succ);
      }
    }
    return true;
  };
  if (!Run(Start, From, {0, 0}))
    return false;
  while (!Work.empty()) {
    MachineBasicBlock *B = Work.pop_back_val();
    if (!Run(*B, B->begin(), In[B]))
      return false;
  }
  return true;
}

static void insertVraClears(MachineFunction &MF, const VSPAInstrInfo *TII) {
  if (!VraClear || !VraRows)
    return;
  bool Access = false, Range = false;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB) {
      if (MI.isInlineAsm())
        return;
      VraNeed N = vraNeedOf(MI, TII);
      Access |= N.NeedPtr || N.NeedIncr;
      Range |= TII->getName(MI.getOpcode()).contains("vrarange");
    }
  if (!Access)
    return;
  bool Abi = VraClear >= 2;
  auto Wanted = [&](MachineBasicBlock &MBB, MachineBasicBlock::iterator At) {
    bool Any;
    bool Owned = ownsVraState(MBB, At, TII, Any);
    return Any && (Abi || Owned);
  };
  auto Clear = [&](MachineBasicBlock &MBB, MachineBasicBlock::iterator At) {
    BuildMI(MBB, At, DebugLoc(), TII->get(VSPA::VG_B_clr_vra_n));
  };
  // after calls first (the entry's clr.VRA is no call)
  if (!Range || Abi)
    for (MachineBasicBlock &MBB : MF)
      for (MachineInstr &MI : make_early_inc_range(MBB)) {
        if (!MI.isCall() || MI.isReturn() || MI.isTerminator())
          continue;
        auto Next = std::next(MI.getIterator());
        if (Next != MBB.end() && Next->getOpcode() == VSPA::VG_B_clr_vra_n)
          continue;
        if (Wanted(MBB, Next))
          Clear(MBB, Next);
      }
  MachineBasicBlock &E = MF.front();
  for (MachineInstr &MI : E) { // already cleared before any VRA use
    if (MI.getOpcode() == VSPA::VG_B_clr_vra_n)
      return;
    VraNeed N = vraNeedOf(MI, TII);
    if (N.NeedPtr || N.NeedIncr || N.SetPtr || N.SetIncr || MI.isCall())
      break;
  }
  if (Wanted(E, E.begin()))
    Clear(E, E.begin());
}

static void computeVraRows(MachineFunction &MF, const VSPAInstrInfo *TII) {
  VraRowMask.clear();
  VraPorts.clear();
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB) {
      auto P = vraPortsOf(MI, TII);
      if (P.first || P.second)
        VraPorts[&MI] = P;
    }
  if (!VraRows)
    return;
  bool RangesOff = VraNoRanges;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB) {
      StringRef N = TII->getName(MI.getOpcode());
      if (MI.isCall() || N.contains("vrarange"))
        RangesOff = false;
    }
  // set.VRAptr / set.VRAincr operand: rSt 0, rV 1, rS2 2, rS1 3 (VGEnum1);
  // the `_1` forms are rS0
  auto PortOf = [](const MachineInstr &MI, StringRef N) -> int {
    if (N.ends_with("_1"))
      return 0;
    if (!MI.getOperand(0).isImm())
      return -1;
    static const int P[4] = {4, 3, 2, 1};
    int64_t V = MI.getOperand(0).getImm();
    return V >= 0 && V < 4 ? P[V] : -1;
  };
  auto RowBit = [](int R) -> int { return R < 0 ? 0xFF : 1 << R; };
  // Forward over the blocks to a fixed point (a pointer is known at a
  // block's start when every predecessor leaves the same value), then once
  // more recording the rows.
  auto Transfer = [&](MachineBasicBlock &MBB, VraPtrs S, bool Record) {
    auto Row = [&](MachineInstr &MI, int R) {
      if (Record)
        VraRowMask[&MI] = RowBit(R);
    };
    for (MachineInstr &MI : MBB) {
      if (MI.isMetaInstruction() || MI.isDebugInstr())
        continue;
      if (MI.isCall() || MI.isInlineAsm()) {
        S.forget(false);
        S.forgetModes();
        continue;
      }
      StringRef N = TII->getName(MI.getOpcode());
      bool UsesVra = MI.readsRegister(VSPA::VRA, nullptr) ||
                     MI.modifiesRegister(VSPA::VRA, nullptr);
      unsigned Op = MI.getOpcode();
      if (N.starts_with("VG_") &&
          (N.contains("_set_vraptr_") || N.contains("_seta_vraptr_") ||
           N.contains("_setb_vraptr_"))) {
        if (N.contains("_num_p_num_p_num_p_num_p_num")) {
          // all five at once; taken only when they are equal (the order
          // of the operands is not pinned down here)
          int64_t V0 = MI.getOperand(0).getImm();
          bool Same = true;
          for (int P = 1; P < 5; ++P)
            Same &= MI.getOperand(P).getImm() == V0;
          for (int P = 0; P < 5; ++P)
            S.Ptr[P] = Same ? int(V0 % (1 << VraPtrs::bits(P))) : -1;
        } else {
          int P = PortOf(MI, N);
          const MachineOperand &V =
              MI.getOperand(MI.getNumExplicitOperands() - 1);
          if (P < 0)
            S.forget(false);
          else
            S.Ptr[P] = V.isImm() ? int(V.getImm() % (1 << VraPtrs::bits(P)))
                                 : -1;
        }
        continue;
      }
      if (N.starts_with("VG_") &&
          (N.contains("_set_vraincr_") || N.contains("_seta_vraincr_") ||
           N.contains("_setb_vraincr_"))) {
        if (N.contains("_num_p_num_p_num_p_num_p_num")) {
          int64_t V0 = MI.getOperand(0).getImm();
          bool Same = true;
          for (int P = 1; P < 5; ++P)
            Same &= MI.getOperand(P).getImm() == V0;
          for (int P = 0; P < 5; ++P)
            S.Incr[P] = Same ? int(V0) : INT32_MIN;
        } else {
          int P = PortOf(MI, N);
          const MachineOperand &V =
              MI.getOperand(MI.getNumExplicitOperands() - 1);
          if (P < 0)
            S.forget(false);
          else
            S.Incr[P] = V.isImm() ? int(V.getImm()) : INT32_MIN;
        }
        continue;
      }
      if (N.starts_with("VG_B_set_prec_")) {
        for (int P = 0; P < 3; ++P)
          S.Prec[P] = MI.getOperand(P).isImm() ? int(MI.getOperand(P).getImm())
                                               : -1;
        continue;
      }
      if (N.starts_with("VG_B_set_smode_")) {
        // the forms that name all three ports; others may leave one
        unsigned First = N == "VG_B_set_smode_id_p_id_p_id_1"      ? 0
                         : N == "VG_B_set_smode_id_p_id_p_id_p_id" ? 1
                                                                   : 9;
        for (unsigned P = 0; P < 3; ++P)
          S.Mode[P] = First < 9 && MI.getOperand(First + P).isImm()
                          ? int(MI.getOperand(First + P).getImm())
                          : -1;
        continue;
      }
      if (Op == VSPA::VG_B_clr_vra_n) {
        for (int P = 0; P < 5; ++P) {
          S.Ptr[P] = 0;
          S.Incr[P] = 0;
          S.NoRange[P] = true;
        }
        continue;
      }
      if (N.contains("vrarange") || N.contains("_mv_vraptr_")) {
        S.forget(false);
        continue;
      }
      if (Op == VSPA::VG_V_rd_S && MI.getOperand(0).isImm()) {
        int64_t M = MI.getOperand(0).getImm();
        int P = M == 1 ? 0 : M == 2 ? 1 : M == 4 ? 2 : -1;
        if (P < 0) {
          S.forget(false);
          continue;
        }
        Row(MI, S.row(P));
        if (Record && S.row(P) >= 0 && S.wide(P))
          VraRowMask[&MI] |= 1 << (S.row(P) | 1);
        S.step(P);
        continue;
      }
      if (N.starts_with("VG_V_wr_")) {
        bool OneRow = N == "VG_V_wr_straight_n" ||
                      N == "VG_V_wr_hlinecplx_n" || N == "VG_V_wr_even_n" ||
                      N == "VG_V_wr_fn_n";
        Row(MI, OneRow ? S.row(3) : -1);
        S.step(3);
        continue;
      }
      if (Op == VSPA::VG_B_fill_w_p_r_p_p_ag || Op == VSPA::VG_B_mv_w_p_r_p_p_ag) {
        Row(MI, S.row(3));
        S.step(3);
        continue;
      }
      if (Op == VSPA::VG_B_mv_w_ag_p_p_r_p || Op == VSPA::VG_B_mv_h_ag_p_p_r_p) {
        Row(MI, S.row(0));
        S.step(0);
        continue;
      }
      if (N.starts_with("VG_V_ld_") && N.ends_with("_R") &&
          MI.getOperand(0).isImm()) {
        Row(MI, int(MI.getOperand(0).getImm() & 7));
        continue;
      }
      if (Op == VSPA::VG_V_clr_R && MI.getOperand(0).isImm()) {
        Row(MI, int(MI.getOperand(0).getImm() & 7));
        continue;
      }
      if (Op == VSPA::VG_A_st_p_ag_p_num || Op == VSPA::VG_A_st_p_ag_p_num_1) {
        Row(MI, S.row(4));
        S.step(4);
        continue;
      }
      // anything else on the VRA or its pointers: all rows, pointers lost
      if (UsesVra || VraPorts.count(&MI))
        S.forget(false);
    }
    return S;
  };
  auto Meet = [](VraPtrs &A, const VraPtrs &B) {
    for (int P = 0; P < 5; ++P) {
      if (A.Ptr[P] != B.Ptr[P])
        A.Ptr[P] = -1;
      if (A.Incr[P] != B.Incr[P])
        A.Incr[P] = INT32_MIN;
      A.NoRange[P] = A.NoRange[P] && B.NoRange[P];
    }
    for (int P = 0; P < 3; ++P) {
      if (A.Prec[P] != B.Prec[P])
        A.Prec[P] = -1;
      if (A.Mode[P] != B.Mode[P])
        A.Mode[P] = -1;
    }
  };
  auto Same = [](const VraPtrs &A, const VraPtrs &B) {
    for (int P = 0; P < 5; ++P)
      if (A.Ptr[P] != B.Ptr[P] || A.Incr[P] != B.Incr[P] ||
          A.NoRange[P] != B.NoRange[P])
        return false;
    for (int P = 0; P < 3; ++P)
      if (A.Prec[P] != B.Prec[P] || A.Mode[P] != B.Mode[P])
        return false;
    return true;
  };
  DenseMap<MachineBasicBlock *, VraPtrs> Exit;
  auto EntryOf = [&](MachineBasicBlock &MBB) {
    VraPtrs S;
    S.forget(RangesOff);
    if (&MBB == &MF.front() || MBB.isEHPad() || MBB.hasAddressTaken())
      return S;
    bool Any = false;
    for (MachineBasicBlock *P : MBB.predecessors()) {
      auto It = Exit.find(P);
      if (It == Exit.end())
        continue;
      if (!Any)
        S = It->second;
      else
        Meet(S, It->second);
      Any = true;
    }
    if (!Any)
      S.forget(false);
    return S;
  };
  ReversePostOrderTraversal<MachineFunction *> RPOT(&MF);
  for (int Iter = 0; Iter < 64; ++Iter) {
    bool Changed = false;
    for (MachineBasicBlock *MBB : RPOT) {
      VraPtrs Out = Transfer(*MBB, EntryOf(*MBB), false);
      auto It = Exit.find(MBB);
      if (It == Exit.end() || !Same(It->second, Out)) {
        Exit[MBB] = Out;
        Changed = true;
      }
    }
    if (!Changed)
      break;
    if (Iter == 63) // no fixed point: rows unknown
      return;
  }
  for (MachineBasicBlock &MBB : MF)
    Transfer(MBB, EntryOf(MBB), true);
}

// Whether the region scheduler takes MI (VSPAHazards::walk).
bool VSPAHazards::regionOp(const MachineInstr &MI) const {
  return !isSkipped(MI) && MI.getOpcode() != VSPA::LOOPEND &&
         MI.getOpcode() != VSPA::SETLOOP && MI.getOpcode() != VSPA::NOP &&
         !MI.modifiesRegister(VSPA::SP, nullptr) && !MI.isInlineAsm() &&
         !MI.isTerminator() && !MI.isCall() && !MI.isReturn() &&
         !VSPAII::delay(MI.getDesc().TSFlags);
}

// Bundles per pass of a loop body in the steady state: the region
// scheduler run three times, each starting with what the one before left
// in flight.
int VSPAHazards::estimate(MachineBasicBlock &MBB, ArrayRef<MachineInstr *> L) {
  State Avail(NumRegs, Ready);
  int T = 0;
  for (int R = 0; R < 3; ++R) {
    T = 0;
    scheduleRegion(MBB, L, MBB.end(), Avail, T, false);
    for (int &A : Avail)
      A = std::max(Ready, A - T);
  }
  return T;
}

// What the loop transformations below need of a hardware loop.
bool VSPAHazards::loopShape(MachineBasicBlock &Body, LoopShape &S) {
  MachineFunction &MF = *Body.getParent();
  auto No = [&](int Why) {
    LLVM_DEBUG(dbgs() << "vspa-loop: " << MF.getName() << " " << Body.size()
                      << " refused, reason " << Why << "\n");
    return false;
  };
  MachineBasicBlock::iterator End = Body.getFirstTerminator();
  auto &L = S.L;
  MachineBasicBlock *&P = S.P, *&Out = S.Out;
  MachineInstr *&OutJmp = S.OutJmp, *&SL = S.SL;
  Register &Cnt = S.Cnt;
  std::optional<int64_t> &Known = S.Known;
  for (MachineInstr &MI : make_range(Body.begin(), End)) {
    if (isSkipped(MI))
      continue;
    if (!regionOp(MI))
      return No(1);
    L.push_back(&MI);
  }
  if (L.size() < 2 || L.size() > 200)
    return No(2);
  // the exit: the block after the loop, or the target of a jump after
  // LOOPEND
  for (MachineInstr &T : make_range(std::next(End), Body.end())) {
    if (T.getOpcode() != VSPA::JMP || OutJmp)
      return No(3);
    OutJmp = &T;
    Out = T.getOperand(0).getMBB();
  }
  if (!Out) {
    MachineFunction::iterator N = std::next(Body.getIterator());
    if (N == MF.end())
      return No(4);
    Out = &*N;
  }
  if (Body.succ_size() != 2 || !Body.isSuccessor(Out) ||
      !Body.isSuccessor(&Body))
    return No(5);
  // the set.loop: in the only other predecessor, followed by terminators
  // only, and that block falls into the loop
  for (MachineBasicBlock *Q : Body.predecessors())
    if (Q != &Body) {
      if (P)
        return No(6);
      P = Q;
    }
  if (!P || P->succ_size() != 1 ||
      std::next(P->getIterator()) != Body.getIterator())
    return No(7);
  for (MachineInstr &MI : *P)
    if (MI.getOpcode() == VSPA::SETLOOP)
      SL = &MI;
  if (!SL || !SL->getOperand(0).isReg())
    return No(8);
  for (MachineInstr &MI :
       make_range(std::next(MachineBasicBlock::iterator(SL)), P->end()))
    if (!MI.isTerminator() && !isSkipped(MI)) {
      if (!regionOp(MI))
        return No(9);
      S.After.push_back(&MI);
    }
  Cnt = SL->getOperand(0).getReg();
  for (MachineInstr &MI :
       llvm::reverse(make_range(P->begin(), MachineBasicBlock::iterator(SL))))
    if (MI.modifiesRegister(Cnt, nullptr)) {
      if (MI.getOpcode() == VSPA::MVi && MI.getOperand(1).isImm())
        Known = MI.getOperand(1).getImm();
      break;
    }
  return true;
}

// Copies of Ops before At, their rigid groups included.
void VSPAHazards::cloneAt(MachineBasicBlock &MBB,
                          MachineBasicBlock::iterator At,
                          ArrayRef<MachineInstr *> Ops) {
  DenseMap<const MachineInstr *, MachineInstr *> Map;
  for (MachineInstr *MI : Ops) {
    MachineInstr *C = MBB.getParent()->CloneMachineInstr(MI);
    MBB.insert(At, C);
    Map[MI] = C;
  }
  for (MachineInstr *MI : Ops)
    if (auto It = Rigid.find(MI); It != Rigid.end()) {
      auto [Head, D] = It->second; // Rigid may grow below
      Rigid[Map[MI]] = {Map[Head], D};
    }
}

// Where a loop body's memory accesses go, as far as they are a register's
// value at the start of the iteration plus a constant: the addresses are
// followed through copies, constant additions and post-modification.
// Stride: what an iteration adds to such a register. Copies: what each
// `mv aX, aY` of the body copies.
void VSPAHazards::loopAddresses(
    const LoopShape &S, std::vector<Access> &Acc,
    DenseMap<unsigned, int64_t> &Stride,
    DenseMap<const MachineInstr *, std::pair<unsigned, int64_t>> &Copies) {
  ArrayRef<MachineInstr *> L = S.L;
  auto Val = S.Derived; // base 0: unknown
  auto Get = [&](Register R) {
    auto It = Val.find(R.id());
    return It == Val.end() ? std::pair<unsigned, int64_t>{R.id(), 0}
                           : It->second;
  };
  Acc.assign(L.size(), Access());
  for (unsigned I = 0; I < L.size(); ++I) {
    const MachineInstr &MI = *L[I];
    Access &A = Acc[I];
    A.Store = MI.mayStore();
    auto At = [&](unsigned Reg, int64_t Off, int Size) {
      auto V = Get(MI.getOperand(Reg).getReg());
      A.Base = V.first;
      A.Off = V.second + Off;
      A.Size = Size;
    };
    std::pair<unsigned, int64_t> New = {0, 0};
    Register Def; // the address register written, New its value
    switch (MI.getOpcode()) {
    case VSPA::LDW:
    case VSPA::STW:
      At(1, MI.getOperand(2).getImm(), 2);
      break;
    case VSPA::LDH:
    case VSPA::LDHS:
    case VSPA::STH:
      At(1, MI.getOperand(2).getImm(), 1);
      break;
    case VSPA::LDWpi:
    case VSPA::LDHpi:
      At(2, 0, MI.getOpcode() == VSPA::LDWpi ? 2 : 1);
      Def = MI.getOperand(1).getReg();
      New = Get(MI.getOperand(2).getReg());
      New.second += MI.getOperand(3).getImm();
      break;
    case VSPA::STWpi:
    case VSPA::STHpi:
      At(2, 0, MI.getOpcode() == VSPA::STWpi ? 2 : 1);
      Def = MI.getOperand(0).getReg();
      New = Get(MI.getOperand(2).getReg());
      New.second += MI.getOperand(3).getImm();
      break;
    case VSPA::VG_A_st_p_ag_p_num:
      A.Store = true;
      [[fallthrough]];
    case VSPA::VG_A_ld_p_ag_p_num:
    case VSPA::VG_A_ld_laddr_p_ag_p_num:
      At(1, 0, 0);
      Def = MI.getOperand(0).getReg();
      New = Get(MI.getOperand(1).getReg());
      New.second += MI.getOperand(2).getImm() *
                    (MI.getOpcode() == VSPA::VG_A_ld_laddr_p_ag_p_num ? 64 : 1);
      break;
    case VSPA::MVaa:
      Def = MI.getOperand(0).getReg();
      New = Get(MI.getOperand(1).getReg());
      Copies[&MI] = New;
      break;
    case VSPA::ADDAri:
      Def = MI.getOperand(0).getReg();
      if (MI.getOperand(2).isImm()) {
        New = Get(MI.getOperand(1).getReg());
        New.second += MI.getOperand(2).getImm();
      }
      break;
    default:
      break;
    }
    // an ordered (volatile) access keeps its place
    if (A.Base && A.Size && MI.hasOrderedMemoryRef())
      A.Base = 0;
    for (const MachineOperand &MO : MI.operands())
      if (MO.isReg() && MO.isDef() && MO.getReg().isPhysical())
        Val[MO.getReg().id()] = MO.getReg() == Def
                                    ? New
                                    : std::pair<unsigned, int64_t>{0, 0};
  }
  for (unsigned R : VSPA::ARRegClass) {
    auto V = Get(R);
    if (V.first == R)
      Stride[R] = V.second;
  }
}

// Two accesses with the same base value, the second's address D higher:
// they can touch the same word only for Lo < D < Hi. A line access takes
// the aligned line its address lies in.
static std::pair<int64_t, int64_t> overlap(int Size1, int Size2) {
  if (!Size1 && !Size2)
    return {-64, 64};
  return {Size1 ? Size2 ? -Size2 : -64 : -63 - Size2,
          Size2 ? Size1 ? Size1 : 64 : 63 + Size1};
}

// `mv aX, aY; ld [aX]+n` with aY stepped once an iteration by a constant
// ties the load to the operation that steps aY (often the store at the end
// of the iteration). Such a copy gets a pointer of its own, set up before
// the loop and stepped by its last access.
void VSPAHazards::splitPointers(MachineBasicBlock &Body, LoopShape &S) {
  MachineFunction &MF = *Body.getParent();
  const MachineRegisterInfo &MRI = MF.getRegInfo();
  std::vector<Access> Acc;
  DenseMap<unsigned, int64_t> Stride;
  DenseMap<const MachineInstr *, std::pair<unsigned, int64_t>> Copies;
  loopAddresses(S, Acc, Stride, Copies);
  bool Any = false;
  for (unsigned I = 0; I < S.L.size(); ++I) {
    MachineInstr *C = S.L[I];
    auto It = Copies.find(C);
    if (It == Copies.end() || !It->second.first)
      continue;
    auto [Base, Off] = It->second;
    auto St = Stride.find(Base);
    Register X = C->getOperand(0).getReg();
    if (St == Stride.end() || !St->second || X.id() == Base)
      continue;
    // the copy's life: up to the next write of X that does not step it
    SmallVector<MachineInstr *, 4> Uses;
    MachineInstr *LastStep = nullptr;
    int64_t Total = 0;
    bool Ok = true, Ends = false;
    for (unsigned K = I + 1; K < S.L.size() && !Ends && Ok; ++K) {
      MachineInstr *MI = S.L[K];
      bool Reads = MI->readsRegister(X, nullptr);
      bool Writes = MI->modifiesRegister(X, nullptr);
      if (!Reads) {
        Ends = Writes;
        continue;
      }
      Uses.push_back(MI);
      if (!Writes)
        continue;
      unsigned Op = MI->getOpcode();
      if (Op != VSPA::VG_A_ld_p_ag_p_num && Op != VSPA::VG_A_st_p_ag_p_num &&
          Op != VSPA::VG_A_ld_laddr_p_ag_p_num) {
        Ok = false;
        break;
      }
      bool Lines = Op == VSPA::VG_A_ld_laddr_p_ag_p_num;
      Total += MI->getOperand(2).getImm() * (Lines ? 64 : 1);
      if (!Lines)
        LastStep = MI;
    }
    if (!Ok || !LastStep ||
        (!Ends && (Body.isLiveIn(X) || S.Out->isLiveIn(X))))
      continue;
    // a register the loop and what follows it leave alone
    Register F;
    LivePhysRegs Live(*MF.getSubtarget().getRegisterInfo());
    Live.addLiveOuts(*S.P);
    for (unsigned R : VSPA::ARRegClass) {
      if (MRI.isReserved(R) || Live.contains(R) || S.Out->isLiveIn(R) ||
          Body.isLiveIn(R))
        continue;
      if (!MRI.isPhysRegUsed(R) &&
          is_contained(ArrayRef(MRI.getCalleeSavedRegs(),
                                [&] {
                                  const MCPhysReg *E = MRI.getCalleeSavedRegs();
                                  while (*E)
                                    ++E;
                                  return E;
                                }()),
                       R))
        continue;
      bool Used = false;
      for (MachineInstr *MI : S.L)
        if (MI != C && !is_contained(Uses, MI))
          Used |= MI->readsRegister(R, nullptr) ||
                  MI->modifiesRegister(R, nullptr);
      if (!Used) {
        F = R;
        break;
      }
    }
    if (!F)
      continue;
    // the last access steps the pointer to where the next iteration needs it
    MachineOperand &Inc = LastStep->getOperand(2);
    int64_t Old = Inc.getImm();
    Inc.setImm(Old + St->second - Total);
    OpCache.erase(LastStep);
    if (!opOf(*LastStep)) { // no encoding
      Inc.setImm(Old);
      OpCache.erase(LastStep);
      continue;
    }
    for (MachineInstr *MI : Uses) {
      for (MachineOperand &MO : MI->operands())
        if (MO.isReg() && MO.getReg() == X) {
          MO.setReg(F);
          if (MO.isDef())
            MO.setIsDead(false);
          else
            MO.setIsKill(false);
        }
      OpCache.erase(MI);
    }
    MachineBasicBlock::iterator At = S.P->getFirstTerminator();
    MachineInstr *New =
        Off ? BuildMI(*S.P, At, DebugLoc(), TII->get(VSPA::ADDAri), F)
                  .addReg(Base)
                  .addImm(Off)
            : BuildMI(*S.P, At, DebugLoc(), TII->get(VSPA::MVaa), F)
                  .addReg(Base);
    S.After.push_back(New);
    S.Derived[F.id()] = {Base, Off};
    LLVM_DEBUG(dbgs() << "vspa-modulo: own pointer " << *New);
    C->eraseFromParent();
    OpCache.erase(C);
    S.L.erase(S.L.begin() + I);
    Any = true;
    fullyRecomputeLiveIns({&Body, S.P});
    Copies.clear();
    Stride.clear();
    loopAddresses(S, Acc, Stride, Copies);
    --I;
  }
  if (Any)
    computeVraRows(MF, TII);
}

// Iterative modulo scheduling (Rau) of the loop body G[0..N), whose second
// copy G[N..2N) carries the dependences on the next iteration: a cycle for
// every operation such that iterations started II bundles apart keep every
// dependence and every bundle, cycles taken modulo II, is legal.
bool VSPAHazards::moduloTimes(const std::vector<Node> &G,
                              ArrayRef<Rel> Relaxed, unsigned N, int II,
                              SmallVectorImpl<int> &Time) {
  // a rigid group is one unit, placed by its head
  auto Head = [&](unsigned I) { return G[I].Head < 0 ? I : G[I].Head; };
  struct Edge {
    unsigned From, To;
    int D; // Time(To) >= Time(From) + D, for units, the back edge included
  };
  std::vector<Edge> Es;
  auto AddEdge = [&](unsigned From, unsigned To, int D) {
    bool Next = To >= N; // From is always in the first copy
    To %= N;
    unsigned U = Head(From), V = Head(To);
    D += G[From].Dist - G[To].Dist - (Next ? II : 0);
    if (U == V)
      return D <= 0;
    Es.push_back({U, V, D});
    return true;
  };
  for (unsigned J = 0; J < 2 * N; ++J)
    for (auto [P, D] : G[J].Preds)
      if (P < N && !AddEdge(P, J, D))
        return false;
  for (const Rel &E : Relaxed)
    if (E.From < N && !AddEdge(E.From, E.To, E.D))
      return false;
  std::vector<SmallVector<unsigned, 8>> OutE(N), InE(N);
  for (unsigned K = 0; K < Es.size(); ++K) {
    OutE[Es[K].From].push_back(K);
    InE[Es[K].To].push_back(K);
  }
  // priority: the longest path; none exists if a recurrence needs more
  // than II bundles
  std::vector<int> Height(N, 0);
  std::vector<int> Via(N, -1); // the edge that gave the height
  for (unsigned Pass = 0;; ++Pass) {
    bool Changed = false;
    for (unsigned K = Es.size(); K-- > 0;) {
      int H = Height[Es[K].To] + Es[K].D;
      if (H > Height[Es[K].From]) {
        Height[Es[K].From] = H;
        Via[Es[K].From] = K;
        Changed = true;
      }
    }
    if (!Changed)
      break;
    if (Pass > N) {
      LLVM_DEBUG({
        dbgs() << "vspa-modulo: II " << II << ": recurrence\n";
        unsigned U = 0;
        while (Via[U] < 0)
          ++U;
        for (unsigned K = 0; K < N; ++K)
          U = Es[Via[U]].To;
        unsigned Start = U;
        do {
          const Edge &E = Es[Via[U]];
          dbgs() << "  +" << E.D << " after " << *G[U].MI;
          U = E.To;
        } while (U != Start);
      });
      return false;
    }
  }
  SmallVector<unsigned, 32> Units;
  for (unsigned I = 0; I < N; ++I)
    if (Head(I) == I)
      Units.push_back(I);
  llvm::stable_sort(Units, [&](unsigned A, unsigned B) {
    return Height[A] > Height[B];
  });
  constexpr int None = INT_MIN;
  std::vector<int> At(N, None), Last(N, None);
  std::vector<SmallVector<unsigned, 6>> Rows(II); // operations, not units
  auto ForOps = [&](unsigned U, auto F) {
    if (G[U].Members.empty())
      F(U, 0);
    for (auto [M, D] : G[U].Members)
      F(M, D);
  };
  auto Row = [&](int T) { return ((T % II) + II) % II; };
  auto Unplace = [&](unsigned U) {
    ForOps(U, [&](unsigned M, int D) {
      llvm::erase(Rows[Row(At[U] + D)], M);
    });
    At[U] = None;
  };
  // a group stays inside one pass of the kernel, which is one region
  auto InPass = [&](unsigned U, int T) {
    bool Ok = true;
    ForOps(U, [&](unsigned, int D) { Ok &= Row(T) + D < II; });
    return Ok;
  };
  auto Fits = [&](unsigned U, int T) {
    bool Ok = InPass(U, T);
    ForOps(U, [&](unsigned M, int D) {
      SmallVector<const VSPASlots::Op *, 6> Ops;
      for (unsigned K : Rows[Row(T + D)])
        Ops.push_back(G[K].Op);
      Ops.push_back(G[M].Op);
      Ok = Ok && VSPASlots::legalBundle(Ops) && VSPASlots::issBundleOk(Ops);
    });
    return Ok;
  };
  for (int Budget = 12 * Units.size() + 50; Budget > 0; --Budget) {
    auto It = find_if(Units, [&](unsigned U) { return At[U] == None; });
    if (It == Units.end()) {
      Time.assign(N, 0);
      for (unsigned U : Units)
        ForOps(U, [&](unsigned M, int D) { Time[M] = At[U] + D; });
      return true;
    }
    unsigned U = *It;
    int Early = 0;
    for (unsigned K : InE[U])
      if (At[Es[K].From] != None)
        Early = std::max(Early, At[Es[K].From] + Es[K].D);
    int T = None;
    for (int C = Early; C < Early + II && T == None; ++C)
      if (Fits(U, C))
        T = C;
    if (T == None) {
      T = Last[U] == None ? Early : std::max(Early, Last[U] + 1);
      while (!InPass(U, T))
        if (++T > Early + (Last[U] == None ? 0 : Last[U]) + 4 * II)
          return false;
      ForOps(U, [&](unsigned, int D) {
        SmallVector<unsigned, 6> Old = Rows[Row(T + D)];
        for (unsigned K : Old)
          if (At[Head(K)] != None)
            Unplace(Head(K));
      });
    }
    At[U] = Last[U] = T;
    ForOps(U, [&](unsigned M, int D) { Rows[Row(T + D)].push_back(M); });
    for (unsigned K : OutE[U])
      if (At[Es[K].To] != None && At[Es[K].To] < T + Es[K].D)
        Unplace(Es[K].To);
  }
  return false;
}

// Software pipelining of a hardware loop post-RA, any number of stages. The
// modulo schedule gives each operation a stage (its cycle / II). The code
// is emitted as a reordering only: a pass of the kernel runs the stages
// from the last (the oldest iteration) to the first, each in program order,
//   prolog: passes 0 .. S-2, stages 0 .. pass         (after set.loop)
//   kernel: all stages, count - S + 1 times
//   epilog: passes 1 .. S-1, stages S-1 .. pass       (after the loop)
// so an operation of iteration i comes before all of iteration i+1 it
// shares a pass with, and with stage(X) <= stage(Y) + d for every
// dependence of Y, d iterations later, on X (checked), each operation keeps
// its order relative to all it depends on. Registers stay as they are: a
// value that would have to live across its next definition breaks that
// order (its reads come before the next write), so such a schedule is never
// found and II grows. The region scheduler then places the kernel at the
// schedule's cycles (Hint) and still checks every distance itself, so a
// wrong schedule would cost nops, not correctness.
//
// An unknown count below S takes a copy of the original loop.
bool VSPAHazards::pipelineLoop(MachineBasicBlock &Body) {
  MachineFunction &MF = *Body.getParent();
  MachineBasicBlock::iterator End = Body.getFirstTerminator();
  LoopShape Shape;
  if (!loopShape(Body, Shape))
    return false;
  auto &L = Shape.L;
  MachineBasicBlock *&P = Shape.P, *&Out = Shape.Out;
  MachineInstr *&OutJmp = Shape.OutJmp, *&SL = Shape.SL;
  Register &Cnt = Shape.Cnt;
  std::optional<int64_t> &Known = Shape.Known;
  splitPointers(Body, Shape);
  const unsigned N = L.size();
  // the tests in front of the loop write the flags in front of the set.loop
  auto FlagsLive = [&] {
    for (ArrayRef<MachineInstr *> Ops : {ArrayRef(Shape.After), ArrayRef(L)})
      for (MachineInstr *MI : Ops) {
        if (MI->readsRegister(VSPA::CC, nullptr))
          return true;
        if (MI->definesRegister(VSPA::CC, nullptr))
          return false;
      }
    return Out->isLiveIn(VSPA::CC);
  };
  const bool MayTest = !FlagsLive() && !MF.getFunction().hasOptSize();
  if (!Known && !MayTest)
    return false;

  // Memory: whether X of iteration i and Y of iteration i + K never touch
  // the same word. For different pointers with the same stride that is a
  // question to the values before the loop (Ask), which a test there can
  // answer.
  std::vector<Access> Acc;
  DenseMap<unsigned, int64_t> Stride;
  DenseMap<const MachineInstr *, std::pair<unsigned, int64_t>> Copies;
  loopAddresses(Shape, Acc, Stride, Copies);
  auto SameStride = [&](unsigned X, unsigned Y) {
    auto A = Stride.find(Acc[X].Base), B = Stride.find(Acc[Y].Base);
    return Acc[X].Base && Acc[Y].Base && A != Stride.end() &&
           B != Stride.end() && A->second == B->second;
  };
  auto Apart = [&](unsigned X, unsigned Y, int K) {
    if (!SameStride(X, Y) || Acc[X].Base != Acc[Y].Base)
      return false;
    auto [Lo, Hi] = overlap(Acc[X].Size, Acc[Y].Size);
    int64_t D = Acc[Y].Off - Acc[X].Off + K * Stride[Acc[X].Base];
    return D <= Lo || D >= Hi;
  };
  constexpr int MaxStages = 8;
  auto ApartLater = [&](unsigned X, unsigned Y) {
    for (int K = 1; K < MaxStages; ++K)
      if (!Apart(X, Y, K))
        return false;
    return true;
  };
  // two scratch registers for the test, free from the set.loop on
  Register Tmp[2];
  if (MayTest) {
    const MachineRegisterInfo &MRI = MF.getRegInfo();
    LivePhysRegs Live(*MF.getSubtarget().getRegisterInfo());
    Live.addLiveOuts(*P);
    for (MachineInstr &MI : llvm::reverse(*P)) {
      if (!MI.isDebugInstr())
        Live.stepBackward(MI);
      if (&MI == SL)
        break;
    }
    unsigned Got = 0;
    for (unsigned R : VSPA::GPRRegClass) {
      bool Saved = false;
      for (const MCPhysReg *E = MRI.getCalleeSavedRegs(); *E; ++E)
        Saved |= *E == R;
      if (Got < 2 && !MRI.isReserved(R) && !Live.contains(R) && R != Cnt &&
          (!Saved || MRI.isPhysRegUsed(R)))
        Tmp[Got++] = R;
    }
    if (Got < 2)
      Tmp[0] = Register();
  }
  // the registers' values before set.loop are those at the loop's start
  auto BaseKept = [&](unsigned R) {
    return none_of(Shape.After, [&](const MachineInstr *MI) {
      return MI->modifiesRegister(R, nullptr);
    });
  };
  auto Ask = [&](unsigned X, unsigned Y) {
    return Tmp[0] && Acc[X].Store && !Acc[Y].Store && SameStride(X, Y) &&
           Acc[X].Base != Acc[Y].Base && BaseKept(Acc[X].Base) &&
           BaseKept(Acc[Y].Base);
  };
  bool Asking = false;
  auto Free = [&](unsigned I, unsigned J) {
    if (I >= N)
      return false;
    if (J < N)
      return Apart(I, J, 0);
    return ApartLater(I, J - N) || (Asking && Ask(I, J - N));
  };
  std::vector<Node> G;
  std::vector<Rel> Relaxed;
  buildGraph(L, 2, G, Relaxed, Free);
  if (any_of(G, [](const Node &X) { return !X.Op || X.Lines > 1; }))
    return false;

  const int Base = estimate(Body, L);
  const bool Force = ModuloGain <= 0;
  // The cost of II bundles a pass in S stages for a typical count; the
  // epilog and the prolog together run S - 1 iterations' worth twice.
  const int Trips = Known ? int(std::min<int64_t>(*Known, 1000)) : 16;
  auto Cost = [&](int II, int S, int Tests) {
    return (Trips + S - 1) * II + (Known ? 0 : 5) + 8 * Tests;
  };
  // Tests before the loop: with the store at S + Off, the load at L + Off,
  // the loop as it was if Lo < L - S < Hi
  struct Test {
    unsigned S, L;
    int64_t Lo, Hi;
  };
  SmallVector<Test, 4> BestTests;
  auto SavedFree = KernelFree; // of other loops
  DenseSet<std::pair<const MachineInstr *, const MachineInstr *>> BestFree;
  int Best = Trips * Base - (Force ? -1000000 : Trips * (ModuloGain - 1));
  SmallVector<int, 64> BestTime;
  int BestII = 0, BestS = 0;
  auto Order = [&](ArrayRef<int> Time, int II, int S) {
    SmallVector<MachineInstr *, 32> K;
    for (int St = S; St-- > 0;)
      for (unsigned I = 0; I < N; ++I)
        if (Time[I] / II == St)
          K.push_back(L[I]);
    return K;
  };
  for (int Mode = 0; Mode < 2; ++Mode) {
    if (Mode) {
      bool Any = false;
      for (unsigned X = 0; X < N; ++X)
        for (unsigned Y = 0; Y < N; ++Y)
          Any |= Ask(X, Y);
      if (!Any)
        break;
      Asking = true;
      Relaxed.clear();
      buildGraph(L, 2, G, Relaxed, Free);
    }
    for (int II = 2, Found = 0; II < (Force ? Base + 3 : Base) && Found < 3;
         ++II) {
      SmallVector<int, 64> Time;
      if (!moduloTimes(G, Relaxed, N, II, Time))
        continue;
      LLVM_DEBUG(dbgs() << "vspa-modulo: II " << II << ": placed\n");
      // where the kernel's first bundle is: the fewest stages
      int Min = *llvm::min_element(Time), Shift = -1, S = INT_MAX;
      int Max = *llvm::max_element(Time);
      for (int K = 0; K < II; ++K) {
        auto Stage = [&](unsigned I) { return (Time[I % N] - Min + K) / II; };
        auto InOrder = [&](unsigned From, unsigned To) {
          return From >= N || Stage(From) <= Stage(To) + (To >= N ? 1 : 0);
        };
        bool Ok = true;
        for (unsigned J = 0; Ok && J < 2 * N; ++J) {
          for (auto [From, D] : G[J].Preds)
            Ok &= InOrder(From, J);
          if (G[J].Head >= 0)
            Ok &= Stage(J) == Stage(G[J].Head);
        }
        for (const Rel &E : Relaxed)
          Ok &= InOrder(E.From, E.To);
        int St = (Max - Min + K) / II + 1;
        if (Ok && St < S) {
          S = St;
          Shift = K;
        }
      }
      if (Shift < 0 || S < 2 || S > MaxStages || (Known && *Known < S))
        continue;
      for (int &X : Time)
        X += Shift - Min;
      // the pairs the schedule runs in the other order, and the tests for them
      SmallVector<Test, 4> Tests;
      for (unsigned X = 0; Asking && X < N; ++X)
        for (unsigned Y = 0; Y < N; ++Y)
          if (Ask(X, Y))
            for (int K = 1; K < S && Time[Y] + K * II <= Time[X]; ++K) {
              auto [Lo, Hi] = overlap(Acc[X].Size, Acc[Y].Size);
              int64_t Off = Acc[Y].Off - Acc[X].Off + K * Stride[Acc[X].Base];
              auto T = find_if(Tests, [&](const Test &T) {
                return T.S == Acc[X].Base && T.L == Acc[Y].Base;
              });
              if (T == Tests.end()) {
                Tests.push_back({Acc[X].Base, Acc[Y].Base, Lo - Off, Hi - Off});
                continue;
              }
              T->Lo = std::min(T->Lo, Lo - Off);
              T->Hi = std::max(T->Hi, Hi - Off);
            }
      if (Tests.size() > 3 || Cost(II, S, Tests.size()) >= Best)
        continue;
      KernelFree.clear();
      for (unsigned X = 0; X < N; ++X)
        for (unsigned Y = 0; Y < N; ++Y) {
          int K = Time[X] / II - Time[Y] / II;
          if (K < 0 || (K == 0 && X >= Y) || (!Acc[X].Store && !Acc[Y].Store))
            continue;
          if (Apart(X, Y, K) ||
              (Asking && K > 0 && Ask(X, Y) && Time[Y] + K * II <= Time[X]))
            KernelFree.insert({L[X], L[Y]});
        }
      // what the region scheduler makes of it
      SmallVector<MachineInstr *, 32> K = Order(Time, II, S);
      KernelII[&Body] = II;
      for (unsigned I = 0; I < N; ++I)
        Hint[L[I]] = Time[I] % II;
      int E = estimate(Body, K);
      LLVM_DEBUG(dbgs() << "vspa-modulo: " << MF.getName() << " II " << II
                        << " stages " << S << ": " << E << "\n");
      ++Found;
      if (E != II)
        continue;
      Best = Cost(II, S, Tests.size());
      BestTime = Time;
      BestII = II;
      BestS = S;
      BestTests = Tests;
      BestFree = KernelFree;
    }
  }
  KernelII.erase(&Body);
  KernelFree = std::move(SavedFree);
  for (MachineInstr *MI : L)
    Hint.erase(MI);
  LLVM_DEBUG(dbgs() << "vspa-modulo: " << MF.getName() << " " << N
                    << " operations, base " << Base << ", II " << BestII
                    << ", stages " << BestS << ", tests " << BestTests.size()
                    << "\n");
  if (!BestII)
    return false;
  const int S = BestS;

  // the pieces, copied while the body is whole
  auto Stages = [&](int From, int To) { // stages From .. To, From >= To
    SmallVector<MachineInstr *, 32> K;
    for (int St = From; St >= To; --St)
      for (unsigned I = 0; I < N; ++I)
        if (BestTime[I] / BestII == St)
          K.push_back(L[I]);
    return K;
  };
  MachineBasicBlock *Epi = MF.CreateMachineBasicBlock(Body.getBasicBlock());
  MF.insert(std::next(Body.getIterator()), Epi);
  for (int Pass = 1; Pass < S; ++Pass)
    cloneAt(*Epi, Epi->end(), Stages(S - 1, Pass));
  SmallVector<MachineBasicBlock *, 6> Blocks = {Epi, &Body};
  DebugLoc DL = SL->getDebugLoc();
  MachineBasicBlock *Pro = P;
  if (!Known || !BestTests.empty()) {
    // P: jmp.lo count, S -> Plain; a block per test -> Plain.
    // Pro: set.loop, prolog.  Body, Epi.
    // Plain: set.loop.  PlainBody: the loop as it was.
    Pro = MF.CreateMachineBasicBlock(P->getBasicBlock());
    MF.insert(Body.getIterator(), Pro);
    MachineBasicBlock *Plain = MF.CreateMachineBasicBlock(P->getBasicBlock());
    MachineBasicBlock *PlainBody =
        MF.CreateMachineBasicBlock(Body.getBasicBlock());
    MF.insert(std::next(Epi->getIterator()), Plain);
    MF.insert(std::next(Plain->getIterator()), PlainBody);
    Plain->insert(Plain->end(), MF.CloneMachineInstr(SL));
    cloneAt(*Plain, Plain->end(), Shape.After);
    Plain->addSuccessor(PlainBody);
    cloneAt(*PlainBody, PlainBody->end(), L);
    for (MachineInstr &T : make_range(End, Body.end()))
      PlainBody->insert(PlainBody->end(), MF.CloneMachineInstr(&T));
    PlainBody->getFirstTerminator()->getOperand(0).setMBB(PlainBody);
    PlainBody->addSuccessor(PlainBody);
    PlainBody->addSuccessor(Out);
    Pro->splice(Pro->end(), P, SL->getIterator(), P->end());
    Pro->transferSuccessors(P);
    Blocks = {PlainBody, Plain, Epi, &Body, Pro};
    MachineBasicBlock *From = P;
    unsigned Left = (Known ? 0 : 1) + BestTests.size();
    auto Leave = [&](Register R, int64_t Imm) { // jmp.lo R, Imm -> Plain
      BuildMI(*From, From->end(), DL, TII->get(VSPA::BCCri))
          .addReg(R)
          .addImm(Imm)
          .addImm(VSPACC::LO)
          .addMBB(Plain);
      MachineBasicBlock *Next = Pro;
      if (--Left) {
        Next = MF.CreateMachineBasicBlock(P->getBasicBlock());
        MF.insert(Pro->getIterator(), Next);
        Blocks.push_back(Next);
      }
      From->addSuccessor(Next);
      From->addSuccessor(Plain);
      From = Next;
    };
    if (!Known)
      Leave(Cnt, S);
    for (const Test &T : BestTests) {
      BuildMI(*From, From->end(), DL, TII->get(VSPA::MVga), Tmp[0]).addReg(T.L);
      BuildMI(*From, From->end(), DL, TII->get(VSPA::MVga), Tmp[1]).addReg(T.S);
      BuildMI(*From, From->end(), DL, TII->get(VSPA::SUBrr), Tmp[0])
          .addReg(Tmp[0])
          .addReg(Tmp[1]);
      BuildMI(*From, From->end(), DL, TII->get(VSPA::ADDri), Tmp[0])
          .addReg(Tmp[0])
          .addImm(-T.Lo - 1);
      Leave(Tmp[0], T.Hi - T.Lo - 1);
    }
  }
  for (int Pass = 0; Pass < S - 1; ++Pass)
    cloneAt(*Pro, Pro->getFirstTerminator(), Stages(Pass, 0));
  BuildMI(*Pro, SL->getIterator(), DL, TII->get(VSPA::ADDri), Cnt)
      .addReg(Cnt)
      .addImm(1 - S);
  BuildMI(*Pro, std::next(SL->getIterator()), DL, TII->get(VSPA::ADDri), Cnt)
      .addReg(Cnt)
      .addImm(S - 1);
  Body.replaceSuccessor(Out, Epi);
  Epi->addSuccessor(Out);
  if (OutJmp)
    OutJmp->eraseFromParent();
  if (std::next(Epi->getIterator()) != Out->getIterator())
    BuildMI(*Epi, Epi->end(), DebugLoc(), TII->get(VSPA::JMP)).addMBB(Out);
  for (MachineInstr *MI : Stages(S - 1, 0))
    Body.splice(End, &Body, MI->getIterator());
  KernelII[&Body] = BestII;
  for (unsigned I = 0; I < N; ++I)
    Hint[L[I]] = BestTime[I] % BestII;
  KernelFree.insert(BestFree.begin(), BestFree.end());
  fullyRecomputeLiveIns(Blocks);
  return true;
}

// A scalar load between a vector load and its commit would put its own line
// into the data register the commit reads (ISS: ld.<mode> Rn then writes the
// scalar's half-words). Program order may have one there (the C code, or a
// reload); it goes in front of the vector load or behind the commit. The
// scheduler keeps the order from there (AK_ScalarLd).
static void separateScalarLoads(MachineFunction &MF) {
  auto IsCommit = [](const MachineInstr &MI) {
    return MI.readsRegister(VSPA::AULD, nullptr) &&
           !MI.modifiesRegister(VSPA::AULD, nullptr);
  };
  auto Conflict = [](const MachineInstr &S, const MachineInstr &X) {
    if (X.isCall() || X.isInlineAsm() || X.mayStore() ||
        (S.mayStore() && X.mayLoad()))
      return true;
    for (const MachineOperand &A : S.operands())
      if (A.isReg() && A.getReg().isPhysical())
        for (const MachineOperand &B : X.operands())
          if (B.isReg() && B.getReg() == A.getReg() &&
              (A.isDef() || B.isDef()))
            return true;
    return false;
  };
  auto Refuse = [&](const MachineInstr &At) {
    MF.getFunction().getContext().diagnose(DiagnosticInfoUnsupported(
        MF.getFunction(),
        "a scalar load or a store between a vector load and its commit "
        "(it changes what the commit takes); move it in front of the vector "
        "load",
        At.getDebugLoc()));
  };
  for (MachineBasicBlock &MBB : MF) {
    MachineInstr *V = nullptr; // the last vector load of the block
    SmallVector<MachineInstr *, 4> Between;
    for (MachineInstr &MI : make_early_inc_range(MBB)) {
      if (MI.isMetaInstruction())
        continue;
      if (MI.modifiesRegister(VSPA::AULD, nullptr)) {
        V = &MI;
        Between.clear();
        continue;
      }
      if (auKindOf(MI) == AK_ScalarLd || auKindOf(MI) == AK_Store) {
        Between.push_back(&MI);
        continue;
      }
      if (!IsCommit(MI))
        continue;
      // Behind this commit it may still be in front of the next one, so it
      // stays in the list.
      SmallVector<MachineInstr *, 4> Behind;
      auto Pos = std::next(MI.getIterator());
      for (MachineInstr *S : Between) {
        if (auKindOf(*S) == AK_Store && !isShiftLd(MI)) { // harmless to this one
          Behind.push_back(S);
          continue;
        }
        bool Up = V, Down = true;
        if (V)
          for (auto I = V->getIterator(); &*I != S; ++I)
            Up &= !Conflict(*S, *I);
        for (auto I = std::next(S->getIterator()); &*I != &MI; ++I)
          Down &= !Conflict(*S, *I);
        Down &= !Conflict(*S, MI);
        if (Up) {
          MBB.splice(V->getIterator(), &MBB, S->getIterator());
        } else if (Down) {
          MBB.splice(Pos, &MBB, S->getIterator());
          Behind.push_back(S);
        } else if (V) {
          Refuse(*S);
        } else {
          Behind.push_back(S); // the walk over the blocks below decides
        }
      }
      Between = std::move(Behind);
    }
  }
  // A commit whose vector load is in another block: may a scalar load have
  // come after the vector load on some path?
  enum : uint8_t { Loaded = 1, Lost = 2, LostShift = 4 };
  DenseMap<const MachineBasicBlock *, uint8_t> Out;
  auto Walk = [&](MachineBasicBlock &MBB, bool Report) {
    uint8_t St = 0;
    for (MachineBasicBlock *P : MBB.predecessors())
      St |= Out.lookup(P);
    for (MachineInstr &MI : MBB) {
      if (MI.isMetaInstruction())
        continue;
      if (MI.isCall() || MI.isInlineAsm())
        St = 0;
      else if (MI.modifiesRegister(VSPA::AULD, nullptr))
        St = Loaded;
      else if (auKindOf(MI) == AK_ScalarLd)
        St = St ? Lost : 0;
      else if (auKindOf(MI) == AK_Store)
        St = St ? St | LostShift : 0;
      else if (Report && IsCommit(MI) &&
               (St & (isShiftLd(MI) ? Lost | LostShift : Lost))) {
        Refuse(MI);
        St = 0;
      }
    }
    return St;
  };
  for (bool Changed = true; Changed;) {
    Changed = false;
    for (MachineBasicBlock &MBB : MF) {
      uint8_t St = Walk(MBB, false);
      Changed |= St != Out.lookup(&MBB);
      Out[&MBB] = St;
    }
  }
  for (MachineBasicBlock &MBB : MF)
    Walk(MBB, true);
}

// VLDU as its four operations at distances 0, 1, 3, 4 (the asm printer's
// sequence without its nop), so that the scheduler can put other work
// beside and between them.
void VSPAHazards::splitRigid(MachineFunction &MF) {
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : make_early_inc_range(MBB)) {
      if (MI.getOpcode() != VSPA::VLDU)
        continue;
      Register W = MI.getOperand(0).getReg(), P = MI.getOperand(1).getReg();
      int64_t R = MI.getOperand(2).getImm();
      DebugLoc DL = MI.getDebugLoc();
      MachineInstr *L0 =
          BuildMI(MBB, MI, DL, TII->get(VSPA::VG_A_ld_laddr_p_ag_p_num), W)
              .addReg(P)
              .addImm(1);
      MachineInstr *L1 =
          BuildMI(MBB, MI, DL, TII->get(VSPA::VG_A_ld_p_ag_p_num), W)
              .addReg(W)
              .addImm(0);
      MachineInstr *L3 =
          BuildMI(MBB, MI, DL, TII->get(VSPA::VG_V_ld_h2l_R)).addImm(R);
      MachineInstr *L4 =
          BuildMI(MBB, MI, DL, TII->get(VSPA::VG_V_ld_l2h_R)).addImm(R);
      Rigid[L0] = {L0, 0};
      Rigid[L1] = {L0, 1};
      Rigid[L3] = {L0, 3};
      Rigid[L4] = {L0, 4};
      MI.eraseFromParent();
    }
}

bool VSPAHazards::runOnMachineFunction(MachineFunction &MF) {
  TII = MF.getSubtarget<VSPASubtarget>().getInstrInfo();
  NumRegs = MF.getSubtarget().getRegisterInfo()->getNumRegs();
  UsesShiftLd = any_of(MF, [](const MachineBasicBlock &MBB) {
    return any_of(MBB, [](const MachineInstr &MI) { return isShiftLd(MI); });
  });
  separateScalarLoads(MF);
  UsesNco = false;
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB) {
      AUKind K = auKindOf(MI);
      UsesNco |= K == AK_Nco || K == AK_NcoSet || K == AK_NcoPhase ||
                 K == AK_NcoRead || MI.isInlineAsm() || MI.isCall();
    }
  Slots.clear();
  InSlot.clear();
  LoopHeaders.clear();
  OpCache.clear();
  Joined.clear();
  Printer.reset();
  if (Fill && PackBundles) {
    const TargetMachine &TM = MF.getTarget();
    Printer = std::make_unique<VSPAInstPrinter>(
        TM.getMCAsmInfo(), *TM.getMCInstrInfo(), TM.getMCRegisterInfo());
  }
  Rigid.clear();
  if (Printer && Schedule && !PadNops)
    splitRigid(MF);
  insertVraClears(MF, TII);
  computeVraRows(MF, TII);
  orderLoops(MF);
  KernelII.clear();
  KernelFree.clear();
  KernelIn.clear();
  KernelRegs.clear();
  Hint.clear();
  LoopPad.clear();
  if (Printer && Schedule && Modulo && !PadNops) {
    SmallVector<MachineBasicBlock *, 4> Bodies;
    for (MachineBasicBlock &MBB : MF)
      if (MBB.getFirstTerminator() != MBB.end() &&
          MBB.getFirstTerminator()->getOpcode() == VSPA::LOOPEND)
        Bodies.push_back(&MBB);
    bool Any = false;
    for (MachineBasicBlock *B : Bodies)
      Any |= pipelineLoop(*B);
    if (Any) {
      OpCache.clear();
      computeVraRows(MF, TII);
    }
  }
  for (MachineBasicBlock &MBB : MF)
    for (MachineInstr &MI : MBB)
      if (MI.getOpcode() == VSPA::LOOPEND)
        LoopHeaders.insert(MI.getOperand(0).getMBB());

  if (Fill)
    for (MachineBasicBlock &MBB : MF)
      fillSlots(MBB);

  // What is in flight at each block's start, as a fixed point: the walk is
  // monotone in its entry state and bounded by the longest latency.
  DenseMap<MachineBasicBlock *, State> Entry;
  for (MachineBasicBlock &MBB : MF)
    Entry[&MBB].assign(NumRegs, Ready);
  for (bool Changed = true; Changed;) {
    Changed = false;
    DenseMap<MachineBasicBlock *, State> Out;
    for (MachineBasicBlock &MBB : MF)
      walk(MBB, Entry[&MBB], false, &Out);
    for (auto &[B, S] : Out) {
      State &D = Entry[B];
      for (unsigned R = 0; R < NumRegs; ++R)
        if (S[R] > D[R]) {
          D[R] = S[R];
          Changed = true;
        }
    }
  }
  // how far what the block before a kernel leaves in flight would push the
  // kernel's operations behind their cycles
  for (auto &[Body, II] : KernelII) {
    const State &In = KernelIn[Body];
    int Pad = 0;
    for (MachineInstr &MI : *Body) {
      auto H = Hint.find(&MI);
      if (H == Hint.end() || In.empty())
        continue;
      SmallVector<unsigned, 8> Uses;
      SmallVector<std::pair<unsigned, int>, 8> Defs;
      regs(MI, false, false, Uses);
      defsOf(MI, Defs);
      int E = 0;
      for (unsigned R : Uses)
        E = std::max(E, In[R] + VSPAII::earlyRead(MI.getDesc().TSFlags));
      for (auto [R, L] : Defs) {
        E = std::max(E, In[R] - earliestLat(auKindOf(MI), R, L) + 1);
        if (VSPA::GPRRegClass.contains(R) || VSPA::ARRegClass.contains(R))
          E = std::max(E, In[R] - 1);
      }
      Pad = std::max(Pad, E - H->second);
    }
    LoopPad[Body] = Pad;
  }
  for (MachineBasicBlock &MBB : MF)
    walk(MBB, Entry[&MBB], true, nullptr);
  for (MachineInstr *MI : Joined)
    MI->bundleWithPred();
  finishLoops(MF);
  return true;
}

// A set.loop must come before its loop_begin in the code, not only on every
// path (vspa-check T9-loop-no-setloop, ISA 03g §4.17.5 #3). Block placement
// may put the block holding the set.loop after the loop (a rotated outer
// loop): move it right before the loop, keeping every fall-through edge.
static void jumpTo(const TargetInstrInfo *TII, MachineBasicBlock &From,
                   MachineBasicBlock *To) {
  MachineBasicBlock::iterator Last = From.getLastNonDebugInstr();
  if (Last != From.end() && Last->isBarrier())
    return;
  BuildMI(&From, DebugLoc(), TII->get(VSPA::JMP)).addMBB(To);
}

// The set.loop of the hardware loop `Body`: the last one in the block that
// enters the loop (its only other predecessor), or further up a chain of
// single predecessors.
static MachineInstr *setLoopFor(MachineBasicBlock *Body) {
  MachineBasicBlock *P = nullptr;
  for (MachineBasicBlock *Q : Body->predecessors())
    if (Q != Body) {
      if (P)
        return nullptr;
      P = Q;
    }
  for (unsigned Depth = 0; P && Depth < 4; ++Depth) {
    for (MachineInstr &MI : llvm::reverse(*P))
      if (MI.getOpcode() == VSPA::SETLOOP)
        return &MI;
    P = P->pred_size() == 1 ? *P->pred_begin() : nullptr;
  }
  return nullptr;
}

void VSPAHazards::orderLoops(MachineFunction &MF) {
  SmallVector<std::pair<MachineBasicBlock *, MachineBasicBlock *>, 4> Moves;
  DenseMap<const MachineBasicBlock *, unsigned> Pos;
  unsigned K = 0;
  for (MachineBasicBlock &MBB : MF)
    Pos[&MBB] = K++;
  for (MachineBasicBlock &Body : MF) {
    if (Body.empty() || Body.getFirstTerminator() == Body.end() ||
        Body.getFirstTerminator()->getOpcode() != VSPA::LOOPEND)
      continue;
    MachineInstr *SL = setLoopFor(&Body);
    if (!SL)
      report_fatal_error("VSPA: hardware loop without its set.loop");
    MachineBasicBlock *P = SL->getParent();
    if (Pos[P] > Pos[&Body])
      Moves.push_back({P, &Body});
  }
  for (auto [P, Body] : Moves) {
    // Who fell into P now jumps; where P fell through, P now jumps.
    if (P != &MF.front()) {
      MachineBasicBlock *Prev = &*std::prev(P->getIterator());
      if (Prev->isSuccessor(P))
        jumpTo(TII, *Prev, P);
    }
    MachineFunction::iterator Next = std::next(P->getIterator());
    if (Next != MF.end() && P->isSuccessor(&*Next))
      jumpTo(TII, *P, &*Next);
    if (Body != &MF.front()) {
      MachineBasicBlock *Before = &*std::prev(Body->getIterator());
      if (Before->isSuccessor(Body))
        jumpTo(TII, *Before, Body);
    }
    P->moveBefore(Body);
    // P's jump to the loop is a fall-through now.
    MachineBasicBlock::iterator Last = P->getLastNonDebugInstr();
    if (Last != P->end() && Last->getOpcode() == VSPA::JMP &&
        Last->getOperand(0).getMBB() == Body)
      Last->eraseFromParent();
  }
  if (Moves.empty())
    return;
  // Tidy the jumps the moves left: `jmp next` goes, and
  // `jmp.<c> next; jmp X` becomes `jmp.<!c> X`.
  for (MachineBasicBlock &MBB : MF) {
    MachineFunction::iterator Next = std::next(MBB.getIterator());
    if (Next == MF.end())
      continue;
    MachineBasicBlock::iterator Last = MBB.getLastNonDebugInstr();
    if (Last == MBB.end() || Last->getOpcode() != VSPA::JMP)
      continue;
    if (Last->getOperand(0).getMBB() == &*Next) {
      Last->eraseFromParent();
      continue;
    }
    if (Last == MBB.begin())
      continue;
    MachineInstr &Br = *std::prev(Last);
    unsigned Opc = Br.getOpcode();
    if ((Opc != VSPA::BCCri && Opc != VSPA::BCCrr && Opc != VSPA::BCCbt) ||
        Br.getOperand(3).getMBB() != &*Next)
      continue;
    VSPACC::CondCode Inv =
        VSPACC::invert(static_cast<VSPACC::CondCode>(Br.getOperand(2).getImm()));
    if (Inv == VSPACC::INVALID)
      continue;
    Br.getOperand(2).setImm(Inv);
    Br.getOperand(3).setMBB(Last->getOperand(0).getMBB());
    Last->eraseFromParent();
  }
}

// Hardware loops, now that every bundle is in place: mark the first and last
// bundle and write the size (in bundles) into the loop's set.loop.
void VSPAHazards::finishLoops(MachineFunction &MF) {
  for (MachineBasicBlock &MBB : MF) {
    MachineInstr *End = nullptr;
    for (MachineInstr &MI : MBB)
      if (MI.getOpcode() == VSPA::LOOPEND)
        End = &MI;
    if (!End)
      continue;
    assert(End->getOperand(0).getMBB() == &MBB && "a loop is one block");
    MachineInstr *FirstMI = nullptr, *LastMI = nullptr;
    int Size = 0;
    for (MachineInstr &MI : MBB) {
      if (&MI == End)
        break;
      if (isSkipped(MI) || (MI.isInlineAsm() && asmBundles(MI) == 0))
        continue;
      FirstMI = FirstMI ? FirstMI : &MI;
      LastMI = &MI;
      Size += MI.isInlineAsm()
                  ? asmBundles(MI)
                  : std::max(1u, VSPAII::lines(MI.getDesc().TSFlags));
    }
    // At least two bundles.
    while (Size < 2) {
      LastMI = BuildMI(MBB, End->getIterator(), DebugLoc(), TII->get(VSPA::NOP));
      FirstMI = FirstMI ? FirstMI : LastMI;
      ++Size;
    }
    FirstMI->setAsmPrinterFlag(VSPAII::LoopBeginFlag);
    LastMI->setAsmPrinterFlag(VSPAII::LoopEndFlag);
    MachineInstr *SL = setLoopFor(&MBB);
    if (!SL)
      report_fatal_error("VSPA: hardware loop without its set.loop");
    SL->getOperand(1).setImm(Size);
  }
}

} // namespace

INITIALIZE_PASS(VSPAHazards, DEBUG_TYPE, PASS_NAME, false, false)

FunctionPass *llvm::createVSPAHazardsPass(bool FillDelaySlots) {
  return new VSPAHazards(FillDelaySlots);
}
