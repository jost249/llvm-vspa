add_llvm_component_library(LLVMVSPADesc
  VSPAInstPrinter.cpp
  VSPAMCAsmInfo.cpp
  VSPAMCTargetDesc.cpp

  LINK_COMPONENTS
  MC
  VSPAInfo
  Support
  TargetParser

  ADD_TO_COMPONENT
  VSPA
  )
