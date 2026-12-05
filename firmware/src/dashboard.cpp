#include "dashboard.h"

#include <Arduino.h>
#include <LittleFS.h>
#include <WebServer.h>
#include <WiFi.h>

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <esp_timer.h>

namespace
{
constexpr uint16_t HTTP_PORT = 80;
constexpr uint32_t SERVER_TASK_STACK_BYTES = 6144;
constexpr UBaseType_t SERVER_TASK_PRIORITY = 1;
constexpr size_t EVENT_CAPACITY = 12;
constexpr size_t EVENT_PAYLOAD_SIZE = 1800;

struct EventRecord
{
    uint32_t id;
    Dashboard::EventType type;
    uint64_t uptimeMs;
    float distanceCm;
    bool distanceValid;
};

WebServer server(HTTP_PORT);
bool filesystemReady = false;
bool serverStarted = false;
portMUX_TYPE statusMux = portMUX_INITIALIZER_UNLOCKED;
portMUX_TYPE eventMux = portMUX_INITIALIZER_UNLOCKED;
Dashboard::StatusSnapshot sharedStatus;
EventRecord sharedEvents[EVENT_CAPACITY] = {};
EventRecord eventScratch[EVENT_CAPACITY] = {};
char eventPayload[EVENT_PAYLOAD_SIZE];
size_t eventCount = 0;
size_t eventWriteIndex = 0;
uint32_t nextEventId = 1;

bool appendFormat(
    char *buffer,
    size_t capacity,
    size_t &used,
    const char *format,
    ...)
{
    if (used >= capacity)
        return false;

    va_list args;
    va_start(args, format);
    const int written = vsnprintf(
        buffer + used,
        capacity - used,
        format,
        args);
    va_end(args);

    if (written < 0 || static_cast<size_t>(written) >= capacity - used)
        return false;

    used += static_cast<size_t>(written);
    return true;
}

const char *eventTypeName(Dashboard::EventType type)
{
    switch (type)
    {
    case Dashboard::EventType::PRESENCE_DETECTED:
        return "PRESENCE_DETECTED";
    case Dashboard::EventType::DEPARTED:
        return "DEPARTED";
    case Dashboard::EventType::BUZZER_STARTED:
        return "BUZZER_STARTED";
    case Dashboard::EventType::BUZZER_FINISHED:
        return "BUZZER_FINISHED";
    }

    return "UNKNOWN";
}

const char *detectionStateName(Detection::State state)
{
    switch (state)
    {
    case Detection::State::CLEAR:
        return "CLEAR";
    case Detection::State::CONFIRMING:
        return "CONFIRMING";
    case Detection::State::PRESENT:
        return "PRESENT";
    }

    return "CLEAR";
}

void handleStatus()
{
    Dashboard::StatusSnapshot status;
    portENTER_CRITICAL(&statusMux);
    status = sharedStatus;
    portEXIT_CRITICAL(&statusMux);

    char distance[24];
    char lastDetection[24];
    char lastDeparture[24];
    char rssi[16];
    snprintf(
        distance,
        sizeof(distance),
        status.distanceValid ? "%.1f" : "null",
        static_cast<double>(status.distanceCm));
    snprintf(
        lastDetection,
        sizeof(lastDetection),
        status.hasLastDetection ? "%llu" : "null",
        static_cast<unsigned long long>(status.lastDetectionUptimeMs));
    snprintf(
        lastDeparture,
        sizeof(lastDeparture),
        status.hasLastDeparture ? "%llu" : "null",
        static_cast<unsigned long long>(status.lastDepartureUptimeMs));
    snprintf(
        rssi,
        sizeof(rssi),
        status.wifiConnected ? "%ld" : "null",
        static_cast<long>(status.wifiRssiDbm));

    char payload[384];
    snprintf(
        payload,
        sizeof(payload),
        "{\"uptime_ms\":%llu,"
        "\"detection\":{\"state\":\"%s\",\"confirmation_samples\":%u,\"distance_cm\":%s,"
        "\"distance_valid\":%s,\"threshold_cm\":%.1f,"
        "\"confirmed_total\":%lu,\"last_detection_uptime_ms\":%s,"
        "\"last_departure_uptime_ms\":%s},"
        "\"buzzer\":{\"state\":\"%s\"},"
        "\"wifi\":{\"connected\":%s,\"rssi_dbm\":%s}}",
        static_cast<unsigned long long>(status.uptimeMs),
        detectionStateName(status.detectionState),
        static_cast<unsigned>(status.confirmationSamples),
        distance,
        status.distanceValid ? "true" : "false",
        Detection::DISTANCE_THRESHOLD_CM,
        static_cast<unsigned long>(status.confirmedTotal),
        lastDetection,
        lastDeparture,
        status.buzzerPlaying ? "PLAYING" : "IDLE",
        status.wifiConnected ? "true" : "false",
        rssi);

    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", payload);
}

void handleEvents()
{
    size_t count;
    portENTER_CRITICAL(&eventMux);
    count = eventCount;
    const size_t firstIndex =
        eventCount == EVENT_CAPACITY ? eventWriteIndex : 0;
    for (size_t i = 0; i < count; ++i)
    {
        eventScratch[i] =
            sharedEvents[(firstIndex + i) % EVENT_CAPACITY];
    }
    portEXIT_CRITICAL(&eventMux);

    size_t used = 0;
    bool valid = appendFormat(
        eventPayload,
        sizeof(eventPayload),
        used,
        "{\"count\":%u,\"events\":[",
        static_cast<unsigned>(count));

    for (size_t i = 0; valid && i < count; ++i)
    {
        char distance[24];
        snprintf(
            distance,
            sizeof(distance),
            eventScratch[i].distanceValid ? "%.1f" : "null",
            static_cast<double>(eventScratch[i].distanceCm));
        valid = appendFormat(
            eventPayload,
            sizeof(eventPayload),
            used,
            "%s{\"id\":%lu,\"type\":\"%s\",\"uptime_ms\":%llu,"
            "\"distance_cm\":%s}",
            i == 0 ? "" : ",",
            static_cast<unsigned long>(eventScratch[i].id),
            eventTypeName(eventScratch[i].type),
            static_cast<unsigned long long>(eventScratch[i].uptimeMs),
            distance);
    }

    valid = valid && appendFormat(
        eventPayload,
        sizeof(eventPayload),
        used,
        "]}");

    server.sendHeader("Cache-Control", "no-store");
    if (!valid)
    {
        server.send(500, "text/plain", "Event response overflow");
        return;
    }

    server.send(200, "application/json", eventPayload);
}

void streamFile(const char *path, const char *contentType)
{
    if (!filesystemReady)
    {
        server.send(503, "text/plain", "Dashboard filesystem unavailable");
        return;
    }

    File file = LittleFS.open(path, "r");
    if (!file || file.isDirectory())
    {
        server.send(404, "text/plain", "File not found");
        return;
    }

    server.sendHeader("Cache-Control", "no-cache");
    server.streamFile(file, contentType);
}

void registerRoutes()
{
    server.on("/api/status", HTTP_GET, handleStatus);
    server.on("/api/events", HTTP_GET, handleEvents);

    server.on("/", HTTP_GET, []()
    {
        streamFile("/index.html", "text/html; charset=utf-8");
    });

    server.on("/index.html", HTTP_GET, []()
    {
        streamFile("/index.html", "text/html; charset=utf-8");
    });

    server.on("/style.css", HTTP_GET, []()
    {
        streamFile("/style.css", "text/css; charset=utf-8");
    });

    server.on("/app.js", HTTP_GET, []()
    {
        streamFile("/app.js", "text/javascript; charset=utf-8");
    });

    server.on("/pigeon-emblem.svg", HTTP_GET, []()
    {
        streamFile("/pigeon-emblem.svg", "image/svg+xml");
    });

    server.onNotFound([]()
    {
        server.send(404, "text/plain", "Not found");
    });
}

void serverTask(void *)
{
    filesystemReady = LittleFS.begin(false);
    if (filesystemReady)
    {
        Serial.printf(
            "LittleFS mounted: %u bytes total, %u bytes used\n",
            static_cast<unsigned>(LittleFS.totalBytes()),
            static_cast<unsigned>(LittleFS.usedBytes()));
    }
    else
    {
        Serial.println("ERROR: LittleFS mount failed; automatic format disabled");
    }

    registerRoutes();
    uint32_t lastDiagnosticsMs = millis();

    for (;;)
    {
        if (!serverStarted && WiFi.status() == WL_CONNECTED)
        {
            server.begin();
            serverStarted = true;
            Serial.printf("Dashboard HTTP server listening on port %u\n", HTTP_PORT);
            const IPAddress ip = WiFi.localIP();
            Serial.printf(
                "Dashboard URL: http://%u.%u.%u.%u/\n",
                ip[0],
                ip[1],
                ip[2],
                ip[3]);
            Serial.printf(
                "HTTP task stack high-water mark: %u\n",
                static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
        }

        if (serverStarted)
        {
            server.handleClient();

            if (millis() - lastDiagnosticsMs >= 30000)
            {
                Serial.printf(
                    "Dashboard runtime: free heap %u bytes; HTTP task stack high-water %u\n",
                    static_cast<unsigned>(ESP.getFreeHeap()),
                    static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
                lastDiagnosticsMs = millis();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
}

namespace Dashboard
{
void begin()
{
    const BaseType_t result = xTaskCreate(
        serverTask,
        "pnd_http",
        SERVER_TASK_STACK_BYTES,
        nullptr,
        SERVER_TASK_PRIORITY,
        nullptr);

    if (result != pdPASS)
    {
        Serial.println("ERROR: Could not start dashboard server task");
    }
}

void publishStatus(const StatusSnapshot &status)
{
    portENTER_CRITICAL(&statusMux);
    sharedStatus = status;
    portEXIT_CRITICAL(&statusMux);
}

void recordEvent(EventType type, float distanceCm, bool distanceValid)
{
    const EventRecord record = {
        0,
        type,
        static_cast<uint64_t>(esp_timer_get_time() / 1000ULL),
        distanceCm,
        distanceValid
    };

    portENTER_CRITICAL(&eventMux);
    EventRecord stored = record;
    stored.id = nextEventId++;
    sharedEvents[eventWriteIndex] = stored;
    eventWriteIndex = (eventWriteIndex + 1) % EVENT_CAPACITY;
    if (eventCount < EVENT_CAPACITY)
        ++eventCount;
    portEXIT_CRITICAL(&eventMux);
}
}
