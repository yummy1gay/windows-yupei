// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile the pinned upstream MIT implementation with one local workaround.
// Macro scope is this translation unit, not the other firmware libraries.
#define HAS_ACTLR_EL1_UNIMPLEMENTED_ERRATA 0
#define HAS_AMCNTENSET0_EL0_UNIMPLEMENTED_ERRATA 1
#define HAS_GIC_V3_WITHOUT_IRM_FLAG_SUPPORT_ERRATA 0
#define HAS_PSCI_MEMPROTECT_FAILING_ERRATA 0
#include "../../../external/Mu-Silicium/Silicon/Qualcomm/QcomPkg/Library/ErrataPatchesLib/ErrataPatchesLib.c"
