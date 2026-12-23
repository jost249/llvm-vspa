add_llvm_component_group(VSPA)

set(LLVM_TARGET_DEFINITIONS VSPA.td)

tablegen(LLVM VSPAGenAsmWriter.inc -gen-asm-writer)
tablegen(LLVM VSPAGenCallingConv.inc -gen-callingconv)
tablegen(LLVM VSPAGenDAGISel.inc -gen-dag-isel)
tablegen(LLVM VSPAGenInstrInfo.inc -gen-instr-info)
tablegen(LLVM VSPAGenRegisterInfo.inc -gen-register-info)
tablegen(LLVM VSPAGenSDNodeInfo.inc -gen-sd-node-info)
tablegen(LLVM VSPAGenSearchableTables.inc -gen-searchable-tables)
tablegen(LLVM VSPAGenSubtargetInfo.inc -gen-subtarget)

add_public_tablegen_target(VSPACommonTableGen)

add_llvm_target(VSPACodeGen
  VSPAAddrIV.cpp
  VSPAAsmAddr.cpp
  VSPAPtrMem.cpp
  VSPAAsmPrinter.cpp
  VSPAFrameLowering.cpp
  VSPAHazards.cpp
  VSPAHWLoops.cpp
  VSPALoopSched.cpp
  VSPASelects.cpp
  VSPASlots.cpp
  VSPAUnswitchPrep.cpp
  VSPAVLoadPair.cpp
  VSPALoopBounds.cpp
  VSPAWidenPhis.cpp
  VSPAInstrInfo.cpp
  VSPAISelDAGToDAG.cpp
  VSPAISelLowering.cpp
  VSPAMCInstLower.cpp
  VSPARegisterInfo.cpp
  VSPASelectionDAGInfo.cpp
  VSPASubtarget.cpp
  VSPATargetMachine.cpp

  LINK_COMPONENTS
  Analysis
  AsmPrinter
  CodeGen
  CodeGenTypes
  Core
  MC
  Passes
  Scalar
  SelectionDAG
  Support
  Target
  TargetParser
  TransformUtils
  VSPADesc
  VSPAInfo

  ADD_TO_COMPONENT
  VSPA
  )

add_subdirectory(MCTargetDesc)
add_subdirectory(TargetInfo)
