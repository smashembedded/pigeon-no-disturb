#include <Arduino.h>
#include <esp_timer.h>
#include <WiFi.h>

#include "ultrasonic.h"
#include "detection.h"
#include "buzzer.h"
#include "dashboard.h"

#if __has_include("wifi_config.h")
#include "wifi_config.h"
#endif

#ifndef PND_WIFI_SSID
#define PND_WIFI_SSID ""
#endif

#ifndef PND_WIFI_PASSWORD
#define PND_WIFI_PASSWORD ""
#endif

namespace
{
uint32_t confirmedTotal = 0;
uint64_t lastDetectionUptimeMs = 0;
uint64_t lastDepartureUptimeMs = 0;
bool hasLastDetection = false;
bool hasLastDeparture = false;
bool buzzerPlaying = false;

uint64_t uptimeMilliseconds()
{
    return static_cast<uint64_t>(esp_timer_get_time() / 1000ULL);
}

void publishDashboardStatus(float distanceCm, bool distanceValid)
{
    Dashboard::StatusSnapshot status;
    status.detectionState = Detection::getState();
    status.confirmationSamples = Detection::getConfirmationSamples();
    status.distanceCm = distanceCm;
    status.distanceValid = distanceValid;
    status.confirmedTotal = confirmedTotal;
    status.lastDetectionUptimeMs = lastDetectionUptimeMs;
    status.hasLastDetection = hasLastDetection;
    status.lastDepartureUptimeMs = lastDepartureUptimeMs;
    status.hasLastDeparture = hasLastDeparture;
    status.buzzerPlaying = buzzerPlaying;
    status.wifiConnected = WiFi.status() == WL_CONNECTED;
    status.wifiRssiDbm = status.wifiConnected ? WiFi.RSSI() : 0;
    status.uptimeMs = uptimeMilliseconds();
    Dashboard::publishStatus(status);
}
}

void setup()
{
    Serial.begin(115200);

    Ultrasonic::begin();
    Detection::begin();
    Buzzer::begin();

    if (PND_WIFI_SSID[0] != '\0')
    {
        WiFi.mode(WIFI_STA);
        WiFi.setAutoReconnect(true);
        WiFi.begin(PND_WIFI_SSID, PND_WIFI_PASSWORD);
        Serial.println("Wi-Fi station connection started");
    }
    else
    {
        Serial.println("Wi-Fi credentials not configured; device running offline");
    }

    publishDashboardStatus(-1.0f, false);
    Dashboard::begin();

    Serial.println();
    Serial.println("Pigeon No Disturb");
    Serial.println("Ultrasonic sensor ready");

    Serial.print("Detection threshold: ");
    Serial.print(Detection::DISTANCE_THRESHOLD_CM);
    Serial.println(" cm");
}

void loop()
{
    const float distanceCm = Ultrasonic::readDistanceCm();
    const bool distanceValid = distanceCm >= 0.0f;
    Detection::Event event = Detection::Event::NONE;

    if (distanceValid)
    {
        Serial.print("Distance: ");
        Serial.print(distanceCm);
        Serial.println(" cm");

        event = Detection::update(distanceCm);
    }

    if (event == Detection::Event::PRESENCE_DETECTED)
    {
        ++confirmedTotal;
        lastDetectionUptimeMs = uptimeMilliseconds();
        hasLastDetection = true;
        Dashboard::recordEvent(
            Dashboard::EventType::PRESENCE_DETECTED,
            distanceCm,
            distanceValid);
    }
    else if (event == Detection::Event::DEPARTED)
    {
        lastDepartureUptimeMs = uptimeMilliseconds();
        hasLastDeparture = true;
        Dashboard::recordEvent(
            Dashboard::EventType::DEPARTED,
            distanceCm,
            distanceValid);
    }

    if (event == Detection::Event::PRESENCE_DETECTED)
    {
        Serial.println("Deterrent activated");
        buzzerPlaying = true;
        Dashboard::recordEvent(
            Dashboard::EventType::BUZZER_STARTED,
            distanceCm,
            distanceValid);
        publishDashboardStatus(distanceCm, distanceValid);
        Buzzer::playDeterrentPattern();
        buzzerPlaying = false;
        Dashboard::recordEvent(
            Dashboard::EventType::BUZZER_FINISHED,
            distanceCm,
            distanceValid);
    }

    publishDashboardStatus(distanceCm, distanceValid);
    delay(400);
}
