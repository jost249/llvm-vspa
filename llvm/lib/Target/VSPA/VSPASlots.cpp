//===-- VSPASlots.cpp - Bundle legality for the VSPA2 VCPU ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// See VSPASlots.h. The lexer and the form match follow vspa-tools'
// encoding/lex.py and encode.py (key = mnemonic | skeleton | signature; a
// form takes an operation when every field accepts its operand); the
// legality test follows Pack/Legal.lean.
//
//===----------------------------------------------------------------------===//

#include "VSPASlots.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/MathExtras.h"
#include <cctype>
#include <optional>

using namespace llvm;
using namespace llvm::VSPASlots;

namespace {

struct SlotTab {
  const char *Name;
  uint64_t Bits;
};
struct SlotField {
  uint8_t Kind; // 0 reg, 1 id, 2 num, 3 regset (Linear holes from
                // ComboHoles[Offset], each a distinct register of Tabs)
  uint8_t Hole;
  uint16_t First, Num; // into Tabs (reg, id) or Masks (num)
  uint8_t Linear, Log2, Step, Width;
  int64_t Min, Max, Offset;
  uint64_t Zero;
  uint64_t Mask; // reg: its field; members of a group share one
};
struct SlotCombo {
  uint16_t FirstHole, NumHoles, FirstCls, NumAllowed;
};
struct SlotRec {
  const char *Key;
  char Fam;
  uint64_t Fixed;
  uint16_t FirstField, NumFields;
  int16_t Combo;
  uint32_t TiedSub; // V: sub-fields of its non-one-hot fields
};

#include "VSPAGenSlots.inc"

// --- lexer (lex.py) ------------------------------------------------------

enum class LK { Num, Reg, Id, P, Sym };
struct Lexeme {
  LK K;
  std::string S; // register (canonical), id, punctuation, symbol name
  int64_t V = 0; // number; symbol offset
};

std::optional<std::string> regName(StringRef T) {
  std::string L = T.lower();
  auto Num = [](StringRef D, unsigned Max) -> bool {
    unsigned N;
    return !D.empty() && D.size() <= 2 && D.find_first_not_of("0123456789") ==
               StringRef::npos && !D.getAsInteger(10, N) && N <= Max &&
           !(D.size() == 2 && D[0] == '0');
  };
  StringRef R(L);
  if (R == "sp")
    return std::string("sp");
  if (R.starts_with("g") && Num(R.drop_front(1), 11))
    return L;
  if (R.starts_with("a") && Num(R.drop_front(1), 19))
    return L;
  if (R.starts_with("r") && R.size() == 2 && R[1] >= '0' && R[1] <= '7')
    return "R" + std::string(1, R[1]);
  if (R == "rs0" || R == "rs1" || R == "rs2")
    return "rS" + std::string(1, R[2]);
  if (R == "rv")
    return std::string("rV");
  if (R == "rst")
    return std::string("rSt");
  if (R.size() == 2 && R[0] == 's' && R[1] >= '0' && R[1] <= '2')
    return "S" + std::string(1, R[1]);
  return std::nullopt;
}

const char *regClass(StringRef R) {
  if (R == "sp" || R[0] == 'g' || R[0] == 'a')
    return "ag";
  if (R[0] == 'R')
    return "R";
  if (R[0] == 'r')
    return "r";
  return "S";
}

bool isKeyword(StringRef W) {
  static const StringSet<> KW = [] {
    StringSet<> S;
    for (const char *K : Keywords)
      S.insert(K);
    return S;
  }();
  return KW.contains(W.lower());
}

bool isIdStart(char C) {
  return std::isalpha((unsigned char)C) || C == '_' || C == '.' || C == '$';
}
bool isIdChar(char C) {
  return std::isalnum((unsigned char)C) || C == '_' || C == '.' || C == '$';
}

std::vector<Lexeme> rawLex(StringRef A) {
  std::vector<Lexeme> Out;
  size_t I = 0;
  while (I < A.size()) {
    char C = A[I];
    if (std::isspace((unsigned char)C)) {
      ++I;
      continue;
    }
    if (std::isdigit((unsigned char)C)) {
      size_t J = I;
      int64_t V = 0;
      if (C == '0' && J + 1 < A.size() && (A[J + 1] == 'x' || A[J + 1] == 'X') &&
          J + 2 < A.size() && std::isxdigit((unsigned char)A[J + 2])) {
        J += 2;
        size_t K = J;
        while (J < A.size() && std::isxdigit((unsigned char)A[J]))
          ++J;
        A.substr(K, J - K).getAsInteger(16, V);
      } else {
        while (J < A.size() && std::isdigit((unsigned char)A[J]))
          ++J;
        A.substr(I, J - I).getAsInteger(10, V);
      }
      while (J < A.size() && StringRef("uUlL").contains(A[J]))
        ++J;
      Out.push_back({LK::Num, "", V});
      I = J;
      continue;
    }
    if (isIdStart(C)) {
      size_t J = I + 1;
      while (J < A.size() && isIdChar(A[J]))
        ++J;
      StringRef T = A.substr(I, J - I);
      if (auto R = regName(T))
        Out.push_back({LK::Reg, *R, 0});
      else
        Out.push_back({LK::Id, T.str(), 0});
      I = J;
      continue;
    }
    static const char *Two[] = {"<<", ">>", "<=", ">=", "==", "!=", "&&", "||"};
    bool Done = false;
    for (const char *T : Two)
      if (A.substr(I).starts_with(T)) {
        Out.push_back({LK::P, T, 0});
        I += 2;
        Done = true;
        break;
      }
    if (!Done) {
      Out.push_back({LK::P, std::string(1, C), 0});
      ++I;
    }
  }
  return Out;
}

bool isP(const Lexeme &L, StringRef S) { return L.K == LK::P && L.S == S; }

// Folds signed sums of numbers and at most one symbol (what the printer
// writes) into one number or symbol lexeme; other expressions stay raw.
std::vector<Lexeme> lexArgs(StringRef A) {
  std::vector<Lexeme> Raw = rawLex(A);
  std::vector<Lexeme> Out;
  auto IsSym = [](const Lexeme &L) {
    return L.K == LK::Id && !isKeyword(L.S);
  };
  auto IsAtom = [&](const Lexeme &L) { return L.K == LK::Num || IsSym(L); };
  size_t I = 0;
  while (I < Raw.size()) {
    const Lexeme &T = Raw[I];
    const Lexeme *Prev = Out.empty() ? nullptr : &Out.back();
    bool OpStart = !Prev || isP(*Prev, ",") || isP(*Prev, "[");
    bool SignPos = Prev && (Prev->K == LK::Reg || isP(*Prev, "]"));
    bool Begins =
        IsAtom(T) ||
        (T.K == LK::P && (T.S == "+" || T.S == "-") && (OpStart || SignPos) &&
         I + 1 < Raw.size() && IsAtom(Raw[I + 1]));
    if (!Begins) {
      Out.push_back(T);
      ++I;
      continue;
    }
    // sum of signed terms
    size_t J = I;
    int64_t V = 0;
    std::string Sym;
    bool Ok = true;
    int Sign = 1;
    bool WantTerm = true;
    while (J < Raw.size()) {
      const Lexeme &U = Raw[J];
      if (WantTerm) {
        if (U.K == LK::P && (U.S == "+" || U.S == "-")) {
          Sign = U.S == "-" ? -Sign : Sign;
          ++J;
          continue;
        }
        if (U.K == LK::Num) {
          V += Sign * U.V;
        } else if (IsSym(U)) {
          if (!Sym.empty() || Sign < 0) {
            Ok = false;
            break;
          }
          Sym = U.S;
        } else {
          Ok = false;
          break;
        }
        WantTerm = false;
        Sign = 1;
        ++J;
        continue;
      }
      if (U.K == LK::P && (U.S == "+" || U.S == "-")) {
        WantTerm = true;
        continue; // the sign is read as the next term's
      }
      if (U.K == LK::P && (U.S == "*" || U.S == "/" || U.S == "(" ||
                           U.S == "<<" || U.S == ">>" || U.S == "&" ||
                           U.S == "|" || U.S == "^" || U.S == "~"))
        Ok = false;
      break;
    }
    if (!Ok || WantTerm) {
      Out.push_back(T);
      ++I;
      continue;
    }
    if (Sym.empty())
      Out.push_back({LK::Num, "", V});
    else
      Out.push_back({LK::Sym, Sym, V});
    I = J;
  }
  return Out;
}

std::string keyOf(StringRef Mn, const std::vector<Lexeme> &Lx) {
  std::string Skel, Sig;
  for (const Lexeme &L : Lx) {
    switch (L.K) {
    case LK::Reg:
      Skel += '%';
      break;
    case LK::Num:
    case LK::Sym:
      Skel += '#';
      break;
    case LK::Id:
      Skel += '@';
      break;
    case LK::P:
      Skel += L.S;
      break;
    }
    if (&L != &Lx.front())
      Sig += '.';
    switch (L.K) {
    case LK::Reg:
      Sig += regClass(L.S);
      break;
    case LK::Num:
    case LK::Sym:
      Sig += "num";
      break;
    case LK::Id:
      Sig += "id";
      break;
    case LK::P:
      Sig += "p";
      break;
    }
  }
  return Mn.lower() + "|" + Skel + "|" + Sig;
}

const StringMap<SmallVector<unsigned, 4>> &byKey() {
  static const StringMap<SmallVector<unsigned, 4>> M = [] {
    StringMap<SmallVector<unsigned, 4>> R;
    for (unsigned K = 0; K < std::size(Recs); ++K)
      R[Recs[K].Key].push_back(K);
    return R;
  }();
  return M;
}

std::string subclass(const Lexeme &L) {
  if (L.S == "sp")
    return "sp";
  StringRef C = regClass(L.S);
  if (C == "ag")
    return std::string(1, L.S[0]);
  return C.str();
}

// encode.match_forms for one form; the code, if it takes the operands.
std::optional<uint64_t> match(const SlotRec &F,
                              const std::vector<const Lexeme *> &Holes) {
  uint64_t Code = F.Fixed;
  // registers of a group (`g4:g5`) share a field: the same value there,
  // which holds only for consecutive registers (Encode/Asm.lean)
  SmallVector<std::pair<uint64_t, uint64_t>, 4> Shared; // (mask, bits)
  for (unsigned I = 0; I < F.NumFields; ++I) {
    const SlotField &D = Fields[F.FirstField + I];
    if (D.Kind == 3) {
      SmallVector<StringRef, 8> Seen;
      for (unsigned K = 0; K < D.Linear; ++K) {
        unsigned HI = ComboHoles[D.Offset + K];
        if (HI >= Holes.size() || Holes[HI]->K != LK::Reg)
          return std::nullopt;
        StringRef V = Holes[HI]->S;
        if (is_contained(Seen, V))
          return std::nullopt;
        Seen.push_back(V);
        bool Found = false;
        for (unsigned J = 0; J < D.Num; ++J)
          if (V == Tabs[D.First + J].Name) {
            Code |= Tabs[D.First + J].Bits;
            Found = true;
            break;
          }
        if (!Found)
          return std::nullopt;
      }
      continue;
    }
    if (D.Hole >= Holes.size())
      return std::nullopt;
    const Lexeme &H = *Holes[D.Hole];
    if (D.Kind == 0 || D.Kind == 1) {
      if (H.K != (D.Kind == 0 ? LK::Reg : LK::Id))
        return std::nullopt;
      std::string V = D.Kind == 1 ? StringRef(H.S).lower() : H.S;
      bool Found = false;
      for (unsigned J = 0; J < D.Num; ++J)
        if (V == Tabs[D.First + J].Name) {
          uint64_t B = Tabs[D.First + J].Bits;
          if (D.Kind == 0 && D.Mask) {
            for (auto [M, Prev] : Shared)
              if (M == D.Mask && Prev != B)
                return std::nullopt;
            Shared.push_back({D.Mask, B});
          }
          Code |= B;
          Found = true;
          break;
        }
      if (!Found)
        return std::nullopt;
      continue;
    }
    if (H.K != LK::Num && H.K != LK::Sym)
      return std::nullopt;
    int64_t V = H.K == LK::Sym ? 0 : H.V;
    if (!D.Linear)
      return std::nullopt;
    int64_t V2 = V;
    if (D.Log2) {
      if (V <= 0 || (V & (V - 1)))
        return std::nullopt;
      V2 = Log2_64((uint64_t)V);
    }
    if (V < D.Min || V > D.Max || (V2 & ((int64_t(1) << D.Step) - 1)))
      return std::nullopt;
    uint64_t U = (uint64_t)((V2 >> D.Step) - D.Offset) &
                 (D.Width >= 64 ? ~0ULL : ((1ULL << D.Width) - 1));
    uint64_t B = D.Zero;
    for (unsigned J = 0; J < D.Num; ++J)
      if (U >> J & 1)
        B ^= Masks[D.First + J];
    Code |= B;
  }
  if (F.Combo >= 0) {
    const SlotCombo &C = Combos[F.Combo];
    SmallVector<std::string, 4> Sub;
    for (unsigned J = 0; J < C.NumHoles; ++J) {
      unsigned H = ComboHoles[C.FirstHole + J];
      if (H >= Holes.size())
        return std::nullopt;
      const Lexeme &L = *Holes[H];
      Sub.push_back(L.K == LK::Reg ? subclass(L) : L.S);
    }
    bool Any = false;
    for (unsigned A = 0; A < C.NumAllowed && !Any; ++A) {
      bool Eq = true;
      for (unsigned J = 0; J < C.NumHoles; ++J)
        Eq &= Sub[J] == ComboCls[C.FirstCls + A * C.NumHoles + J];
      Any = Eq;
    }
    if (!Any)
      return std::nullopt;
  }
  return Code;
}

// --- legality (Pack/Legal.lean) ------------------------------------------

uint32_t vUse(const Cand &C) {
  uint32_t S = Recs[C.Rec].TiedSub;
  for (unsigned B = 0; B < 22; ++B)
    if (C.Code >> B & 1)
      S |= 1u << VSubOfBit[B];
  return S;
}

bool isCore(char F) { return F != 'V' && F != 'Z' && F != 'X'; }

bool pickFormat(ArrayRef<char> Fams) {
  SmallVector<char, 4> Core;
  for (char F : Fams)
    if (isCore(F))
      Core.push_back(F);
  bool HasV = is_contained(Fams, 'V');
  if (!Core.empty() && all_of(Core, [](char F) { return F == 'S'; }) && !HasV &&
      count(Fams, 'S') == 1)
    return true; // HW
  static const char *Formats[] = {"ABVZX", "CVZX", "SVZX", "DZX"};
  for (unsigned K = 0; K < 4; ++K) {
    StringRef Fs = Formats[K];
    if (!all_of(Fams, [&](char F) { return Fs.contains(F); }))
      continue;
    if (Core.empty() && K != 0)
      continue;
    if (K == 0 && !Core.empty() &&
        !all_of(Core, [](char F) { return F == 'A' || F == 'B'; }))
      continue;
    return true;
  }
  return false;
}

const unsigned WrSub = VSubOfBit[7];

bool pairOk(const Op &P, const Cand &PC, const Op &Q, const Cand &QC) {
  auto R1 = [](const Op &P, const Op &Q, const Cand &QC) {
    return P.RvWrite &&
           (Q.Store || (QC.Fam == 'V' && (vUse(QC) >> WrSub & 1)));
  };
  auto R2 = [](const Op &P, const Cand &PC, const Op &Q, const Cand &QC) {
    return PC.Fam == 'A' && P.Base >= 4 && QC.Fam == 'B' && Q.GpMove;
  };
  return !(R1(P, Q, QC) || R1(Q, P, PC) || R2(P, PC, Q, QC) ||
           R2(Q, QC, P, PC));
}

bool comboOk(ArrayRef<const Op *> Ops, ArrayRef<const Cand *> Cs) {
  SmallVector<char, 8> Fams;
  unsigned Core = 0, Z = 0, X = 0;
  uint32_t VSeen = 0;
  for (const Cand *C : Cs) {
    Fams.push_back(C->Fam);
    if (isCore(C->Fam)) {
      if (Core & (1u << (C->Fam - 'A')))
        return false;
      Core |= 1u << (C->Fam - 'A');
    }
    Z += C->Fam == 'Z';
    X += C->Fam == 'X';
    if (C->Fam == 'V') {
      uint32_t U = vUse(*C);
      if (U & VSeen)
        return false;
      VSeen |= U;
    }
  }
  if (Z > 1 || X > 1 || !pickFormat(Fams))
    return false;
  for (unsigned I = 0; I < Ops.size(); ++I)
    for (unsigned J = I + 1; J < Ops.size(); ++J)
      if (!pairOk(*Ops[I], *Cs[I], *Ops[J], *Cs[J]))
        return false;
  return true;
}

bool anyCombo(ArrayRef<const Op *> Ops, SmallVectorImpl<const Cand *> &Acc) {
  if (Acc.size() == Ops.size())
    return comboOk(Ops, Acc);
  for (const Cand &C : Ops[Acc.size()]->Cands) {
    Acc.push_back(&C);
    if (anyCombo(Ops, Acc))
      return true;
    Acc.pop_back();
  }
  return false;
}

} // namespace

