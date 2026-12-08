#pragma once

#include <Arduino.h>
#include "detection.h"

namespace Dashboard
{
enum class EventType : uint8_t
{
    PRESENCE_DETECTED,
    DEPARTED,
    BUZZER_STARTED,
    BUZZER_FINISHED
};

struct StatusSnapshot
{
    Detection::State detectionState = Detection::State::CLEAR;
    uint8_t confirmationSamples = 0;
    float distanceCm = 0.0f;
    bool distanceValid = false;
    uint32_t confirmedTotal = 0;
    uint64_t lastDetectionUptimeMs = 0;
    bool hasLastDetection = false;
    uint64_t lastDepartureUptimeMs = 0;
    bool hasLastDeparture = false;
    bool buzzerPlaying = false;
    bool wifiConnected = false;
    int32_t wifiRssiDbm = 0;
    uint64_t uptimeMs = 0;
};

void begin();
void publishStatus(const StatusSnapshot &status);
void recordEvent(EventType type, float distanceCm, bool distanceValid);
}
