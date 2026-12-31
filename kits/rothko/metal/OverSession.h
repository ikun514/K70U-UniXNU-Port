// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "OverWire.h"
#include <stddef.h>

// One owner thread, one open connection. The caller schedules polls and
// closes the connection on timeout. No wait, allocation or callback on GPU
// completion. Each operation makes at most one synchronous IOKit call.
typedef int (*RothkoOverCall)(uint32_t, uint32_t, const void *, size_t, void *, size_t *);
typedef enum { RothkoSessionFresh, RothkoSessionWaiting, RothkoSessionReady,
               RothkoSessionTaken, RothkoSessionError } RothkoOverPhase;
typedef struct {
    RothkoOverCall call;
    uint32_t connection, tag;
    RothkoOverPhase phase;
    int error;
} RothkoOverSession;

static inline int rothkoOverSubmit(RothkoOverSession *s, const RothkoOverInput *in) {
    if (!s || !s->call || !s->connection || s->phase!=RothkoSessionFresh || !in ||
        in->version!=RothkoOverVersion || !in->tag ||
        in->width!=RothkoOverWidth || in->height!=RothkoOverHeight) return 0;
    size_t bytes=0;
    s->tag=in->tag;
    s->phase=RothkoSessionError;
    s->error=s->call(s->connection,RothkoOverSubmit,in,sizeof(*in),NULL,&bytes);
    if (s->error || bytes) return 0;
    s->phase=RothkoSessionWaiting;
    return 1;
}

static inline uint32_t rothkoOverPoll(RothkoOverSession *s) {
    if (!s || !s->call || s->phase!=RothkoSessionWaiting) return RothkoOverFailed;
    uint32_t state=RothkoOverFailed;
    size_t bytes=sizeof(state);
    s->error=s->call(s->connection,RothkoOverStatus,NULL,0,&state,&bytes);
    if (s->error || bytes!=sizeof(state) ||
        (state!=RothkoOverReady && state!=RothkoOverPending)) {
        s->phase=RothkoSessionError;
        return RothkoOverFailed;
    }
    if (state==RothkoOverReady) s->phase=RothkoSessionReady;
    return state;
}

static inline int rothkoOverTake(RothkoOverSession *s, RothkoOverOutput *out) {
    if (!s || !s->call || s->phase!=RothkoSessionReady || !out) return 0;
    RothkoOverOutput tmp;
    __builtin_memset(&tmp,0,sizeof(tmp));
    size_t bytes=sizeof(tmp);
    s->phase=RothkoSessionError;
    s->error=s->call(s->connection,RothkoOverTake,NULL,0,&tmp,&bytes);
    if (s->error || bytes!=sizeof(tmp) || tmp.tag!=s->tag ||
        tmp.version!=RothkoOverVersion || tmp.width!=RothkoOverWidth ||
        tmp.height!=RothkoOverHeight) return 0;
    *out=tmp;
    s->phase=RothkoSessionTaken;
    return 1;
}