Op VSPASlots::makeOp(StringRef Text) {
  Op O;
  Text = Text.trim();
  Text.consume_back(";");
  Text = Text.trim();
  auto [Mn, Args] = Text.split(' ');
  std::string M = Mn.lower();
  std::vector<Lexeme> Lx = lexArgs(Args);
  std::vector<const Lexeme *> Holes;
  for (const Lexeme &L : Lx) {
    if (L.K != LK::P)
      Holes.push_back(&L);
    O.HasSym |= L.K == LK::Sym;
  }
  auto It = byKey().find(keyOf(Mn, Lx));
  if (It != byKey().end())
    for (unsigned K : It->second)
      if (auto Code = match(Recs[K], Holes))
        O.Cands.push_back({Recs[K].Fam, *Code, K});
  O.IsNop = M == "nop";
  O.IsFnop = M == "fnop";
  O.IsPseudo = !O.Cands.empty() && !O.IsFnop &&
               all_of(O.Cands, [](const Cand &C) {
                 return C.Fam == 'V' && C.Code == 0;
               });
  // mayStore / mayLoad of the forms (gen_lean.py flags: by mnemonic)
  StringRef Base = StringRef(M).split('.').first;
  bool St = Base.starts_with("st") || Base.starts_with("push") ||
            Base.starts_with("fill");
  bool Ld = Base.starts_with("ld") || Base.starts_with("pop");
  O.Store = St;
  SmallVector<StringRef, 4> As;
  Args.split(As, ',');
  for (StringRef &A : As)
    A = A.trim();
  if (!As.empty())
    O.RvWrite = StringRef(M).starts_with("fill.") ||
                ((M == "mv.h" || M == "mv.w" || M == "mv.d" || M == "mv.q") &&
                 As[0].lower() == "[rv]");
  // ISS bundle rules (issBundleOk)
  StringRef MR(M);
  O.Sth = M == "sth";
  StringRef Stem = MR.split('.').first;
  O.SthAu = Stem == "rmad" || Stem == "rmac" || Stem == "mads" ||
            Stem == "maf" || Stem == "mafac";
  O.SetPtr = MR.contains(".vraptr");
  O.SetSmode = M == "set.smode";
  O.RdS = M == "rd";
  O.Commit = (MR.starts_with("ld.") || M == "clr") && As.size() == 1 && As[0].size() == 2 &&
             (As[0][0] == 'R' || As[0][0] == 'r') &&
             std::isdigit((unsigned char)As[0][1]);
  O.SetIncrV = MR.contains(".vraincr") &&
               (As.size() > 2 || As[0].lower() == "rv");
  O.SetIncr0 = MR.contains(".vraincr") &&
               (As.size() > 2 || As[0].lower() == "rs0");
  O.Rs0Read = MR.starts_with("mv.") && As.size() == 2 &&
              As[1].lower() == "[rs0]";
  if (MR.starts_with("set") && MR.contains(".vra"))
    for (StringRef A : As) {
      int64_t V;
      if (!A.getAsInteger(0, V))
        O.Set256 |= (V & 0x180) == 0x100;
    }
  O.MvHigh = (M == "mv" || MR.starts_with("mv.") || M == "mva" ||
              M == "mvb" || M == "mvs" || M == "mvd") &&
             As.size() == 2 && [&] {
               std::string R = As[1].lower();
               return R == "g6" || R == "g7" || R == "a10" || R == "a11";
             }();
  if (Ld || St) {
    size_t B = Args.find('[');
    if (B != StringRef::npos) {
      StringRef In = Args.substr(B + 1).ltrim();
      if (!In.empty() && (In[0] == 'a' || In[0] == 'A')) {
        size_t E = 1;
        while (E < In.size() && std::isdigit((unsigned char)In[E]))
          ++E;
        unsigned N;
        if (E > 1 && !In.substr(1, E - 1).getAsInteger(10, N))
          O.Base = N;
      }
    }
  }
  O.GpMove = (M == "mv" || M == "mvb") && As.size() == 2 &&
             all_of(As, [](StringRef A) {
               auto R = regName(A);
               return R && ((*R)[0] == 'a' || (*R)[0] == 'g');
             });
  return O;
}

