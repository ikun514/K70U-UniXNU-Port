// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once

void rothkoMapLabLog();
void rothkoAppendLabRecord(const char *record);

#define ROTHKO_MARK(label) do { \
    static_assert(sizeof(label) == 7, "expected a six-character stage"); \
    rothkoAppendLabRecord("K70U-F26:" label "\n"); \
} while (0)
