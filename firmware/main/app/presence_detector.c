#include "presence_detector.h"

#include <string.h>

#include "esp_log.h"

static const char *TAG = "presence";

static uint16_t s_window[PRESENCE_MEDIAN_WINDOW];
static uint8_t s_win_pos = 0U;
static uint8_t s_win_count = 0U;
static uint16_t s_last_median_cm = 0U;

static bool s_candidate_away = false;
static bool s_confirmed_away = false;
static uint16_t s_away_ticks = 0U;
static uint16_t s_present_ticks = 0U;

static uint16_t compute_median_5(uint16_t new_sample)
{
    s_window[s_win_pos] = new_sample;
    s_win_pos = (uint8_t)((s_win_pos + 1U) % PRESENCE_MEDIAN_WINDOW);
    if (s_win_count < PRESENCE_MEDIAN_WINDOW) {
        s_win_count++;
    }

    uint16_t sorted[PRESENCE_MEDIAN_WINDOW];
    for (uint8_t i = 0U; i < s_win_count; i++) {
        sorted[i] = s_window[i];
    }

    /* Insertion sort over at most 5 elements. */
    for (uint8_t i = 1U; i < s_win_count; i++) {
        uint16_t key = sorted[i];
        int8_t j = (int8_t)i - 1;
        while (j >= 0 && sorted[j] > key) {
            sorted[j + 1] = sorted[j];
            j--;
        }
        sorted[j + 1] = key;
    }

    return sorted[s_win_count / 2U];
}

void presence_detector_init(void)
{
    memset(s_window, 0, sizeof(s_window));
    s_win_pos = 0U;
    s_win_count = 0U;
    s_last_median_cm = 0U;
    s_candidate_away = false;
    s_confirmed_away = false;
    s_away_ticks = 0U;
    s_present_ticks = 0U;
}

void presence_detector_feed(uint16_t raw_cm,
                            uint16_t away_cm,
                            uint16_t away_grace_sec,
                            presence_update_t *out)
{
    uint16_t median_cm = compute_median_5(raw_cm);
    s_last_median_cm = median_cm;

    /* 2. Hysteresis band: > away_cm + 5 -> away; < away_cm - 5 -> present */
    uint16_t enter_away_cm = away_cm + PROTO_HYSTERESIS_CM;
    uint16_t exit_away_cm = (away_cm > PROTO_HYSTERESIS_CM)
                                ? (away_cm - PROTO_HYSTERESIS_CM)
                                : 0U;

    if (median_cm > enter_away_cm) {
        s_candidate_away = true;
    } else if (median_cm < exit_away_cm) {
        s_candidate_away = false;
    }

    /* 3. Grace period confirmation */
    uint16_t away_target_ticks = (uint16_t)(away_grace_sec * PRESENCE_TICKS_PER_SEC);
    if (away_target_ticks == 0U) {
        away_target_ticks = PRESENCE_TICKS_PER_SEC;
    }

    bool state_changed = false;
    if (!s_confirmed_away) {
        if (s_candidate_away) {
            s_away_ticks++;
            s_present_ticks = 0U;
            if (s_away_ticks >= away_target_ticks) {
                s_confirmed_away = true;
                s_away_ticks = 0U;
                state_changed = true;
            }
        } else {
            s_away_ticks = 0U;
        }
    } else {
        if (!s_candidate_away) {
            s_present_ticks++;
            s_away_ticks = 0U;
            if (s_present_ticks >= PRESENCE_RETURN_TICKS) {
                s_confirmed_away = false;
                s_present_ticks = 0U;
                state_changed = true;
            }
        } else {
            s_present_ticks = 0U;
        }
    }

    if (out != NULL) {
        *out = (presence_update_t){
            .raw_cm = raw_cm,
            .median_cm = median_cm,
            .candidate_away = s_candidate_away,
            .confirmed_away = s_confirmed_away,
            .state_changed = state_changed,
            .away_ticks = s_away_ticks,
            .present_ticks = s_present_ticks,
        };
    }
}

bool presence_detector_is_away(void)
{
    return s_confirmed_away;
}

uint16_t presence_detector_last_cm(void)
{
    return s_last_median_cm;
}

bool presence_detector_selftest(void)
{
    ESP_LOGI(TAG, "Running presence detector self-test...");
    bool ok = true;
    presence_update_t upd = {0};

    presence_detector_init();

    /* 1. Single outlier spike rejection via 5-sample median */
    presence_detector_feed(50U, 80U, 5U, &upd);
    presence_detector_feed(50U, 80U, 5U, &upd);
    presence_detector_feed(250U, 80U, 5U, &upd);
    presence_detector_feed(50U, 80U, 5U, &upd);
    presence_detector_feed(50U, 80U, 5U, &upd);
    if (upd.median_cm != 50U || upd.candidate_away || upd.confirmed_away) {
        ESP_LOGE(TAG, "[FAIL] presence: spike not rejected (med=%u)", upd.median_cm);
        ok = false;
    }

    /* 2. Hysteresis deadband (75..85 cm must preserve prior candidate state) */
    for (int i = 0; i < 6; i++) {
        presence_detector_feed(82U, 80U, 5U, &upd);
    }
    if (upd.candidate_away) {
        ESP_LOGE(TAG, "[FAIL] presence: hysteresis entered away inside deadband");
        ok = false;
    }

    /* 3. Away grace period: 5s = 50 ticks at 120cm (49 ticks still present, 50th flips) */
    for (int i = 0; i < 49; i++) {
        presence_detector_feed(120U, 80U, 5U, &upd);
        if (upd.confirmed_away) {
            ESP_LOGE(TAG, "[FAIL] presence: triggered away early at tick %d", i + 1);
            ok = false;
            break;
        }
    }
    presence_detector_feed(120U, 80U, 5U, &upd);
    if (!upd.confirmed_away || !upd.state_changed) {
        ESP_LOGE(TAG, "[FAIL] presence: did not confirm away at 50th tick");
        ok = false;
    }

    /* 4. Return confirmation: 2s = 20 ticks at 40cm (19 stays away, 20th returns) */
    for (int i = 0; i < 19; i++) {
        presence_detector_feed(40U, 80U, 5U, &upd);
        if (!upd.confirmed_away) {
            ESP_LOGE(TAG, "[FAIL] presence: returned early at tick %d", i + 1);
            ok = false;
            break;
        }
    }
    presence_detector_feed(40U, 80U, 5U, &upd);
    if (upd.confirmed_away || !upd.state_changed) {
        ESP_LOGE(TAG, "[FAIL] presence: did not confirm return at 20th tick");
        ok = false;
    }

    presence_detector_init();

    if (ok) {
        ESP_LOGI(TAG, "[PASS] test_presence_detector (median-5, +-5cm hysteresis, grace=5s/2s)");
    }
    return ok;
}
