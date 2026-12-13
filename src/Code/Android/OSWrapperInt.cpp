// Code/Android/OSWrapperInt.cpp (chunk #32), the OS wrapper's unity build: one compile unit that includes War Drum's
// OS wrapper sources and the NVIDIA helpers (docs/third-party.md). The order of the includes is the original's,
// recovered from the order of the first definitions in the code (the DWARF's decl_file of each function, by address).
// A function referenced before its definition sits where it's first referenced, as clang creates it there, even when
// the call is inlined away (AND_TouchInitialize, called empty from NVEventAppMain; GetThiz, first called from
// OS_KeyboardRequest): the order of .text depends on which function each caller names (the DWARF's inlined calls say,
// tools/dwcmp.py's calls-missing).
// Layout: each included file is at its original path under src/OSWrapper/, included relative to this file; their
// headers are under src/OSWrapper/ too and are included as "OSWrapper/..." (the original's include paths
// -IC:/Projects/OSWrapper, OS_BASE/OS and OS_BASE/LIB aren't set for this unit; OS_AND/BUILD/jnilibs is, for NVIDIA's
// helpers: tools/configure.py).
//
// NVIDIA's third-party helpers (not counted; docs/third-party.md): nv_glesutil/nv_images, nv_hhdds, nv_log, nv_math
// (nv_math, nv_matrix, nv_quat) and nv_shader are the samples pack's files (SDK v10.10) with the game's changes,
// committed in thirdparty/nvidia-tegra. nv_thread.cpp is decompiled.
#include "../../OSWrapper/OS_AND/ANDDebug.cpp"
#include "../../OSWrapper/OS_AND/ANDFile.cpp"
#include "../../OSWrapper/OS_AND/ANDGamepad.cpp"
#include "../../OSWrapper/OS_AND/ANDKeyboard.cpp"
#include "../../OSWrapper/OS_AND/ANDLanguage.cpp"
#include "../../OSWrapper/OS_AND/ANDMain.cpp"
#include "../../OSWrapper/OS_AND/ANDMovie.cpp"
#include "../../OSWrapper/OS_AND/ANDPointing.cpp"
#include "../../OSWrapper/OS_AND/ANDSystem.cpp"
#include "../../OSWrapper/OS_AND/ANDThread.cpp"
#include "../../OSWrapper/OS_AND/ANDTiming.cpp"
#include "../../OSWrapper/OS_AND/ANDService.cpp"
#include "../../OSWrapper/OS_AND/ANDBilling.cpp"
#include "../../OSWrapper/OS_AND/ANDGameService.cpp"
#include "../../OSWrapper/OS_BASE/LIB/LIBZipFile.cpp"
#include "../../OSWrapper/OS_BASE/LIB/LIBInput.cpp"
#include "../../OSWrapper/OS_BASE/LIB/LIBStringUtils.cpp"
// Immersion's TouchSense isn't in the arm64 build: its DWARF has neither TouchSenseImm.cpp nor its functions, and
// NVEventShutdown has no line 476 (delete g_touchSense)
#if !defined(__aarch64__)
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/immersion/TouchSenseImm.cpp"
#endif
#if defined(INDOROLEPLAY_STANDALONE)
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file_standalone.cpp"
#else
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_apk_file/nv_apk_file.cpp"
#endif
#line 39 "src/Code/Android/OSWrapperInt.cpp"
#if defined(INDOROLEPLAY_STANDALONE)
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_event/nv_event_standalone.cpp"
#else
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_event/nv_event.cpp"
#endif
#line 40 "src/Code/Android/OSWrapperInt.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_file/nv_file.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_glesutil/nv_images.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_hhdds/nv_hhdds.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_log/nv_log.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_math/nv_math.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_math/nv_matrix.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_math/nv_quat.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_shader/nv_shader.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_syscaps/nv_syscaps.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_thread/nv_thread.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/nv_util/nv_util.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/war_gamepad/war_gamepad.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/war_media/war_media.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/war_billing/war_billing.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/war_game_service/war_game_service.cpp"
#include "../../OSWrapper/OS_AND/BUILD/jnilibs/war_utils/war_http.cpp"
