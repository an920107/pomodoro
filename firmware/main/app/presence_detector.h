#ifndef PRESENCE_DETECTOR_H
#define PRESENCE_DETECTOR_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Presence Anti-False-Trigger Algorithm (docs/spec.md Section 5.2)
 * 1. 5-sample median filter (100ms cadence -> 500ms window)
 * 2. +-5 cm hysteresis band around away_cm
 * 3. Configurable away_grace seconds to enter away, 2s fixed to return
 */

#define PRESENCE_MEDIAN_WINDOW  5U
#define PRESENCE_TICKS_PER_SEC  10U
#define PRESENCE_RETURN_TICKS   (PROTO_RETURN_CONFIRM_SEC * PRESENCE_TICKS_PER_SEC)

typedef struct {
    uint16_t raw_cm;
    uint16_t median_cm;
    bool candidate_away;
    bool confirmed_away;
    bool state_changed;
    uint16_t away_ticks;
    uint16_t present_ticks;
} presence_update_t;

void presence_detector_init(void);
void presence_detector_feed(uint16_t raw_cm,
                            uint16_t away_cm,
                            uint16_t away_grace_sec,
                            presence_update_t *out);

bool presence_detector_is_away(void);
uint16_t presence_detector_last_cm(void);

bool presence_detector_selftest(void);

#ifdef __cplusplus
}
#endif

#endif /* PRESENCE_DETECTOR_H */
