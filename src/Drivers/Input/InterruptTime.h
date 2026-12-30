// SPDX-License-Identifier: BSD-2-Clause
// QpcTimeStamp is a required output parameter, not an optional argument.
#pragma once
static inline ULONGLONG YuInterruptTime(void) {
    ULONG64 counter;
    return KeQueryInterruptTimePrecise(&counter);
}
