// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "UfsConfig.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void rothkoMapLabLog(void);
#if ROTHKO_UFS_TRACE
void rothkoProgress(unsigned);
void rothkoReadFailure(const char *, unsigned, uint64_t, unsigned, unsigned);
#if defined(ROTHKO_FAST_RESET)
#if defined(ROTHKO_TRANSPORT_PROBE)
int rothkoProbeReady(void);
#if defined(ROTHKO_LAB_ECM)
int rothkoUsbPilot(void);
#endif
void rothkoTransportProbe(void);
void rothkoTransportAbort(void);
#endif
void rothkoObserveSlot(const uint8_t *control);
#endif
#endif
void rothkoAppendLabRecord(const char *record);
void rothkoHex32(const char tag3[3], uint32_t value);
void rothkoPmsgPutc(char c);
void rothkoPmsgStr(const char *s);
void rothkoPmsgStage(const char *tag, const char *detail);
void rothkoPmsgProc(const char *tag, int pid, const char *name, int code);
void rothkoPmsgPanicPutc(char c);

#ifdef __cplusplus
}
#endif

#define ROTHKO_MARK(label) do { \
    static_assert(sizeof(label) == 7, "expected a six-character stage"); \
    rothkoAppendLabRecord(ROTHKO_UFS_PREFIX label "\n"); \
} while (0)
