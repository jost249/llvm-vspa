//===-- VSPASelectionDAGInfo.cpp - VSPA SelectionDAG info -----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "VSPASelectionDAGInfo.h"

#define GET_SDNODE_DESC
#include "VSPAGenSDNodeInfo.inc"

using namespace llvm;

VSPASelectionDAGInfo::VSPASelectionDAGInfo()
    : SelectionDAGGenTargetInfo(VSPAGenSDNodeInfo) {}

VSPASelectionDAGInfo::~VSPASelectionDAGInfo() = default;
