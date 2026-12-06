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
constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 15000;
constexpr uint32_t WIFI_RETRY_INITIAL_MS = 5000;
constexpr uint32_t WIFI_RETRY_MAX_MS = 60000;

uint32_t confirmedTotal = 0;
uint64_t lastDetectionUptimeMs = 0;
uint64_t lastDepartureUptimeMs = 0;
bool hasLastDetection = false;
bool hasLastDeparture = false;
bool buzzerPlaying = false;
bool wifiCredentialsConfigured = false;
bool wifiAttemptActive = false;
bool wifiWasConnected = false;
uint32_t wifiAttemptStartedMs = 0;
uint32_t wifiRetryAtMs = 0;
uint32_t wifiRetryDelayMs = WIFI_RETRY_INITIAL_MS;

const char *wifiStatusName(wl_status_t status)
{
    switch (status)
    {
    case WL_IDLE_STATUS:
        return "IDLE";
    case WL_NO_SSID_AVAIL:
        return "NO_SSID";
    case WL_SCAN_COMPLETED:
        return "SCAN_COMPLETED";
    case WL_CONNECTED:
        return "CONNECTED";
    case WL_CONNECT_FAILED:
        return "CONNECT_FAILED";
    case WL_CONNECTION_LOST:
        return "CONNECTION_LOST";
    case WL_DISCONNECTED:
        return "DISCONNECTED";
    default:
        return "UNKNOWN";
    }
}

void onWiFiEvent(arduino_event_id_t event, arduino_event_info_t info)
{
    switch (event)
    {
    case ARDUINO_EVENT_WIFI_STA_CONNECTED:
        Serial.println("Wi-Fi: station associated; waiting for IP");
        break;

    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
    {
        const uint8_t *ip =
            reinterpret_cast<const uint8_t *>(&info.got_ip.ip_info.ip.addr);
        Serial.printf(
            "Wi-Fi: got IP %u.%u.%u.%u\n",
            ip[0],
            ip[1],
            ip[2],
            ip[3]);
        break;
    }

    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
    {
        const uint8_t reason = info.wifi_sta_disconnected.reason;
        Serial.printf(
            "Wi-Fi: disconnected, reason %u (%s)\n",
            static_cast<unsigned>(reason),
            WiFi.disconnectReasonName(
                static_cast<wifi_err_reason_t>(reason)));
        break;
    }

    case ARDUINO_EVENT_WIFI_STA_LOST_IP:
        Serial.println("Wi-Fi: lost IP address");
        break;

    default:
        break;
    }
}

void scheduleWiFiRetry(uint32_t now)
{
    wifiRetryAtMs = now + wifiRetryDelayMs;
    if (wifiRetryDelayMs < WIFI_RETRY_MAX_MS)
    {
        wifiRetryDelayMs = wifiRetryDelayMs > WIFI_RETRY_MAX_MS / 2
            ? WIFI_RETRY_MAX_MS
            : wifiRetryDelayMs * 2;
    }
}

void serviceWiFi()
{
    if (!wifiCredentialsConfigured)
        return;

    const uint32_t now = millis();
    const wl_status_t status = WiFi.status();

    if (status == WL_CONNECTED)
    {
        wifiWasConnected = true;
        wifiAttemptActive = false;
        wifiRetryDelayMs = WIFI_RETRY_INITIAL_MS;
        return;
    }

    if (wifiWasConnected)
    {
        wifiWasConnected = false;
        wifiAttemptActive = false;
        wifiRetryAtMs = now + WIFI_RETRY_INITIAL_MS;
        Serial.println("Wi-Fi: connection lost; automatic reconnect is enabled");
    }

    if (wifiAttemptActive)
    {
        if (now - wifiAttemptStartedMs < WIFI_CONNECT_TIMEOUT_MS)
            return;

        Serial.printf(
            "Wi-Fi: connection attempt timed out after %lu ms; status %d (%s)\n",
            static_cast<unsigned long>(WIFI_CONNECT_TIMEOUT_MS),
            static_cast<int>(status),
            wifiStatusName(status));
        wifiAttemptActive = false;
        scheduleWiFiRetry(now);
        Serial.printf(
            "Wi-Fi: next retry scheduled in %lu ms\n",
            static_cast<unsigned long>(wifiRetryAtMs - now));
        return;
    }

    if (static_cast<int32_t>(now - wifiRetryAtMs) < 0)
        return;

    Serial.printf(
        "Wi-Fi: retrying connection; status %d (%s)\n",
        static_cast<int>(status),
        wifiStatusName(status));
    wifiAttemptStartedMs = now;
    wifiAttemptActive = WiFi.reconnect();
    if (!wifiAttemptActive)
    {
        Serial.println("Wi-Fi: retry request failed; scheduling another retry");
        scheduleWiFiRetry(now);
        Serial.printf(
            "Wi-Fi: next retry scheduled in %lu ms\n",
            static_cast<unsigned long>(wifiRetryAtMs - now));
    }
}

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

    WiFi.onEvent(onWiFiEvent);

    wifiCredentialsConfigured = PND_WIFI_SSID[0] != '\0';
    if (wifiCredentialsConfigured)
    {
        WiFi.mode(WIFI_STA);
        WiFi.setAutoReconnect(true);
        wifiAttemptStartedMs = millis();
        wifiAttemptActive = true;
        WiFi.begin(PND_WIFI_SSID, PND_WIFI_PASSWORD);
        Serial.println("Wi-Fi: station connection started");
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
    serviceWiFi();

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
