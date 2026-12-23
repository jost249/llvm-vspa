//===-- VSPALoopSched.cpp - Scheduling scalar inner loops -----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The machine scheduler (before register allocation) is LLVM's generic one.
// It keeps few registers alive, which costs bundles in loops whose loads take
// 4 bundles each: four table look-ups in a row wait for one another. After it
// has scheduled a loop of one block, this DAG also tries list schedules from
// the top, by the length of the path that hangs on each operation, and takes
// one if
//   - an iteration takes fewer bundles, counted over the loop's back edge for
//     one operation per bundle (scalar operations do not share one), and
//   - its registers fit without a spill.
// Loops with AU operations are left alone: several of them share a bundle,
// and the hazard pass schedules them itself.
// So are loops with copies: the software pipeliner has scheduled them, and
// whether register allocation can drop its copies depends on their places.
//
//===----------------------------------------------------------------------===//

#include "VSPAInstrInfo.h"
#include "VSPASubtarget.h"
#include "VSPATargetMachine.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/CodeGen/LiveIntervals.h"
#include "llvm/CodeGen/MachineScheduler.h"
#include "llvm/Support/CommandLine.h"

using namespace llvm;

#define DEBUG_TYPE "vspa-loop-sched"

static cl::opt<bool> LoopSched("vspa-loop-sched", cl::Hidden, cl::init(true),
                               cl::desc("reschedule scalar inner loops"));

namespace {

// g and a registers a loop may use: one less than there are of g, and what
// is left of a without the ones frame and call code may want.
constexpr int MaxG = 11, MaxA = 14;

class VSPASchedDAG : public ScheduleDAGMILive {
public:
  using ScheduleDAGMILive::ScheduleDAGMILive;
  void schedule() override;

private:
  using Order = SmallVector<SUnit *, 32>;
  struct Pressure {
    int G = 0, A = 0;
  };
  bool suitable() const;
  int length(ArrayRef<SUnit *> O) const;
  Pressure pressure(ArrayRef<SUnit *> O, const DenseSet<Register> &End) const;
  Order list(int Limit, const DenseSet<Register> &End) const;
  void apply(ArrayRef<SUnit *> O);

