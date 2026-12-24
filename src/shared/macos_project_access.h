/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef FUSECRAFT_MACOS_PROJECT_ACCESS_H
#define FUSECRAFT_MACOS_PROJECT_ACCESS_H
#include <CoreFoundation/CoreFoundation.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Borrowed array of NSURLs opened by the startup bookmark handoff. */
CFArrayRef fusecraft_project_access_urls(void);
#ifdef __cplusplus
}
#endif
#endif
