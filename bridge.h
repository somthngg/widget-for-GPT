#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum PulseState {
    Connecting, Live, Waiting, Unavailable, SignedOut, WrongLogin,
    Incomplete, Disconnected, Denied
};

typedef struct {
    int32_t minutes;
    int32_t used;
    int64_t reset;
} PulseQuota;
typedef struct {
    int32_t date;
    int64_t tokens;
} PulseDay;
typedef struct {
    int32_t state;
    int32_t quotaCount;
    PulseQuota quotas[2];
    int32_t streak;
    int64_t lifetime;
    int64_t updated, activityUpdated;
    int32_t count;
    PulseDay days[3660];
} PulseData;

void goActivate(int config, uint32_t epoch);
void goRefresh(void);
void pulsePublish(PulseData *data, uint32_t epoch);
int pulseRun(void);

#ifdef __cplusplus
}
#endif
