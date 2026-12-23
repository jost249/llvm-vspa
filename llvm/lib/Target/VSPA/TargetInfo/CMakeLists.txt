add_llvm_component_library(LLVMVSPAInfo
  VSPATargetInfo.cpp

  LINK_COMPONENTS
  MC
  Support

  ADD_TO_COMPONENT
  VSPA
  )
