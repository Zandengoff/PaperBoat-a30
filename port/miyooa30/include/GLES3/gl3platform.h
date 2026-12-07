/*
 * gl3platform.h -- Miyoo A30 cross-build shim.
 *
 * The vendored Khronos GLES3/gl3.h (registry snapshot 2026-08-03) includes
 * <GLES3/gl3platform.h>, but neither the Miyoo A30 root filesystem nor the
 * SDL2 tree ships that file.  The SDL2 tree does ship the equivalent
 * GLES2/gl2platform.h (and KHR/khrplatform.h), so mirror it here instead of
 * touching the vendored public GLES3 header.
 */
#ifndef __gl3platform_h_
#define __gl3platform_h_ 1

#ifdef __cplusplus
extern "C" {
#endif

/*
** Copyright 2013-2026 The Khronos Group Inc.
** SPDX-License-Identifier: MIT
*/

#include <KHR/khrplatform.h>

#ifndef GL_APICALL
#define GL_APICALL KHRONOS_APICALL
#endif

#ifndef GL_APIENTRY
#define GL_APIENTRY KHRONOS_APIENTRY
#endif

#ifdef __cplusplus
}
#endif

#endif /* __gl3platform_h_ */
