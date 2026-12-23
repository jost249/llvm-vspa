// Bundle legality as the backend judges it (VSPASlots), for tests/slots.py:
// stdin one bundle per line (`op; op; ...`), stdout `1` or `0` per line.
#include "VSPASlots.h"
#include <iostream>
#include <string>
#include <vector>

using namespace llvm;

int main() {
  std::string Line;
  while (std::getline(std::cin, Line)) {
    SmallVector<StringRef, 4> Parts;
    StringRef(Line).split(Parts, ';');
    std::vector<VSPASlots::Op> Ops;
    for (StringRef P : Parts)
      if (!P.trim().empty())
        Ops.push_back(VSPASlots::makeOp(P.trim()));
    SmallVector<const VSPASlots::Op *, 4> Ptr;
    for (auto &O : Ops)
      Ptr.push_back(&O);
    std::cout << (VSPASlots::legalBundle(Ptr) ? 1 : 0) << '\n';
  }
}