bool VSPASlots::legalBundle(ArrayRef<const Op *> Ops) {
  unsigned Fnops = 0, Pseudos = 0, Real = 0;
  for (const Op *O : Ops) {
    Fnops += O->IsFnop;
    Pseudos += O->IsPseudo;
    Real += !O->IsNop && !O->IsPseudo;
  }
  if (Fnops > 1 || Pseudos > 1)
    return false;
  if (Real == 0)
    return true;
  // a written nop beside real ops is format 1's null op: B or else A
  static const Op NopOp = [] {
    Op N;
    N.IsNop = true;
    N.Cands = {{'B', 0, 0}, {'A', 0, 0}};
    return N;
  }();
  SmallVector<const Op *, 8> Use;
  for (const Op *O : Ops)
    if (!O->IsPseudo)
      Use.push_back(O->IsNop ? &NopOp : O);
  if (Fnops)
    return all_of(Use, [](const Op *O) {
      return O->IsFnop || any_of(O->Cands, [](const Cand &C) {
               return C.Fam == 'Z' || C.Fam == 'X';
             });
    });
  if (any_of(Use, [](const Op *O) { return O->Cands.empty(); }))
    return false;
  SmallVector<const Cand *, 8> Acc;
  return anyCombo(Use, Acc);
}

bool VSPASlots::issBundleOk(ArrayRef<const Op *> Ops) {
  auto Any = [&](bool Op::*F) {
    return any_of(Ops, [&](const Op *O) { return O->*F; });
  };
  if (Any(&Op::RvWrite) &&
      (Any(&Op::SetPtr) || Any(&Op::SetIncrV) || Any(&Op::Commit)))
    return false;
  if (Any(&Op::Rs0Read) &&
      (Any(&Op::SetPtr) || Any(&Op::SetIncr0) || Any(&Op::Commit)))
    return false;
  if (Any(&Op::Set256) && Any(&Op::MvHigh))
    return false;
  if (Any(&Op::Sth) && Any(&Op::SthAu))
    return false;
  return !(Any(&Op::SetSmode) && Any(&Op::RdS));
}
