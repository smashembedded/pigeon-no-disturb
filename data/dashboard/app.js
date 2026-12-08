(() => {
  "use strict";

  const SAMPLE_MS = 1000;
  const HISTORY_LIMIT = 60;
  const EVENT_LIMIT = 24;
  const BUZZER_DURATION_MS = 3200;
  const startTime = Date.now();
  const query = new URLSearchParams(window.location.search);
  const localPreview = window.location.protocol === "file:" ||
    window.location.hostname === "localhost" ||
    window.location.hostname === "127.0.0.1";
  const simulationMode = query.get("mode") === "sim" ||
    (query.get("mode") !== "live" && localPreview);
  const history = [];
  const events = [];
  const seenEventIds = new Set();
  const state = {
    detection: "CLEAR",
    confirmationSamples: 0,
    totalDetections: 0,
    lastDetection: null,
    lastDeparture: null,
    buzzerUntil: 0,
    sampleIndex: 0,
    currentDistance: null,
    distanceValid: false,
    uptimeMs: 0,
    wifiConnected: false,
    wifiRssi: null,
    thresholdCm: 30,
    apiAvailable: false,
    buzzerPlaying: false
  };

  const el = (id) => document.getElementById(id);
  const ui = {
    statePanel: el("state-panel"),
    stateValue: el("detection-state"),
    stateChip: el("state-chip-label"),
    stateDescription: el("state-description"),
    distance: el("distance-value"),
    meter: el("meter-fill"),
    confirmation: el("confirmation-count"),
    confirmBars: [el("confirm-1"), el("confirm-2"), el("confirm-3")],
    buzzer: el("buzzer-state"),
    buzzerDetail: el("buzzer-detail"),
    buzzerPanel: el("buzzer-state").closest(".metric-panel"),
    total: el("detection-total"),
    lastDetection: el("last-detection"),
    lastDeparture: el("last-departure"),
    uptime: el("uptime"),
    wifi: el("wifi-rssi"),
    threshold: el("threshold-value"),
    meterThreshold: el("meter-threshold"),
    footerMode: el("footer-mode"),
    signalBars: el("signal-bars").children,
    connection: el("connection-label"),
    modeLabel: el("mode-label"),
    sourceMode: el("source-mode"),
    onlineLamp: el("online-lamp"),
    events: el("events-list"),
    eventCount: el("event-count"),
    chartLine: el("chart-line"),
    chartArea: el("chart-area"),
    chartDot: el("chart-current-dot"),
    chartCurrent: el("chart-current")
  };

  function seededNoise(index, salt = 0) {
    const value = Math.sin((index + 1) * 12.9898 + salt * 78.233) * 43758.5453;
    return (value - Math.floor(value)) * 2 - 1;
  }

  function measurementAt(index) {
    const cycle = index % 54;
    let distance;
    if (cycle < 14) {
      distance = 69 + seededNoise(index, 1) * 24;
    } else if (cycle < 19) {
      const approach = [48, 39, 33, 28, 24][cycle - 14];
      distance = approach + seededNoise(index, 2) * 1.4;
    } else if (cycle < 32) {
      distance = 20 + seededNoise(index, 3) * 5.5;
    } else if (cycle < 37) {
      const departure = [33, 39, 48, 61, 75][cycle - 32];
      distance = departure + seededNoise(index, 4) * 2;
    } else {
      distance = 77 + seededNoise(index, 5) * 25;
    }
    return Math.max(2, Math.min(120, distance));
  }

  function formatClock(date = new Date()) {
    return new Intl.DateTimeFormat(undefined, { hour: "2-digit", minute: "2-digit", second: "2-digit", hour12: false }).format(date);
  }

  function formatUptime(milliseconds) {
    const totalSeconds = Math.floor(milliseconds / 1000);
    const hours = Math.floor(totalSeconds / 3600);
    const minutes = Math.floor((totalSeconds % 3600) / 60);
    const seconds = totalSeconds % 60;
    return [hours, minutes, seconds].map((part) => String(part).padStart(2, "0")).join(":");
  }

  function addEvent(type, label, distance) {
    events.unshift({ type, label, distance, time: new Date() });
    if (events.length > EVENT_LIMIT) events.pop();
    renderEvents();
  }

  function renderEvents() {
    ui.eventCount.textContent = String(events.length).padStart(2, "0") + " LOGGED";
    if (!events.length) {
      ui.events.innerHTML = '<div class="empty-events">Waiting for first sensor event<span>SIMULATION STARTING</span></div>';
      return;
    }
    const symbols = { presence: "+", departure: "−", confirm: "◇", buzzer: "♪" };
    ui.events.innerHTML = events.map((event) => {
      const distanceText = event.distance.toFixed(1) + " cm";
      const eventTime = event.uptimeMs === undefined
        ? formatClock(event.time)
        : "T+" + formatUptime(event.uptimeMs);
      return '<div class="event-row ' + event.type + '">' +
        '<span class="event-symbol" aria-hidden="true">' + symbols[event.type] + '</span>' +
        '<div><div class="event-name">' + event.label + '</div><div class="event-meta">RANGE ' + distanceText + '</div></div>' +
        '<time class="event-time">' + eventTime + '</time></div>';
    }).join("");
  }

  function transition(distance, now) {
    const detected = distance <= 30;
    if (state.detection === "CLEAR" && detected) {
      state.detection = "CONFIRMING";
      state.confirmationSamples = 1;
      addEvent("confirm", "CONFIRMATION STARTED", distance);
    } else if (state.detection === "CONFIRMING" && detected) {
      state.confirmationSamples += 1;
      if (state.confirmationSamples >= 3) {
        state.detection = "PRESENT";
        state.confirmationSamples = 0;
        state.totalDetections += 1;
        state.lastDetection = now;
        state.buzzerUntil = now.getTime() + BUZZER_DURATION_MS;
        addEvent("presence", "PRESENCE_DETECTED", distance);
        addEvent("buzzer", "BUZZER ACTIVATED", distance);
      }
    } else if (state.detection === "CONFIRMING" && !detected) {
      state.detection = "CLEAR";
      state.confirmationSamples = 0;
      addEvent("confirm", "CONFIRMATION RESET", distance);
    } else if (state.detection === "PRESENT" && !detected) {
      state.detection = "CLEAR";
      state.lastDeparture = now;
      addEvent("departure", "DEPARTED", distance);
    }
  }

  function renderChart() {
    const width = 828;
    const top = 25;
    const bottom = 225;
    const maxDistance = 120;
    const points = history.map((sample, index) => {
      const x = 52 + (history.length === 1 ? width : index / (HISTORY_LIMIT - 1) * width);
      const y = bottom - (sample.distance / maxDistance) * (bottom - top);
      return [x, y];
    });
    const pointString = points.map(([x, y]) => x.toFixed(1) + "," + y.toFixed(1)).join(" ");
    ui.chartLine.setAttribute("points", pointString);
    if (points.length) {
      const last = points[points.length - 1];
      const coordinatePairs = points.map(([x, y]) => x.toFixed(1) + " " + y.toFixed(1)).join(" L ");
      ui.chartDot.setAttribute("cx", last[0].toFixed(1));
      ui.chartDot.setAttribute("cy", last[1].toFixed(1));
      ui.chartArea.setAttribute("d", "M " + points[0][0].toFixed(1) + " " + bottom + " L " + coordinatePairs + " L " + last[0].toFixed(1) + " " + bottom + " Z");
    }
  }

  function render() {
    const sample = history[history.length - 1];
    const now = Date.now();
    const ready = simulationMode || state.apiAvailable;
    const shownState = ready ? state.detection : "NO DATA";
    ui.statePanel.dataset.state = ready ? state.detection : "CLEAR";
    ui.stateValue.textContent = shownState;
    ui.stateChip.textContent = ready ? state.detection : "OFFLINE";
    ui.stateDescription.textContent = !ready
      ? "Device API unavailable. No simulated values are shown in live mode."
      : state.detection === "PRESENT"
        ? "Presence confirmed. Deterrent sequence has been triggered."
        : state.detection === "CONFIRMING"
          ? "Target in range. Verifying consecutive sensor readings."
          : "Monitoring range is clear. Sensor scan active.";
    const displayedDistance = simulationMode
      ? (sample ? sample.distance : null)
      : state.distanceValid ? state.currentDistance : null;
    ui.distance.textContent = displayedDistance === null ? "--.-" : displayedDistance.toFixed(1);
    ui.threshold.textContent = state.thresholdCm.toFixed(1);
    ui.meterThreshold.textContent = state.thresholdCm.toFixed(0) + " cm";
    ui.meter.style.width = displayedDistance === null
      ? "0%"
      : Math.min(100, displayedDistance / 120 * 100) + "%";
    ui.confirmation.textContent = state.confirmationSamples + " / 3";
    ui.confirmBars.forEach((bar, index) => bar.classList.toggle("active", index < state.confirmationSamples));
    const buzzerPlaying = simulationMode ? now < state.buzzerUntil : state.buzzerPlaying;
    ui.buzzer.textContent = ready ? (buzzerPlaying ? "PLAYING" : "IDLE") : "—";
    ui.buzzerDetail.textContent = !ready
      ? "Waiting for device telemetry"
      : buzzerPlaying ? "Confirmed presence response" : "Acoustic deterrent ready";
    ui.buzzerPanel.classList.toggle("playing", buzzerPlaying);
    ui.total.textContent = ready ? String(state.totalDetections).padStart(2, "0") : "--";
    ui.lastDetection.textContent = simulationMode
      ? (state.lastDetection ? formatClock(state.lastDetection) : "—")
      : state.lastDetection === null ? "—" : "T+" + formatUptime(state.lastDetection);
    ui.lastDeparture.textContent = simulationMode
      ? (state.lastDeparture ? formatClock(state.lastDeparture) : "—")
      : state.lastDeparture === null ? "—" : "T+" + formatUptime(state.lastDeparture);
    ui.uptime.textContent = ready
      ? formatUptime(simulationMode ? now - startTime : state.uptimeMs)
      : "--:--:--";

    const cyclePosition = state.sampleIndex % 54;
    const offline = simulationMode
      ? cyclePosition >= 37 && cyclePosition < 40
      : !state.apiAvailable || !state.wifiConnected;
    const connection = ui.connection.closest(".connection-status");
    ui.connection.textContent = !state.apiAvailable && !simulationMode
      ? "API OFFLINE"
      : offline ? "WI-FI OFFLINE" : "ONLINE";
    ui.onlineLamp.classList.toggle("offline", offline);
    connection.classList.toggle("offline", offline);
    const rssi = simulationMode
      ? offline ? null : Math.round(-43 - (seededNoise(state.sampleIndex, 8) + 1) * 10)
      : state.apiAvailable && state.wifiConnected ? state.wifiRssi : null;
    ui.wifi.textContent = rssi === null ? "—" : String(rssi);
    Array.from(ui.signalBars).forEach((bar, index) => bar.classList.toggle("active", rssi !== null && index < (rssi > -50 ? 5 : rssi > -58 ? 4 : 3)));
    if (displayedDistance === null) {
      ui.chartCurrent.textContent = ready ? "NO ECHO" : "--.- cm";
    } else {
      ui.chartCurrent.textContent = displayedDistance.toFixed(1) + " cm";
    }
    renderChart();
  }

  function tick() {
    const now = new Date();
    const distance = measurementAt(state.sampleIndex);
    transition(distance, now);
    state.currentDistance = distance;
    state.distanceValid = true;
    history.push({ time: now, distance });
    if (history.length > HISTORY_LIMIT) history.shift();
    state.sampleIndex += 1;
    render();
  }

  function liveEventType(type) {
    if (type === "PRESENCE_DETECTED") return "presence";
    if (type === "DEPARTED") return "departure";
    return "buzzer";
  }

  function ingestLiveEvents(response) {
    if (!Array.isArray(response.events)) return;
    response.events.forEach((event) => {
      if (seenEventIds.has(event.id)) return;
      seenEventIds.add(event.id);
      events.unshift({
        id: event.id,
        type: liveEventType(event.type),
        label: event.type,
        distance: Number.isFinite(event.distance_cm) ? event.distance_cm : 0,
        uptimeMs: event.uptime_ms
      });
    });
    while (events.length > EVENT_LIMIT) {
      const removed = events.pop();
      if (removed.id !== undefined) seenEventIds.delete(removed.id);
    }
    renderEvents();
  }

  async function requestJson(path) {
    const controller = new AbortController();
    const timeout = window.setTimeout(() => controller.abort(), 2500);
    try {
      const response = await fetch(path, { cache: "no-store", signal: controller.signal });
      if (!response.ok) throw new Error("HTTP " + response.status);
      return await response.json();
    } finally {
      window.clearTimeout(timeout);
    }
  }

  let statusRequestActive = false;
  async function pollStatus() {
    if (statusRequestActive) return;
    statusRequestActive = true;
    try {
      const response = await requestJson("/api/status");
      const detection = response.detection;
      if (!detection || !response.wifi || !response.buzzer) throw new Error("Invalid status payload");
      state.apiAvailable = true;
      state.detection = detection.state;
      state.confirmationSamples = Number(detection.confirmation_samples) || 0;
      state.currentDistance = detection.distance_valid && Number.isFinite(detection.distance_cm)
        ? detection.distance_cm
        : null;
      state.distanceValid = state.currentDistance !== null;
      state.thresholdCm = Number.isFinite(detection.threshold_cm)
        ? detection.threshold_cm : 30;
      state.totalDetections = Number(detection.confirmed_total) || 0;
      state.lastDetection = detection.last_detection_uptime_ms === null
        ? null : Number(detection.last_detection_uptime_ms);
      state.lastDeparture = detection.last_departure_uptime_ms === null
        ? null : Number(detection.last_departure_uptime_ms);
      state.buzzerPlaying = response.buzzer.state === "PLAYING";
      state.uptimeMs = Number(response.uptime_ms) || 0;
      state.wifiConnected = Boolean(response.wifi.connected);
      state.wifiRssi = Number.isFinite(response.wifi.rssi_dbm) ? response.wifi.rssi_dbm : null;
      if (state.distanceValid) {
        history.push({ time: new Date(), distance: state.currentDistance });
        if (history.length > HISTORY_LIMIT) history.shift();
      }
      render();
    } catch (error) {
      state.apiAvailable = false;
      render();
    } finally {
      statusRequestActive = false;
    }
  }

  let eventsRequestActive = false;
  async function pollEvents() {
    if (eventsRequestActive) return;
    eventsRequestActive = true;
    try {
      ingestLiveEvents(await requestJson("/api/events"));
    } catch (error) {
      // Status connectivity is shown independently; event failures can retry on the next poll.
    } finally {
      eventsRequestActive = false;
    }
  }

  if (simulationMode) {
    ui.modeLabel.textContent = "SIMULATION MODE";
    ui.sourceMode.textContent = "Local simulation";
    ui.footerMode.innerHTML = 'LOCAL PREVIEW <i></i> SIMULATION ACTIVE';
    tick();
    window.setInterval(tick, SAMPLE_MS);
  } else {
    ui.modeLabel.textContent = "LIVE DEVICE";
    ui.sourceMode.textContent = "Live telemetry";
    ui.footerMode.innerHTML = 'ESP32 DEVICE <i></i> LIVE TELEMETRY';
    state.apiAvailable = false;
    render();
    pollStatus();
    pollEvents();
    window.setInterval(pollStatus, SAMPLE_MS);
    window.setInterval(pollEvents, 3000);
  }
})();