  static int latency(const MachineInstr &MI, const MachineOperand &Def) {
    // a second explicit def is the address of a post-modify access
    if (!Def.isImplicit() && Def.getOperandNo() != 0)
      return 1;
    return std::max(1u, VSPAII::lat(MI.getDesc().TSFlags));
  }
  using Ready = DenseMap<Register, int>;
  // the first bundle MI can stand in, at T or later
  static int earliest(const MachineInstr &MI, const Ready &R, int T) {
    int Early = VSPAII::earlyRead(MI.getDesc().TSFlags);
    for (const MachineOperand &MO : MI.operands())
      if (MO.isReg() && MO.getReg() && MO.readsReg())
        if (auto It = R.find(MO.getReg()); It != R.end())
          T = std::max(T, It->second + Early);
    return T;
  }
  // MI issues at T; returns the next free bundle
  static int issue(const MachineInstr &MI, Ready &R, int T) {
    T += std::max(1u, VSPAII::lines(MI.getDesc().TSFlags));
    for (const MachineOperand &MO : MI.operands())
      if (MO.isReg() && MO.isDef() && MO.getReg())
        R[MO.getReg()] = T - 1 + latency(MI, MO);
    return T;
  }
  int kind(Register R) const { // 1: g, 2: a, 0: neither
    if (!R.isVirtual())
      return 0;
    const TargetRegisterClass *RC = MRI.getRegClass(R);
    return VSPA::GPRRegClass.hasSubClassEq(RC)  ? 1
           : VSPA::ARRegClass.hasSubClassEq(RC) ? 2
                                                : 0;
  }
};

bool VSPASchedDAG::suitable() const {
  if (!BB->isSuccessor(BB) || SUnits.size() < 4 || SUnits.size() > 100)
    return false;
  // the region is the whole body
  for (const MachineInstr &MI : make_range(BB->begin(), RegionBegin))
    if (!MI.isMetaInstruction())
      return false;
  for (const MachineInstr &MI : make_range(RegionEnd, BB->end()))
    if (!MI.isMetaInstruction() && !MI.isTerminator())
      return false;
  for (const SUnit &SU : SUnits) {
    const MachineInstr &MI = *SU.getInstr();
    if (MI.isCopy() || MI.isInlineAsm() || MI.isCall() ||
        MI.hasUnmodeledSideEffects() ||
        TII->getName(MI.getOpcode()).starts_with("VG_"))
      return false;
  }
  return true;
}

// Bundles per iteration once the loop runs.
int VSPASchedDAG::length(ArrayRef<SUnit *> O) const {
  Ready R;
  int T = 0, Last = 0;
  for (int Pass = 0; Pass < 4; ++Pass) {
    Last = T;
    for (const SUnit *SU : O)
      T = issue(*SU->getInstr(), R, earliest(*SU->getInstr(), R, T));
  }
  return T - Last;
}

VSPASchedDAG::Pressure
VSPASchedDAG::pressure(ArrayRef<SUnit *> O,
                       const DenseSet<Register> &End) const {
  DenseSet<Register> Live = End;
  Pressure Cur, Max;
  auto Count = [&](Register R, int D) {
    int K = kind(R);
    Cur.G += K == 1 ? D : 0;
    Cur.A += K == 2 ? D : 0;
  };
  for (Register R : Live)
    Count(R, 1);
  auto Note = [&] {
    Max.G = std::max(Max.G, Cur.G);
    Max.A = std::max(Max.A, Cur.A);
  };
  Note();
  for (const SUnit *SU : reverse(O)) {
    const MachineInstr &MI = *SU->getInstr();
    for (const MachineOperand &MO : MI.all_defs())
      if (kind(MO.getReg()) && Live.insert(MO.getReg()).second)
        Count(MO.getReg(), 1);
    Note();
    for (const MachineOperand &MO : MI.all_defs())
      if (Live.erase(MO.getReg()))
        Count(MO.getReg(), -1);
    for (const MachineOperand &MO : MI.all_uses())
      if (kind(MO.getReg()) && MO.readsReg() &&
          Live.insert(MO.getReg()).second)
        Count(MO.getReg(), 1);
    Note();
  }
  return Max;
}

// A list schedule from the top. With Limit g registers alive or more, an
// operation that frees one goes first.
VSPASchedDAG::Order VSPASchedDAG::list(int Limit,
                                       const DenseSet<Register> &End) const {
  unsigned N = SUnits.size();
  SmallVector<unsigned, 32> Left(N, 0);
  DenseMap<Register, int> Uses; // operations still to come that read it
  DenseSet<Register> Live;
  for (const SUnit &SU : SUnits) {
    for (const SDep &D : SU.Preds)
      if (!D.isWeak() && !D.getSUnit()->isBoundaryNode())
        ++Left[SU.NodeNum];
    DenseSet<Register> Seen;
    for (const MachineOperand &MO : SU.getInstr()->all_uses())
      if (kind(MO.getReg()) == 1 && Seen.insert(MO.getReg()).second)
        ++Uses[MO.getReg()];
  }
  for (const LiveInterval *LI : [&] {
         SmallVector<const LiveInterval *, 16> V;
         for (auto &[R, C] : Uses)
           if (LIS->isLiveInToMBB(LIS->getInterval(R), BB))
             V.push_back(&LIS->getInterval(R));
         return V;
       }())
    Live.insert(LI->reg());
  for (Register R : End)
    if (kind(R) == 1 && LIS->isLiveInToMBB(LIS->getInterval(R), BB))
      Live.insert(R);
  // g registers alive after SU, less those before
  auto Delta = [&](const SUnit &SU) {
    int D = 0;
    DenseSet<Register> Seen;
    for (const MachineOperand &MO : SU.getInstr()->all_uses())
      if (kind(MO.getReg()) == 1 && Seen.insert(MO.getReg()).second)
        D -= Uses.lookup(MO.getReg()) == 1 && !End.contains(MO.getReg());
    for (const MachineOperand &MO : SU.getInstr()->all_defs())
      if (kind(MO.getReg()) == 1)
        D += !Live.contains(MO.getReg());
    return D;
  };
  Order O;
  Ready R;
  int T = 0;
  SmallVector<const SUnit *, 16> Avail;
  for (const SUnit &SU : SUnits)
    if (!Left[SU.NodeNum])
      Avail.push_back(&SU);
  while (!Avail.empty()) {
    bool Full = (int)Live.size() >= Limit;
    auto Key = [&](const SUnit *SU) {
      int E = earliest(*SU->getInstr(), R, T);
      int Free = Full ? std::max(Delta(*SU), -1) : 0;
      return std::make_tuple(Free, E, -(int)SU->getHeight(), SU->NodeNum);
    };
    auto Best = std::min_element(
        Avail.begin(), Avail.end(),
        [&](const SUnit *A, const SUnit *B) { return Key(A) < Key(B); });
    const SUnit *SU = *Best;
    Avail.erase(Best);
    const MachineInstr &MI = *SU->getInstr();
    T = issue(MI, R, earliest(MI, R, T));
    DenseSet<Register> Seen;
    for (const MachineOperand &MO : MI.all_uses())
      if (kind(MO.getReg()) == 1 && Seen.insert(MO.getReg()).second &&
          --Uses[MO.getReg()] == 0 && !End.contains(MO.getReg()))
        Live.erase(MO.getReg());
    for (const MachineOperand &MO : MI.all_defs())
      if (kind(MO.getReg()) == 1)
        Live.insert(MO.getReg());
    O.push_back(const_cast<SUnit *>(SU));
    for (const SDep &D : SU->Succs)
      if (!D.isWeak() && !D.getSUnit()->isBoundaryNode() &&
          --Left[D.getSUnit()->NodeNum] == 0)
        Avail.push_back(D.getSUnit());
  }
  return O;
}

void VSPASchedDAG::apply(ArrayRef<SUnit *> O) {
  MachineBasicBlock::iterator At = RegionBegin;
  auto Skip = [&] {
    while (At != RegionEnd && At->isDebugOrPseudoInstr())
      ++At;
  };
  for (SUnit *SU : O) {
    MachineInstr *MI = SU->getInstr();
    Skip();
    if (At != RegionEnd && &*At == MI)
      ++At;
    else
      moveInstruction(MI, At);
  }
}

void VSPASchedDAG::schedule() {
  ScheduleDAGMILive::schedule();
  if (!LoopSched || !suitable())
    return;
  Order Now;
  for (MachineInstr &MI : make_range(RegionBegin, RegionEnd))
    if (SUnit *SU = getSUnit(&MI))
      Now.push_back(SU);
  if (Now.size() != SUnits.size())
    return;
  // what is alive behind the region
  DenseSet<Register> End;
  for (unsigned I = 0, E = MRI.getNumVirtRegs(); I != E; ++I) {
    Register R = Register::index2VirtReg(I);
    if (kind(R) && LIS->hasInterval(R) &&
        LIS->isLiveOutOfMBB(LIS->getInterval(R), BB))
      End.insert(R);
  }
  for (const MachineInstr &MI : make_range(RegionEnd, BB->end()))
    for (const MachineOperand &MO : MI.operands())
      if (MO.isReg() && MO.isUse() && kind(MO.getReg()))
        End.insert(MO.getReg());

  int Len = length(Now);
  Pressure P0 = pressure(Now, End);
  LLVM_DEBUG(dbgs() << "vspa-loop-sched: " << printMBBReference(*BB) << " "
                    << Len << " bundles, g " << P0.G << ", a " << P0.A << "\n");
  Order Best;
  for (int Limit : {99, MaxG, MaxG - 1, MaxG - 2, MaxG - 3}) {
    Order O = list(Limit, End);
    if (O.size() != SUnits.size())
      return;
    int L = length(O);
    Pressure P = pressure(O, End);
    LLVM_DEBUG(dbgs() << "  limit " << Limit << ": " << L << " bundles, g "
                      << P.G << ", a " << P.A << "\n");
    if (L < Len && P.G <= std::max(P0.G, MaxG) &&
        P.A <= std::max(P0.A, MaxA)) {
      Len = L;
      Best = std::move(O);
    }
  }
  if (!Best.empty())
    apply(Best);
}

} // namespace

ScheduleDAGInstrs *
VSPATargetMachine::createMachineScheduler(MachineSchedContext *C) const {
  auto *DAG = new VSPASchedDAG(C, std::make_unique<GenericScheduler>(C));
  DAG->addMutation(createCopyConstrainDAGMutation(DAG->TII, DAG->TRI));
  return DAG;
}
