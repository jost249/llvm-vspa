//===-- VSPAMCTargetDesc.h - VSPA target descriptions -----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_LIB_TARGET_VSPA_MCTARGETDESC_VSPAMCTARGETDESC_H
#define LLVM_LIB_TARGET_VSPA_MCTARGETDESC_VSPAMCTARGETDESC_H

#include "llvm/Support/DataTypes.h"

#define GET_REGINFO_ENUM
#include "VSPAGenRegisterInfo.inc"

#define GET_INSTRINFO_ENUM
#define GET_INSTRINFO_MC_HELPER_DECLS
#include "VSPAGenInstrInfo.inc"

#define GET_SUBTARGETINFO_ENUM
#include "VSPAGenSubtargetInfo.inc"

#endif
