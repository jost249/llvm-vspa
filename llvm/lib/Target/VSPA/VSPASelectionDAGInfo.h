//===-- VSPASelectionDAGInfo.h - VSPA SelectionDAG info ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_VSPASELECTIONDAGINFO_H
#define LLVM_LIB_TARGET_VSPA_VSPASELECTIONDAGINFO_H

#include "llvm/CodeGen/SelectionDAGTargetInfo.h"

#define GET_SDNODE_ENUM
#include "VSPAGenSDNodeInfo.inc"

namespace llvm {

class VSPASelectionDAGInfo : public SelectionDAGGenTargetInfo {
public:
  VSPASelectionDAGInfo();
  ~VSPASelectionDAGInfo() override;
};

} // namespace llvm

#endif
