# LiveLeaf: Automatic Irrigation IoT Device

Firmware for **LiveLeaf**, an ESP32-based smart plant-care device. It measures air temperature, humidity, ambient light, soil moisture and water-tank level, shows the state on a 16x2 LCD, exposes the readings over a small HTTP/JSON API on the local network, and keeps a **Socket.IO (WebSocket) connection to a backend server** for remote reads and commands, so that the mobile app, backend and AI services can build on top of it. A relay-driven water pump is part of the hardware design.

> **Project stage: prototype / showcase, not production.** Several parts are under construction (for example, the pump command arrives over the server link but does not drive the relay yet).
>
> **How to read this document.** It describes what the code in the latest snapshot does **today** (see [§18](#18-revision-history) for what changed). Everything else is marked:
> ✅ implemented · 🟡 present but not wired · 🚧 under construction (planned, not in the code yet) · ➖ out of scope for the prototype · 💡 proposal (needs team agreement)

---

## Table of contents

1. [Status at a glance](#1-status-at-a-glance)
2. [System architecture](#2-system-architecture)
3. [Hardware and pin map](#3-hardware-and-pin-map)
4. [Repository layout and tech stack](#4-repository-layout-and-tech-stack)
5. [Device pipeline: boot to steady state](#5-device-pipeline-boot-to-steady-state)
6. [Wi-Fi provisioning and network modes](#6-wi-fi-provisioning-and-network-modes)
7. [Sensor data pipeline](#7-sensor-data-pipeline)
8. [HTTP API reference](#8-http-api-reference)
9. [Firmware controllers and drivers reference](#9-firmware-controllers-and-drivers-reference)
10. [Extending the firmware](#10-extending-the-firmware)
11. [Integration guide: Mobile client](#11-integration-guide-mobile-client)
12. [Integration guide: Backend](#12-integration-guide-backend)
13. [Integration guide: AI engineering](#13-integration-guide-ai-engineering)
14. [Build, flash and debug](#14-build-flash-and-debug)
15. [Troubleshooting and LCD reference](#15-troubleshooting-and-lcd-reference)
16. [Known issues and technical debt](#16-known-issues-and-technical-debt)
17. [Proposed roadmap and API additions](#17-proposed-roadmap-and-api-additions)
18. [Revision history](#18-revision-history)

**Where should I start?**

| You are... | Read first |
|---|---|
| Mobile developer | [§6](#6-wi-fi-provisioning-and-network-modes), [§8](#8-http-api-reference), [§11](#11-integration-guide-mobile-client) |
| Backend developer | [§2](#2-system-architecture), [§8](#8-http-api-reference), [§12](#12-integration-guide-backend) |
| AI engineer | [§7](#7-sensor-data-pipeline), [§13](#13-integration-guide-ai-engineering) |
| Firmware developer | [§4](#4-repository-layout-and-tech-stack), [§5](#5-device-pipeline-boot-to-steady-state), [§9](#9-firmware-controllers-and-drivers-reference), [§14](#14-build-flash-and-debug) |

---

## 1. Status at a glance

| Capability | Status | Notes |
|---|---|---|
| Read temperature and humidity (DHT11) | ✅ | On demand, `dht11_read()` |
| Read light, soil moisture, tank level (ADC1) | ✅ | Raw 12-bit values, on demand |
| 16x2 LCD status UI | ✅ | Rotates through 5 metrics every 3 s |
| Buzzer startup beeps | ✅ | 2 beeps at boot |
| First-time Wi-Fi setup via SoftAP and web page | ✅ | SSID `LiveLeaf Setup` |
| Station (STA) mode with credentials from NVS | ✅ | Up to 5 retries, then falls back to the SoftAP (new, **not verified on hardware**, see [§6.3](#63-sta-connection-behavior)) |
| Web dashboard (`GET /`) | ✅ | Served from FATFS, polls `/data` every 3 s. Now also contains the Wi-Fi and token forms |
| REST endpoint `GET /data` | ✅ | JSON, CORS `*` |
| REST endpoint `POST /setup/wifi` | ✅ | Needs reboot to apply; see [known issues](#16-known-issues-and-technical-debt) |
| Token + backend IP provisioning (`POST /setup/token`) | ✅ | Saves `token` and `ip` in NVS. Used on the next Wi-Fi connect ([§8.5](#85-post-setuptoken)) |
| Server link: Socket.IO v4 over WebSocket (`ws.c`) | ✅ | Connects to `ws://<ip>:5000`, answers pings, handles `device_command`, emits `sensor_data` ([§8.6](#86-socketio-server-link-websocket)) |
| Telemetry push to the server | 🟡 | Only **on request** (`push_sensor_val` command). No periodic push |
| Pump relay driver (`relay_init`, `start_watering`) | 🟡 | Code exists but is **never called** yet |
| **Automatic irrigation logic** | 🚧 | No control loop yet |
| Remote pump control | 🟡 | The `pump_on` command is received and **only logged**; the relay is not driven. No HTTP route |
| Authentication / TLS on the local API | ➖ | Plain HTTP, open access (acceptable for the prototype) |
| OTA updates | 🟡 | Partitions reserved (`ota_0`, `ota_1`), no OTA code |
| Low-water alert LED | 🟡 | Logic is commented out in `water_level.c` |
| Time source (SNTP/RTC) and device ID in messages | 🚧 | Readings carry no timestamp or ID; the token is the only identity |

---

## 2. System architecture

### 2.1 What exists today (firmware)

```mermaid
flowchart LR
    subgraph IN["Sensors"]
        DHT["DHT11 temp + humidity<br/>GPIO4"]
        LDR["LDR light<br/>GPIO34 - ADC1 CH6"]
        SOIL["Soil moisture<br/>GPIO32 - ADC1 CH4"]
        TANK["Water level<br/>GPIO35 - ADC1 CH7"]
    end

    subgraph FW["ESP32 firmware (ESP-IDF)"]
        SENS["Sensor drivers<br/>main/sensors"]
        STATUS["Status task<br/>LCD pages every 3 s"]
        WSC["Socket.IO client - ws.c<br/>telemetry on request, commands in"]
        WEB["HTTP server :80<br/>GET / , GET /data , POST /setup/wifi , POST /setup/token"]
        NVS[("NVS<br/>ssid, pwd, wifi_setup, token, ip")]
        FAT[("FATFS /static<br/>setup.html, dashboard.html")]
        WIFI["Wi-Fi<br/>SoftAP setup or STA normal"]
    end

    subgraph OUT["Local outputs"]
        LCD["LCD 16x2"]
        BUZ["Buzzer GPIO13"]
        LED["LEDs GPIO2 / 14 / 27"]
        RELAY["Relay GPIO26"] -.->|"not wired into app yet"| PUMP["Water pump"]
    end

    CLIENT["Mobile app / browser"] <-->|"HTTP over Wi-Fi LAN"| WEB
    SERVER["Backend server :5000<br/>Socket.IO v4"] <-->|"ws:// over Wi-Fi"| WSC

    DHT --> SENS
    LDR --> SENS
    SOIL --> SENS
    TANK --> SENS
    SENS --> STATUS --> LCD
    SENS --> WEB
    SENS --> WSC
    WEB <--> NVS
    NVS --> WSC
    WEB --> FAT
    NVS --> WIFI
    WIFI --- WEB
```

Key architectural facts for other teams:

- The device is **both** a local HTTP server (clients on the same Wi-Fi network request data) **and** a Socket.IO client that connects out to the backend. Over that link the server asks for data and the device answers; nothing is pushed on a timer.
- Sensors are read **on demand** (each `GET /data` and each `push_sensor_val` command triggers fresh reads, and the LCD task reads its own). Nothing is buffered, logged or timestamped on the device.
- All state that must survive a reboot is five NVS keys (Wi-Fi credentials, a setup flag, and the backend `token` and `ip`).

### 2.2 End-to-end picture (prototype)

The device keeps a **Socket.IO (WebSocket) connection to the backend server**:

- The **token** and the **backend IP** are given to the device through `POST /setup/token` and stored in NVS. The connection is opened after Wi-Fi associates ([§8.6](#86-socketio-server-link-websocket)).
- The **server pulls** by sending `device_command` events (for example `push_sensor_val`) and the **device pushes** the answer as a `sensor_data` event. In the code, "interrupt" means these server-initiated commands (log prefix `INTERRUPT:`), not hardware GPIO interrupts.
- The mobile app provisions the device over the local HTTP API and shows data coming from the backend. How the app talks to the backend is outside this firmware repository.

The full message protocol is in [§8.6](#86-socketio-server-link-websocket). The pump command is not wired to the relay yet, and telemetry is sent only when requested.

```mermaid
flowchart LR
    D["LiveLeaf device"] <-->|"Socket.IO v4 over ws:// port 5000: sensor_data up, device_command down"| B["Backend"]
    D <-->|"HTTP on LAN: setup + local /data (today)"| M["Mobile app"]
    M -- "HTTPS + user auth" --> B
    B --> DB[("Time-series DB")]
    DB --> AI["AI service"]
    AI -- "advice / setpoints" --> B
```

See [§12](#12-integration-guide-backend) for what the backend side needs to prepare.

---

## 3. Hardware and pin map

Target chip: **ESP32** (`IDF_TARGET=esp32`). The repo's VS Code config references the `esp32-wrover-kit-3.3v` OpenOCD profile, but the exact dev-board model is not recorded in the repo.

| Function | Part | GPIO | Details |
|---|---|---|---|
| Temperature + humidity | DHT11 | **4** | Single-wire; needs a pull-up on the data line (most DHT11 breakout boards include it) |
| Light level | LDR in a voltage divider | **34** | ADC1 channel 6, input-only pin |
| Water tank level | Analog water-level sensor | **35** | ADC1 channel 7, input-only pin |
| Soil moisture | Analog soil sensor | **32** | ADC1 channel 4 |
| Pump relay | Relay module, **active-low** | **26** | Open-drain output; `0` = relay ON, `1` (released) = OFF |
| Buzzer | Buzzer driven by a plain GPIO level | **13** | `1` = sounding (use an *active* buzzer) |
| Red LED | LED | **14** | Toggled while watering (`start_watering()`) |
| Yellow LED | LED | **27** | Reserved for a low-water alert (logic commented out) |
| Onboard LED | LED | **2** | Configured as output, never driven |
| LCD 16x2 (HD44780), 4-bit mode | HD44780-compatible | **19, 18, 17, 16, 23, 22** | Passed in this order to `lcd_bus_gpio4_create(...)` in `devices/lcd.c`. The mapping of these six GPIOs to RS / E / D4-D7 is defined by the `jef-sure/hd44780` component, so **check its header before wiring** |

**Analog front end**

- All analog sensors use **ADC1** (safe to use while Wi-Fi is active, unlike ADC2).
- Channels are configured with `ADC_ATTEN_DB_12` and the default bit width (12-bit). Raw values run from **0 to 4095** and usable input is up to roughly 3.1 V.
- No ADC calibration (`esp_adc_cali`) is applied. Values are uncalibrated and slightly non-linear.

**Relay wiring note (from source comments).** The relay input is driven in open-drain mode with the internal pull-up disabled. The relay module must provide its own pull-up (to 5 V) so that "released" means OFF. Do not enable the ESP32 internal pull-up on this pin.

**Pin-conflict warnings to check on your board**

- On **WROVER modules with PSRAM**, GPIO16 and GPIO17 are used internally by the PSRAM and are not available for the LCD.
- GPIO13 and GPIO14 are **JTAG** pins (MTCK, MTMS). Using JTAG debugging conflicts with the buzzer and red LED.

---

## 4. Repository layout and tech stack

```
liveleaf/
├── CMakeLists.txt              # ESP-IDF project (project name: liveleaf)
├── partitions.csv              # Custom partition table (4 MB flash layout)
├── dependencies.lock           # Pinned managed components (IDF 6.1.0, target esp32)
├── .devcontainer/              # Docker dev container (espressif/idf image)
├── .vscode/                    # Editor config (machine-specific paths, see §16)
└── main/
    ├── main.c                  # app_main(): boot sequence
    ├── CMakeLists.txt          # Sources, REQUIRES, FATFS image creation
    ├── idf_component.yml       # Managed dependencies
    ├── app/main_app.[ch]       # start_app(), status task, Metrics_t
    ├── sensors/                # adc.c, dht11.c, ldr.c, soil_sensor.c, water_level.c
    ├── devices/                # lcd.c, buzzer.c, led.c, water_pump.c
    ├── fs/                     # fatfs_driver.c (read-only /static), nvs_driver.c
    ├── wifi/                   # driver.c (netif/events/DHCP), ap.c (SoftAP), sta.c (station)
    ├── webserver/              # app.c (server + helpers), controller.c (handlers),
    │                           # routes.h (URI table), controler.h (handler decls),
    │                           # ws.c (Socket.IO / WebSocket client to the backend)
    └── storage/                # setup.html, dashboard.html -> flashed to FATFS
```

> The handler header is spelled `controler.h` (one `l`). Keep that spelling when including it.

**Tech stack**

| Item | Value |
|---|---|
| Language / framework | C, ESP-IDF **6.1.0** (pinned in `dependencies.lock`), FreeRTOS |
| Build | CMake ≥ 3.22, `idf.py` |
| Target / flash | `esp32`, **4 MB** flash layout |
| Managed components | `espressif/cjson` 1.7.19~2, `esp-idf-lib/dht` 1.2.0, `jef-sure/hd44780` 0.1.2, `espressif/esp_websocket_client` 1.8.0 |
| Declared but unused | `espp/dns_server` 1.3.10 (captive portal not wired), `vgerwen/lcd1602` 1.1.0 |
| Min IDF in manifest | `>=4.1.0`, but `hd44780` needs `>=5.3`, so treat **5.3+ as the floor** and use 6.1 as the reference |

**Flash partition table** (`partitions.csv`)

| Name | Type / subtype | Offset | Size | Purpose |
|---|---|---|---|---|
| `nvs` | data / nvs | 0xA000 | 12 KB | Wi-Fi credentials, setup flag, backend token and IP |
| `otadata` | data / ota | 0xD000 | 8 KB | OTA state (OTA unused today) |
| `phy_init` | data / phy | 0xF000 | 4 KB | RF calibration data |
| `ota_0` | app / ota_0 | 0x10000 | 1 MB | Firmware slot |
| `ota_1` | app / ota_1 | 0x110000 | 1 MB | Second OTA slot (unused) |
| `data_r` | data / fat | 0x210000 | 128 KB | **`/static`**: read-only FATFS with the HTML pages |
| `data_rw` | data / fat | 0x230000 | 0x1D0000 (about 1.8 MB) | Reserved, unused (the read-write mount is commented out) |

The table ends exactly at 4 MB, so the board needs **4 MB or more** of flash.

---

## 5. Device pipeline: boot to steady state

### 5.1 Boot sequence (`main/main.c`)

```mermaid
flowchart TD
    A["app_main"] --> B["storage_setup: mount FATFS read-only at /static"]
    B --> C["nvs_init"]
    C --> D["open NVS namespace nvs"]
    D -->|"handle == 0"| X["abort"]
    D --> E["read wifi_setup flag (default 0)"]
    E --> F["start_app: LCD, buzzer, LEDs, ADC, status task"]
    F --> G{"wifi_setup == 1 ?"}
    G -->|"no"| H["start_setup_server: SoftAP 192.168.1.1"]
    G -->|"yes"| I["wifi_sta_connect: blocks until IP or retries exhausted"]
    H --> J["webserver_register: HTTP server on port 80"]
    I --> J
    J --> K["close NVS handle, app_main returns"]
```

Notes:

- `storage_setup()` and `nvs_init()` use `ESP_ERROR_CHECK`, so a missing `data_r` partition causes an **abort and reboot loop**.
- `start_app()` runs *before* Wi-Fi comes up. That is why the LCD shows boot progress first and the IP address later.
- `wifi_sta_connect()` **blocks `app_main`**. The HTTP server is not started until the connection attempt finishes (success or 5 failed retries).
- Every `lcd_print_log()` call now **blocks for 2 s**. `start_app()` prints 4 log lines, so Wi-Fi starts roughly **8 s plus the 1.5 s of beeps** after power-up.
- The server link is **not** started from `app_main`. It starts from the Wi-Fi event handler: on `WIFI_EVENT_STA_CONNECTED` it calls `app_websocket_start()`, which reads `ip` and `token` from NVS and opens the Socket.IO connection (skipped silently if `ip` is missing).
- `app_main` returns at the end. Everything afterwards runs in FreeRTOS tasks.

### 5.2 Runtime tasks

| Task | Created by | Priority | Stack | Responsibility |
|---|---|---|---|---|
| `Sensor Thread Read` (`statues_updater`) | `start_app()` | 3 | 2048 B | Cycles the LCD: Wi-Fi/IP line, then TEMP, HUMI, LAMP, SOIL, TANK (3 s each, so a **15 s** full cycle) |
| `httpd` | `httpd_start()` (default config) | ESP-IDF default | default | Serves HTTP on port 80 |
| WebSocket client task | `esp_websocket_client_start()` | library default | library default | Runs the Socket.IO connection. `device_command` events are handled in its event callback, not in the HTTP task |
| Wi-Fi / lwIP / event loop | ESP-IDF | n/a | n/a | Network stack |

The per-sensor `*_start_thread()` functions are **no-op stubs**: the periodic logging loops are commented out. There is no background sampling.

### 5.3 Startup indications

1. LCD splash: `<?> LiveLeaf` / `~ Loading ...`
2. Two beeps from the buzzer (about 1.5 s total, blocking)
3. LCD log line steps, **2 s each** (blocking): `Starting`, `webserver start`, `LED Config`, `sensors init`
4. Status task prints `Ready!` (2 s), waits 5 s, then starts the 15 s metric cycle

---

## 6. Wi-Fi provisioning and network modes

The device has two modes, selected once at boot by the NVS flag `wifi_setup`.

| | **Setup mode** (SoftAP) | **Normal mode** (Station) |
|---|---|---|
| When | `wifi_setup` missing or 0, **or** after 5 failed STA retries (fallback) | `wifi_setup == 1` |
| Network | Device creates AP `LiveLeaf Setup` | Device joins your router |
| Credentials | SSID `LiveLeaf Setup`, password `liveleaf` | From NVS (`ssid`, `pwd`) |
| Security | WPA2-PSK, PMF **required** | Accepts WPA/WPA2 or stronger. **Open networks are not supported** |
| Address | `192.168.1.1/24` (device runs DHCP) | IP from router DHCP, shown on LCD row 2 |
| AP limits | Channel 1, max **2** clients | n/a |
| `GET /` returns | `setup.html` | `dashboard.html` |
| Band | 2.4 GHz only (ESP32) | 2.4 GHz only |

### 6.1 Provisioning flow

```mermaid
sequenceDiagram
    participant U as Phone / Browser
    participant D as LiveLeaf (ESP32)
    participant R as Home router
    participant B as Backend server

    Note over D: NVS wifi_setup = 0, starts SoftAP
    U->>D: Join Wi-Fi "LiveLeaf Setup" (password "liveleaf")
    U->>D: GET http://192.168.1.1/
    D-->>U: setup.html
    U->>D: POST /setup/wifi {"ssid":"...","pwd":"..."}
    D->>D: NVS: ssid, pwd, wifi_setup=1, commit
    D-->>U: 200 "OK"
    U->>D: POST /setup/token {"token":"...","url":"backend ip"}
    D->>D: NVS: token, ip, commit
    D-->>U: 200 "OK"
    Note over U,D: Power-cycle the device (no automatic reboot)
    Note over D: wifi_setup = 1, starts STA
    D->>R: Connect (max 5 retries, then SoftAP fallback)
    R-->>D: Associated, then DHCP lease
    Note over D: LCD row 2 shows the IP
    D->>B: Socket.IO connect ws://ip:5000 (on association)
    U->>D: GET http://IP/data
```

Important behaviors:

- **There is no captive portal.** The user must open `http://192.168.1.1/` manually. (`espp/dns_server` is a dependency and a DHCP option-114 snippet exists, but both are commented out or unused.)
- **There is no automatic reboot** after saving credentials. The client must tell the user to power-cycle or reset the board.
- `setup.html` has two forms: **Wi-Fi** and **Auth Token + Backend IP** ([§8.5](#85-post-setuptoken)). The dashboard page now contains the same two forms, so a provisioned device can be re-configured from the LAN. The server link only starts when Wi-Fi associates, so **reboot after saving the token too**.
- **Credentials are not validated.** `wifi_setup=1` is written as soon as the strings are saved.
- **Fallback to AP mode (new).** After the 5 failed STA retries the event handler calls `wifi_ap_setup()`, which switches the radio to the SoftAP so the user can submit new credentials. `wifi_setup` stays `1`, so after a reboot the device tries STA first again. ⚠️ **Not verified on hardware**: it re-runs `esp_wifi_init()` inside the Wi-Fi event handler ([§16](#16-known-issues-and-technical-debt)). If it does not work, erase NVS ([§14.5](#145-factory-reset--re-provisioning)).
- The device has **no mDNS**. After joining the router, find its IP on the **LCD** or in the router's DHCP client list.

### 6.2 NVS data model

Namespace: `"nvs"`.

| Key | Type | Meaning |
|---|---|---|
| `wifi_setup` | int32 | `1` = credentials stored, boot in STA mode. Missing or `0` = setup mode |
| `ssid` | string | Wi-Fi network name |
| `pwd` | string | Wi-Fi password (**stored in plaintext**) |
| `token` | string | Backend auth token (**plaintext**), written by `POST /setup/token` |
| `ip` | string | Backend host/IP, written by `POST /setup/token` from the JSON field `url` |

### 6.3 STA connection behavior

- Scan method: all channels; minimum auth threshold `WPA_WPA2_PSK`.
- On `STA_DISCONNECTED` the event handler retries up to **5** times, then sets a fail bit and **calls `wifi_ap_setup()`** (SoftAP fallback).
- On `STA_CONNECTED` (Wi-Fi association, **before** DHCP gives an IP) it calls `app_websocket_start()`.
- On `GOT_IP` the retry counter resets. The **same handler also covers later disconnects**: if the router drops the device, it gets 5 fresh retries and then, with the new fallback, **switches to the SoftAP until the next reboot**. A short router outage can therefore leave a provisioned device in setup mode (`<O>`, `192.168.1.1`) and unreachable on the LAN. There is no timer that retries STA again.

---

## 7. Sensor data pipeline

```
Physical sensor -> GPIO/ADC1 -> raw value (0-4095, or DHT11 float) -> -1 on error
     -> (a) LCD page (converted to %, OK flag)
     -> (b) GET /data JSON (raw ADC for lamp/soil/tank; physical units for temp/humi)
     -> (c) dashboard.html (converts raw to % in the browser)
```

### 7.1 Signals

| Signal | Sensor | Output of firmware | Error value | Notes |
|---|---|---|---|---|
| `temp` | DHT11 | float, °C | `-1` | DHT11 spec: 0-50 °C, about ±2 °C, 1 °C resolution |
| `humi` | DHT11 | float, %RH | `-1` | DHT11 spec: 20-90 %RH, about ±5 %RH, 1 % resolution |
| `lamp` | LDR | int, raw ADC | `-1` | Direction depends on divider wiring (see §7.3) |
| `soil` | Soil moisture | int, raw ADC | `-1` | Higher raw = drier (as the firmware and dashboard interpret it) |
| `tank` | Water level | int, raw ADC | `-1` | Direction unresolved (see §7.3) |

- `temp` and `humi` fail **together**: one DHT11 failure sets both to `-1`.
- The DHT11 can only be sampled about once per second; reading it more often returns errors.
- Each `GET /data` performs **fresh blocking reads**. There is no cache.

### 7.2 Conversions as implemented today

`P(x) = x / 4095 * 100`

| Metric | LCD shows | Dashboard shows | LCD "K" (OK) flag when |
|---|---|---|---|
| TEMP | `temp` °C | `temp` °C | `temp < 40` |
| HUMI | `humi` % | `humi` % | `humi < 50` |
| LAMP | `P(raw)` | `100 - P(raw)`, now labelled **"Lux"** (it is still a percentage, not lux) | `raw < 2048` |
| SOIL | `100 - P(raw)` | `100 - P(raw)` | `raw < 2048` (about ≥ 50 % moisture) |
| TANK | `P(raw)` | `100 - P(raw)` | `raw < 2048` |

The LCD flag is `K` when OK and `!` otherwise. Those thresholds are **placeholders, not agronomic values**.

### 7.3 Known inconsistency you must account for

For **LAMP** and **TANK**, the LCD uses `P(raw)` while the web dashboard uses `100 - P(raw)`, so the same reading is displayed with **opposite meaning** on the two screens. The commented-out water-level task in `water_level.c` treats `raw <= 1500` as a *low-water alert*, which contradicts the tank OK flag above (OK when `raw < 2048`).

**Practical rule for all consumers:** treat the **raw ADC value as the source of truth** for `lamp`, `soil` and `tank`, and do a bench calibration per sensor (record raw in air/dry and fully wet/submerged, then map linearly). Don't hard-code either formula until firmware and dashboard are aligned (see [§16](#16-known-issues-and-technical-debt)).

---

## 8. HTTP API reference

### 8.1 Conventions

| | |
|---|---|
| Base URL | `http://<device-ip>/`. In setup mode the IP is `192.168.1.1` |
| Transport | **Plain HTTP on port 80.** No TLS |
| Auth | **None** (prototype). Any client on the same network can call every endpoint |
| Format | JSON (`application/json`) for data. Errors are plain text |
| Error bodies | ESP-IDF style: HTTP status + short text message |
| Versioning | None |
| CORS | Only `GET /data` sends `Access-Control-Allow-Origin: *`. There is **no `OPTIONS` handler** |
| Concurrency | Default ESP-IDF HTTP server config: a small number of simultaneous sockets (about 7). Reuse/close connections politely |
| Always available | All 4 routes are registered in **both** modes (setup and normal) |

### 8.2 `GET /`

Returns the HTML UI. The page depends on the current Wi-Fi mode:

| Wi-Fi mode | Response |
|---|---|
| STA | `dashboard.html`, a live dashboard polling `/data` every 3 s, plus the Wi-Fi and token forms |
| anything else (AP) | `setup.html` |

- `200 text/html`, streamed in 256-byte chunks from `/static/*.html`.
- `500 Failed to open HTML file` if the file or Wi-Fi mode can't be read.

This route is for humans and browsers. **Mobile apps should use `/data`.**

### 8.3 `GET /data`

Returns one fresh snapshot of all sensors.

```bash
curl -s http://192.168.1.50/data
```

```json
{"temp":24,"humi":55,"lamp":1830,"soil":2410,"tank":3100}
```

| Field | Type | Unit | Range | On failure |
|---|---|---|---|---|
| `temp` | number | °C | 0-50 (DHT11 spec) | `-1` |
| `humi` | number | %RH | 20-90 (DHT11 spec) | `-1` |
| `lamp` | integer | raw ADC counts | 0-4095 | `-1` |
| `soil` | integer | raw ADC counts | 0-4095 | `-1` |
| `tank` | integer | raw ADC counts | 0-4095 | `-1` |

Response headers: `Content-Type: application/json`, `Access-Control-Allow-Origin: *`, `Cache-Control: no-store`.

Rules of thumb:

- A `-1` means "this sensor failed to read". It is **not a measurement**. Drop it or store it as `null`.
- The response always has HTTP `200` as long as the server could build the JSON. Sensor errors are reported **in-band** as `-1`.
- `500` is returned only if JSON allocation fails.
- **Poll no faster than every 2-3 seconds**, because the DHT11 limit applies and several clients polling at once can collide on the DHT read.
- The payload has **no timestamp, device ID or firmware version**. Whoever polls must attach them.
- The same five fields are sent over the server link as the `sensor_data` event ([§8.6](#86-socketio-server-link-websocket)).

### 8.4 `POST /setup/wifi`

Stores Wi-Fi station credentials in NVS and marks the device as provisioned.

```bash
curl -i -X POST http://192.168.1.1/setup/wifi \
  -H 'Content-Type: application/json' \
  -d '{"ssid":"MyHomeWiFi","pwd":"supersecret123"}'
```

Request body (JSON, max **2048 bytes**):

| Field | Type | Required | **Client-side limits (firmware does not enforce them)** |
|---|---|---|---|
| `ssid` | string | yes | 1-31 bytes |
| `pwd` | string | yes | 8-63 bytes (WPA2). Open networks unsupported |

> ⚠️ **Enforce the limits in the client.** The firmware reads credentials into fixed stack buffers at boot (`char ssid[32]`, `char pwd[64]`). An oversized SSID or password stored through the API can corrupt memory on the next boot.

| Status | Body | Meaning |
|---|---|---|
| `200` | `OK` (`text/plain`) | Credentials saved. **Reboot needed** to apply |
| `400` | `Invalid size` | Empty body or body over 2048 bytes |
| `400` | `Missing SSID or password` | `ssid` or `pwd` missing or not strings |
| `500` | (generic) | Body is not valid JSON |
| `500` | `Failed to open nvs` / `Failed to allocate memory...` | Internal error |

> ⚠️ **Error-path quirk.** In `setup_wifi_handle`, the `400 Missing SSID or password` and `500 Failed to open nvs` branches `goto cleanup`, and the code after that label **also sends `200 OK`**. A client may therefore receive a second, unexpected response after the error. Until this is fixed, trust the **first status line**, and treat the call as successful only if that first response is `200`. See [§16](#16-known-issues-and-technical-debt).

Side effects: writes `ssid`, `pwd`, `wifi_setup=1` and commits. It works in **both** modes, so a client on the home LAN can also re-provision the device. There is no auth protecting this.

### 8.5 `POST /setup/token`

Stores the **backend token** and **backend IP** used by the server link ([§8.6](#86-socketio-server-link-websocket)).

```bash
curl -i -X POST http://192.168.1.50/setup/token \
  -H 'Content-Type: application/json' \
  -d '{"token":"<device token>","url":"192.168.1.10"}'
```

Request body (JSON, max **2048 bytes**):

| Field | Type | Required | Stored as (NVS key) | Notes |
|---|---|---|---|---|
| `token` | string | yes | `token` | Sent to the backend in the WebSocket URL. The setup page is written for a 256-character token |
| `url` | string | yes | `ip` | Backend **host or IP only**: no `ws://`, no port, no path. The port is fixed to **5000** in firmware |

Responses use the same shape as `POST /setup/wifi` (`200 OK`, `400 Invalid size`, `400 Missing SSID or password`, `500 ...`). Notes:

- The `400 Missing SSID or password` text is **misleading**: here it means `token` or `url` is missing or not a string.
- It has the **same error-path quirk** as `/setup/wifi`: after a `400`/`500` the handler also sends `200 OK` ([§8.4](#84-post-setupwifi)). Trust the first status line.
- It does **not** touch `wifi_setup`, and it works in both modes. Nothing restarts the server link, so the new values are used the next time Wi-Fi associates (in practice, **reboot the device**).
- There is no length validation beyond the 2048-byte body. `ws.c` builds the URL in a 512-byte buffer and truncates it silently if it is longer.
- The browser forms declare the `url` input with `minlength="256" maxlength="256"` (copy-paste of the token field), so the browser flags a normal IP address. Mobile clients are not affected.

### 8.6 Socket.IO server link (WebSocket)

Implemented in `webserver/ws.c`. The device is a **Socket.IO v4 client** (Engine.IO `EIO=4`) on the plain WebSocket transport. A generic WebSocket server will **not** work: the backend must speak Socket.IO v4 (for example `python-socketio` / Flask-SocketIO, or the `socket.io` package for Node.js).

| Item | Value |
|---|---|
| Connection URL | `ws://<ip>:5000/socket.io/?EIO=4&transport=websocket&token=<token>`, with `<ip>` and `<token>` read from NVS (set by `POST /setup/token`) |
| Scheme / port | Plain `ws://` (no TLS). Port **5000** is hard-coded |
| Auth | The token travels in the **query string**. Validate it in the Socket.IO `connect` handler |
| Namespace | Default `/`. The device sends `40` with no namespace and no auth payload |
| Started | On every `WIFI_EVENT_STA_CONNECTED`. Skipped if NVS has no `ip` |
| Reconnect | Left to the `esp_websocket_client` library defaults. The app adds no logic |
| Status on the device | Serial log tag `LIVELEAF_WS` only. Nothing is shown on the LCD |

Handshake and normal operation:

```mermaid
sequenceDiagram
    participant D as Device (ws.c)
    participant S as Backend (Socket.IO v4)

    D->>S: WebSocket upgrade /socket.io/?EIO=4&transport=websocket&token=...
    S-->>D: 0{"sid":"...","pingInterval":25000,"pingTimeout":20000}  (Engine.IO open)
    D->>S: 40  (Socket.IO CONNECT to namespace /)
    S-->>D: 40{"sid":"..."}  (ignored by the device)
    loop every pingInterval
        S-->>D: 2  (ping)
        D->>S: 3  (pong)
    end
    S-->>D: 42["device_command",{"action":"push_sensor_val"}]
    D->>S: 42["sensor_data", {"temp":24,"humi":55,"lamp":1830,"soil":2410,"tank":3100}]
```

**Events**

| Direction | Event | Payload | Meaning |
|---|---|---|---|
| server -> device | `device_command` | `{"action": "<name>"}` | A command. Supported actions are in the next table |
| device -> server | `sensor_data` | `{"temp","humi","lamp","soil","tank"}` | One telemetry snapshot. Same fields, units and `-1` convention as `GET /data` ([§8.3](#83-get-data)) |

**`device_command` actions**

| `action` | Status | What the device does |
|---|---|---|
| `push_sensor_val` | ✅ | Reads all sensors and emits one `sensor_data` event |
| `pump_on` | 🟡 | Only logs `INTERRUPT: Turning on Water Pump!`. **The relay is not driven** |
| `pump_off` | 🚧 | Commented out in the firmware |
| anything else | n/a | Ignored silently. So are events with other names |

Raw frames, as they appear on the wire:

```
server -> device   42["device_command",{"action":"push_sensor_val"}]
device -> server   42["sensor_data", {"temp":24,"humi":55,"lamp":1830,"soil":2410,"tank":3100}]
```

**Behavior to design around**

- **Telemetry is on request only.** The comment above `push_sensor_data()` says it should run from a periodic task, but nothing calls it except the `push_sensor_val` command. To build a time series the backend must emit `push_sensor_val` on a schedule (every 5 s or slower, because of the DHT11 limit).
- **No acknowledgements** (no Socket.IO ack ids), so `pump_on` gives no feedback, and there is no error reporting.
- **No device ID or timestamp** in the messages. The connection (token) is the identity. Stamp readings when they arrive.
- **A rejected token is invisible to the device.** The server answers the CONNECT with a `44{...}` packet, which the firmware ignores, and the device keeps answering pings. Detect and log rejects on the server side.
- Incoming events are parsed only when a single text frame holds a two-element array `["name", {object}]`.
- A disconnect is only logged. Re-connection is up to the library.
- Plain `ws://`, token in the URL, fixed port: acceptable for the prototype, not for production.

> **How this was checked.** The handshake, ping/pong, `device_command` and `sensor_data` framing were tested against a Socket.IO v4 server (`python-socketio` 5.18) using a script that re-implements the logic of `ws.c` over a raw WebSocket. It was **not** tested on a real device. A reference server is in [§12.6](#126-backend-checklist-and-reference-stub).

### 8.7 Endpoints not available yet (return 404)

| Endpoint | Status |
|---|---|
| Pump control (`/pump`...) | 🚧 (the pump can only be asked over the server link, and that is log-only) |
| Device info / reboot / reset / config | 🚧 (see [§17](#17-proposed-roadmap-and-api-additions)) |

---

## 9. Firmware controllers and drivers reference

"Controller" here means two layers: **web controllers** (HTTP handlers) and **device drivers** (sensors and actuators). All functions below are in `main/`.

### 9.1 Web layer (`webserver/`)

| Function | File | Description |
|---|---|---|
| `webserver_register()` | `app.c` | Starts the HTTP server (`HTTPD_DEFAULT_CONFIG()`) and registers the 4 routes from `routes.h` |
| `recv_req_data(req, buf)` | `app.c` | Reads the full request body into `buf` and null-terminates it. `buf` must be at least `content_len + 1` bytes. Rejects empty bodies and bodies over `MAX_PAYLOAD_SIZE` (2048) with `400 Invalid size` |
| `send_req_data(file, req)` | `app.c` | Streams a `FILE*` to the client in 256-byte chunks and **closes the file**. The caller must finish the response with `httpd_resp_send_chunk(req, NULL, 0)` |
| `starting_page_handle` | `controller.c` | `GET /`. Chooses `dashboard.html` or `setup.html` by Wi-Fi mode |
| `setup_wifi_handle` | `controller.c` | `POST /setup/wifi`. Parses JSON with cJSON and stores values in NVS |
| `setup_cloud_credentials` | `controller.c` | `POST /setup/token`. Parses `token` and `url` and stores them in NVS as `token` and `ip`. A copy of `setup_wifi_handle`, including its error-path quirk |
| `read_endpoint_handle` | `controller.c` | `GET /data`. Reads all sensors and builds the JSON |

The route table lives in `routes.h` as `static const httpd_uri_t` objects. It has no include guard, so **include it only from `app.c`**.

### 9.2 Sensors (`sensors/`)

| API | Behavior |
|---|---|
| `adc_manager_init()` | Creates the single ADC1 one-shot unit and configures channels 6 (LDR), 7 (tank) and 4 (soil) at 12 dB attenuation. **Must be called once before any ADC read.** Exposes `adc1_handle` |
| `ldr_read(int *out)` | Raw ADC1 CH6 (GPIO34) |
| `waterlevel_read(int *out)` | Raw ADC1 CH7 (GPIO35) |
| `soilsensor_read(int *out)` | Raw ADC1 CH4 (GPIO32) |
| `dht11_read(float *temp, float *humi)` | Reads the DHT11 on GPIO4 via `esp-idf-lib/dht` |
| `*_start_thread()` | No-ops (periodic logging disabled) |

Return value: `ESP_OK` on success, otherwise an error. `ESP_ERR_INVALID_ARG` for a NULL pointer or an uninitialized ADC handle, or the underlying driver error. Reads are blocking and one-shot.

> `ldr_init()`, `soilsensor_init()` and `waterlevel_init()` are **declared in the headers but not defined**. Do not call them (link error). Initialization is done centrally by `adc_manager_init()`.

### 9.3 Local outputs (`devices/`)

| API | Behavior |
|---|---|
| `lcd_drv_init()` | Creates the 16x2 LCD and prints the splash. Returns `hd44780_t*` or `NULL` |
| `lcd_print_log(lcd, msg)` | Writes `msg` (14 chars, right-aligned) plus `..` on **row 1**, then **blocks for 2 s** (new) |
| `lcd_print_wifi(lcd)` | Writes the 3-char Wi-Fi icon on row 0 and the IP (or an error message) on row 1 |
| `lcd_print_ip(lcd, ifkey)` | Prints the IP of `"WIFI_STA_DEF"` or `"WIFI_AP_DEF"` on row 1 |
| `lcd_print_value(lcd, label, value, unit, ok)` | Row 0, columns 3-14: label + value. Column 15: `K` or `!`. A negative value prints `ERROR` and forces `!` |
| `init_buzzer()` / `play_startup()` | Configure GPIO13 / play 2 beeps (500 ms on, 500 ms off). **Blocking** |
| `led_config()` | Configures GPIO 2, 14, 27 as outputs |
| `led_red_toggle()` / `led_yellow_toggle()` | Flip the red (14) / yellow (27) LED |
| `relay_init()` 🟡 | Configures GPIO26 as open-drain output and releases the relay (OFF) |
| `start_watering()` 🟡 | Toggles the red LED, pulls GPIO26 low (pump ON), **blocks for 3 s** with `vTaskDelay`, releases it (pump OFF), toggles the LED back |

> 🟡 `relay_init()` and `start_watering()` are **not called anywhere** (`start_app()` has both calls commented out). They must be integrated, together with safety logic, before the pump works. See [§17](#17-proposed-roadmap-and-api-additions).

### 9.4 Storage (`fs/`)

| API | Behavior |
|---|---|
| `storage_setup()` | Mounts partition `data_r` **read-only** at `/static` (max 4 open files, never formats) |
| `nvs_init()` | `nvs_flash_init()`, erasing and retrying if the partition is full or has a new version |
| `open_nvs_handle()` | Opens namespace `"nvs"` read-write. Returns `0` on failure |
| `store_nvs_int / read_nvs_int` | int32 set / get by key |
| `store_nvs_str / read_nvs_str / read_nvs_str_size` | String set / get. Query the size first, then read |
| `commit_nvs(handle)` / `close_nvs(handle)` | **Always commit after writes**, then close |

### 9.5 Wi-Fi (`wifi/`)

| API | Behavior |
|---|---|
| `wifi_setup()` | One-time init of netif, the default event loop and a logging handler |
| `wifi_ap_setup()` | Creates the SoftAP (`LiveLeaf Setup`), applies the `192.168.1.1/24` DHCP config and starts Wi-Fi |
| `dhcp_setup(netif)` | Stops DHCP, sets a static `192.168.1.1/24`, restarts DHCP |
| `wifi_sta_connect(&nvs_handle)` | Reads `ssid`/`pwd` from NVS, connects, **blocks** until connected or failed. Returns `ESP_OK` even on failure. Its event handler also calls `app_websocket_start()` on `STA_CONNECTED` and `wifi_ap_setup()` after the 5th failed retry |

### 9.6 App layer (`app/`)

| API | Behavior |
|---|---|
| `start_app()` | Initializes LCD, buzzer, LEDs and ADC, and creates the LCD status task |
| `start_setup_server()` | `wifi_setup()` + `wifi_ap_setup()` (name is misleading: it starts the **SoftAP**; the HTTP server is started separately by `webserver_register()`) |
| `get_metrics()` | Reads all sensors into `Metrics_t`, using `-1` for any failed read. Renamed from `get_formatted_metrics()` and now declared in `main_app.h`. Used by the LCD task and by `ws.c` |
| `Metrics_t` | `{ int tank; int soil; int ldr; float temp; float humidity; }` |

`Metrics_t` is the struct shared by the LCD task and `ws.c`. Reuse it for logging or an automation loop.

### 9.7 Server link (`webserver/ws.c`)

| API | Behavior |
|---|---|
| `app_websocket_start()` | Reads `ip` and `token` from NVS, builds `ws://<ip>:5000/socket.io/?EIO=4&transport=websocket&token=<token>` (512-byte buffer), creates the `esp_websocket_client`, registers the event handler and starts it. Returns silently if `ip` is missing. Called from the Wi-Fi event handler on `STA_CONNECTED` |
| `push_sensor_data()` | If the client is connected, calls `get_metrics()` and sends `42["sensor_data", {...}]` (256-byte payload buffer). Called only from the `push_sensor_val` command |
| `websocket_event_handler` (static) | Engine.IO/Socket.IO state machine: replies `40` to the open packet `0...`, replies `3` to a ping `2`, and parses `42[...]` events. Only `device_command` is handled |
| `ws_client` | Global (non-static) client handle |

The event handler runs in the WebSocket library's context, so keep command handlers **short and non-blocking**. `push_sensor_data()` already does blocking sensor reads there.

---

## 10. Extending the firmware

### 10.1 Add a new HTTP endpoint

1. Declare the handler in `webserver/controler.h`.
2. Implement it in `webserver/controller.c`. Set headers **before** `httpd_resp_send()`, and use `cJSON_PrintUnformatted` + `cJSON_free` + `cJSON_Delete` for JSON bodies.
3. Add an `httpd_uri_t` in `webserver/routes.h`.
4. Register it in `webserver_register()` in `webserver/app.c`.

The default server allows 8 URI handlers (4 are used). Raise `config.max_uri_handlers` in `start_webserver()` if you need more.

If the endpoint will be called from a browser with `Content-Type: application/json` on a different origin, you must also add an `OPTIONS` handler (preflight). Native mobile clients don't need it.

### 10.2 Example: expose the pump 💡 (untested sketch)

```c
// controller.c
#include "../devices/water_pump.h"

esp_err_t pump_start_handle(httpd_req_t *req)
{
    // TODO before enabling: relay_init() must have been called at boot;
    // add tank-empty interlock, cooldown, and max run time.
    // NOTE: start_watering() blocks ~3 s inside the HTTP task.
    start_watering();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}
```

Then wire it through `controler.h`, `routes.h` (`HTTP_POST`, `/pump`) and `webserver_register()`. For production use, run watering in its own task and return immediately.

### 10.3 Add a new analog sensor

1. Pick an **ADC1** GPIO (ADC2 conflicts with Wi-Fi).
2. Add `adc_oneshot_config_channel(...)` in `adc_manager_init()`.
3. Create `sensors/<name>.c/.h` with a `<name>_read(int *out)` modeled on `soil_sensor.c`.
4. Add the `.c` file to `main/CMakeLists.txt` (`SRCS`).
5. Add a field to `Metrics_t` and `get_metrics()`, then expose it in `read_endpoint_handle`, in `push_sensor_data()` (`ws.c`) and (optionally) the LCD cycle.
6. **Document the new JSON field here and tell the mobile/backend/AI teams**, because it is an API change.

### 10.4 Change the web pages

Edit `main/storage/*.html` and rebuild and flash. `fatfs_create_rawflash_image(data_r "storage" FLASH_IN_PROJECT)` packs the folder into the `data_r` partition (128 KB total). The FATFS mount is read-only, so the pages **cannot be changed at runtime**. Note that `setup.html` and `dashboard.html` now carry copies of the same two forms and JavaScript, so change both.

### 10.5 Add a new server command (Socket.IO)

1. In `websocket_event_handler` (`webserver/ws.c`), add an `else if (strcmp(action->valuestring, "<name>") == 0)` branch next to `push_sensor_val`.
2. Keep it short and non-blocking. To make `pump_on` real, call `relay_init()` once at boot and hand the work to a pump task (for example with a task notification) instead of calling `start_watering()`, which blocks for 3 s.
3. If the backend needs an answer, emit an event the same way `push_sensor_data()` does (`42["<event>", {...}]`). There are no Socket.IO acks today.
4. Document the action in [§8.6](#86-socketio-server-link-websocket) and tell the backend team.

---

## 11. Integration guide: Mobile client

### 11.1 Onboarding flow to implement

1. Ask the user to power on a fresh device (LCD shows the `<O>` icon and `192.168.1.1`).
2. Join SoftAP `LiveLeaf Setup` / password `liveleaf` programmatically:
   - Android: `WifiNetworkSpecifier` via `ConnectivityManager.requestNetwork`.
   - iOS: `NEHotspotConfiguration`.
3. The AP has **no internet**. Bind your HTTP traffic to that network (Android: `bindProcessToNetwork` or use the network's socket factory), or the OS may route requests over cellular or drop the AP.
4. Collect the home Wi-Fi SSID and password. **Validate**: SSID 1-31 bytes, password 8-63 bytes, 2.4 GHz network, WPA/WPA2 or stronger.
5. `POST http://192.168.1.1/setup/wifi` (JSON). Proceed only if the first response is `200 OK`. See the error-path quirk in [§8.4](#84-post-setupwifi).
6. If the device must reach the backend, `POST http://192.168.1.1/setup/token` with `{"token": "...", "url": "<backend host or IP>"}` ([§8.5](#85-post-setuptoken)). `url` has no scheme or port (the port is fixed to 5000). Get the token from your backend.
7. Tell the user to **power-cycle the device** (the firmware does not reboot itself).
8. Rejoin the phone to the home Wi-Fi, then discover the device ([§11.2](#112-finding-the-device)).

If the credentials were wrong, the device should fall back to the SoftAP after its retries (LCD shows `<O>` and `192.168.1.1` again; this fallback is not verified on hardware). Repeat from step 2.

### 11.2 Finding the device

There is **no mDNS and no device ID** endpoint. Options today:

- Ask the user to type the **IP shown on the LCD** (row 2 while the icon is `<->`).
- Scan the local /24 for hosts that answer `GET /data` with the expected JSON keys.
- Recommend a **DHCP reservation** in the router, because the device uses a dynamic IP.

If this is painful, ask firmware to add mDNS and a `GET /info` ([§17](#17-proposed-roadmap-and-api-additions)).

### 11.3 Reading data

- Call `GET /data` every **3-5 s** while the screen is visible. Use a 5 s timeout and stop polling in the background.
- Treat `-1` as "sensor error", not as a value. Show a warning state for that tile.
- Handle `soil`, `lamp`, `tank` as **raw 0-4095** and apply calibrated conversions ([§7.3](#73-known-inconsistency-you-must-account-for)).
- Attach your own timestamp and device identifier before uploading anywhere.
- A device that does not respond is either off, out of range, on a new IP, or failed to join Wi-Fi. Show an "offline / check device" state.

### 11.4 Platform requirements

- The API is **cleartext HTTP**. Allow it for local addresses: Android `usesCleartextTraffic` / network-security config; iOS ATS `NSAllowsLocalNetworking`.
- iOS requires the **Local Network** permission prompt (`NSLocalNetworkUsageDescription`).
- Phones may refuse to join the AP if they do not support **PMF (802.11w)**, since the SoftAP requires it.

### 11.5 What you cannot do yet

Real pump control (the `pump_on` command is only logged by the firmware), device settings, firmware update, reading history, and checking Wi-Fi or server-link status after provisioning (the device reports neither, and the LCD does not show the server link). Plan UI states and feature flags accordingly.

---

## 12. Integration guide: Backend

### 12.1 What the device can and cannot do

| Question | Answer |
|---|---|
| Does the device call a server? | **Yes (prototype).** After Wi-Fi associates it opens a Socket.IO v4 connection to `ws://<ip>:5000` using the `ip` and `token` saved by `POST /setup/token` |
| Can the backend call the device? | Over HTTP only from the **same network / VPN / tunnel**. Over the **Socket.IO connection** it can send `device_command` events from anywhere the device can reach it |
| Does the device have an ID? | Not in any message. The **token is the only identity**: map it to a device record. (The MAC is available in firmware via `esp_read_mac` but not exposed) |
| Does it send timestamps? | No. It has no RTC and no SNTP |
| Does it buffer data while offline? | No |
| Does it authenticate? | To the server, weakly: it sends the token in the connection URL over plain `ws://`. Its own HTTP API has no auth |

### 12.2 Integration options

| Option | How | Pros | Cons |
|---|---|---|---|
| **A. Mobile app as gateway** (works today) | App polls `GET /data` on the LAN and uploads to your API | No firmware change | Data only flows while the phone is nearby; no history when the app is closed |
| **B. Device Socket.IO link** ✅ (target for the prototype) | Device connects to the server with the provisioned token and IP. The server sends `push_sensor_val`, the device answers with `sensor_data` | Remote, works anywhere the device has internet, no phone needed | Telemetry only on request; `pump_on` is log-only; no acks or timestamps; plain `ws://` |
| **C. Local gateway** 💡 | A Raspberry Pi or home hub polls devices and forwards | Reliable ingestion | Extra hardware |

Option B is the target for the showcase. Because telemetry is request-driven, **the backend owns the sampling schedule**. Plan the backend so that A and B can both feed the same ingestion path.

### 12.3 Suggested ingestion contract 💡

```json
{
  "device_id": "AA:BB:CC:DD:EE:FF",
  "ts": "2026-11-03T08:15:00Z",
  "temp_c": 24.0,
  "humidity_pct": 55.0,
  "light_raw": 1830,
  "soil_raw": 2410,
  "tank_raw": 3100,
  "errors": []
}
```

Ingestion rules:

- Map `-1` to `null` and add the field name to `errors` (for example `["temp","humi"]`).
- Store **raw** values as received, and compute percentages at read time from per-device calibration data. Then you can fix conversions retroactively.
- Reject out-of-range data: `0 <= raw <= 4095`.
- Use server-side or gateway time for `ts` (the device has none), and store an ingestion time separately.
- Map the `sensor_data` event 1:1 onto this contract: `device_id` from the token, `ts` from the receive time.
- Expect duplicate or irregular samples, because sampling is driven by whoever sends `push_sensor_val` or polls `/data`.

### 12.4 Data you will want to model

`devices` (id, owner, name, plant profile, calibration), `readings` (device_id, ts, the five signals, errors), `irrigation_events` (device_id, ts, duration, trigger: manual/auto/AI, result), `alerts` (tank low, soil dry, sensor failure, device offline).

### 12.5 Security expectations

The device-side HTTP API is unauthenticated, plain HTTP, and the Wi-Fi password is stored unencrypted. That is acceptable for the prototype, but do not assume device-level trust: authenticate users at the backend, and validate and range-check everything the device sends. The device connects over plain `ws://` with the token in the query string, so treat tokens as low-security: rotate them and keep them out of access logs.

### 12.6 Backend checklist and reference stub

Your server must:

1. Speak **Socket.IO v4** (`EIO=4`) with the **WebSocket transport** enabled, listen on **port 5000**, and be reachable at the IP stored in the device (open inbound TCP 5000).
2. Read `token` from the connect query string and map it to a device. To reject a device, refuse the connection (the device will not notice, see [§8.6](#86-socketio-server-link-websocket)).
3. Handle the `sensor_data` event: stamp it with server time, store raw values and map `-1` to `null`.
4. **Emit `device_command` with `{"action":"push_sensor_val"}` on a schedule** (5 s or slower). The device does not push by itself.
5. Treat `pump_on` as not functional yet.

A minimal reference server (`pip install python-socketio aiohttp`, then `python server.py`):

```python
"""Reference LiveLeaf backend stub: Socket.IO v4 server on port 5000."""
import asyncio
from urllib.parse import parse_qs
import socketio
from aiohttp import web

sio = socketio.AsyncServer(async_mode="aiohttp", cors_allowed_origins="*")
app = web.Application()
sio.attach(app)

TOKENS = {"demo-token": "device-1"}      # token -> device id (replace with your DB)

@sio.event
async def connect(sid, environ, auth=None):
    token = parse_qs(environ.get("QUERY_STRING", "")).get("token", [""])[0]
    device_id = TOKENS.get(token)
    if device_id is None:
        print("reject", sid)
        return False                      # refuse the connection
    await sio.save_session(sid, {"device_id": device_id})
    print("device connected:", device_id)

@sio.on("sensor_data")
async def sensor_data(sid, data):
    session = await sio.get_session(sid)
    print("telemetry from", session["device_id"], data)

@sio.event
async def disconnect(sid, *args):
    print("device disconnected:", sid)

async def poll_loop():
    while True:                           # pull model: ask all devices every 5 s
        await asyncio.sleep(5)
        await sio.emit("device_command", {"action": "push_sensor_val"})

async def on_start(app):
    app["poll"] = asyncio.create_task(poll_loop())

app.on_startup.append(on_start)
web.run_app(app, port=5000, print=None)
```

> Tested with `python-socketio` 5.18, `python-engineio` 4.15 and `aiohttp` 3.14 against a raw-WebSocket script that follows the logic of `ws.c`. A valid token received `sensor_data` every 5 s. A wrong token was refused with a `44` packet. Not yet tested against a real device.

---

## 13. Integration guide: AI engineering

### 13.1 What the device gives you

A **snapshot** of 5 signals per request (HTTP `GET /data`, or the Socket.IO `sensor_data` event after a `push_sensor_val` command). There is **no** on-device history, timestamps or irrigation log. All time-series data has to be created by whoever requests the readings (backend scheduler, mobile or gateway) and stored by the backend.

| Signal | Quality notes for modeling |
|---|---|
| `temp`, `humi` | DHT11: coarse (1 unit resolution), ±2 °C / ±5 %RH. Good for trends, weak for fine thresholds. Fails in pairs |
| `soil` | Raw, uncalibrated, per-sensor. Needs dry/wet calibration. Sensor drift and corrosion (if resistive) are likely over weeks |
| `lamp` | Raw light divider value; useful as a day/night and shading proxy, not lux |
| `tank` | Raw level. Useful as a **safety interlock** and for predicting refill time |
| all | 12-bit ADC, no `esp_adc_cali`, noisy. Apply median or EMA smoothing |

### 13.2 Collecting training data today

If the device is connected to your backend, collect through the server link: have a scheduler emit `push_sensor_val` and store every `sensor_data` ([§12.6](#126-backend-checklist-and-reference-stub)). The logger below is for a device on your own LAN:

```python
#!/usr/bin/env python3
"""Poll a LiveLeaf device and append readings to a CSV file.
Usage: python log_liveleaf.py 192.168.1.50 readings.csv"""
import csv, os, sys, time
from datetime import datetime, timezone
import requests

ip = sys.argv[1]
out = sys.argv[2] if len(sys.argv) > 2 else "liveleaf_readings.csv"
fields = ["ts_utc", "temp", "humi", "lamp", "soil", "tank"]
new_file = not os.path.exists(out)

with open(out, "a", newline="") as f:
    w = csv.DictWriter(f, fieldnames=fields)
    if new_file:
        w.writeheader()
    while True:
        try:
            d = requests.get(f"http://{ip}/data", timeout=5).json()
            row = {k: d[k] for k in fields[1:]}
            w.writerow({"ts_utc": datetime.now(timezone.utc).isoformat(), **row})
            f.flush()
        except (requests.RequestException, ValueError, KeyError) as e:
            print("read failed:", e, file=sys.stderr)
        time.sleep(5)
```

Preprocessing checklist:

- Replace `-1` with `NaN`; do not impute it as a real reading.
- Keep raw values; normalize per device using calibration.
- Resample to a fixed grid (for example 1 min) and flag gaps.
- Note that **watering events are not recorded** by the device, so labels (what the user did) must come from the app or backend. A model cannot learn irrigation response without them.

### 13.3 Suggested use cases

1. **Irrigation recommendation:** when and how long to water, from soil trend, temperature, humidity and light.
2. **Soil-moisture forecasting:** time until the soil crosses the dry threshold, which also lets you notify users ahead of time.
3. **Sensor fault and anomaly detection:** stuck values (`4095` constant = disconnected or floating pin), drift, impossible jumps, repeated `-1`.
4. **Tank depletion forecast:** time to refill, based on the tank level and the number of irrigation events.

### 13.4 How AI should (and should not) control the pump 💡

The `pump_on` command already exists in the protocol, but the firmware only logs it: no relay drive, no duration, no `pump_off`, no acknowledgement. Once it is real, follow this split:

- **Cloud AI recommends** (for example "target soil 45 %, water 4 s now"), and sends **setpoints or commands** through the backend.
- **The device enforces safety locally**, regardless of any command: tank-empty interlock, maximum run time per event, minimum cooldown between events, and a daily cap. A model bug or lost connection must never be able to flood the plant or run the pump dry.
- Provide a **rule-based baseline** first (hysteresis on soil %, for example: water if soil < low threshold AND tank OK AND cooldown elapsed). Any ML model should be measured against it.
- Keep the loop **observable**: every command and its result must be logged as an `irrigation_event` for later training.

---

## 14. Build, flash and debug

### 14.1 Prerequisites

- **ESP-IDF 6.1** (the version pinned in `dependencies.lock`; 5.3 is the minimum, because of `hd44780`).
- A USB cable and an ESP32 board with **4 MB** flash. The repo's editor config uses `/dev/ttyUSB0`.
- Internet access on first build: the IDF Component Manager downloads `cjson`, `dht`, `hd44780`, `esp_websocket_client` and the other components listed in `idf_component.yml`.

### 14.2 Configure (required: `sdkconfig` is git-ignored)

```bash
. $IDF_PATH/export.sh              # load the ESP-IDF environment
idf.py set-target esp32
idf.py menuconfig
```

In `menuconfig` set:

- **Partition Table -> Partition Table -> Custom partition table CSV**, filename `partitions.csv`
- **Serial flasher config -> Flash size -> 4 MB**

Without the custom table, the `data_r` partition does not exist and the device **aborts at boot** (`mounting in r mode failed`).

### 14.3 Build, flash, monitor

```bash
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor     # exit the monitor with Ctrl+]
```

`FLASH_IN_PROJECT` means a normal `flash` also writes the FATFS image with the HTML pages.

### 14.4 Dev container (optional)

`.devcontainer/` builds from `espressif/idf` (tag `latest` by default) with the Espressif VS Code extensions and `--privileged` for USB access. Pin the Docker tag to the IDF version you target (`DOCKER_TAG` build arg) for reproducible builds.

### 14.5 Factory reset / re-provisioning

There is no reset button or API, so to return to setup mode you must clear NVS:

```bash
# Erase only the NVS partition (keeps firmware and HTML)
python $IDF_PATH/components/partition_table/parttool.py -p /dev/ttyUSB0 \
    erase_partition --partition-name nvs

# or wipe everything, then re-flash
idf.py -p /dev/ttyUSB0 erase-flash
idf.py -p /dev/ttyUSB0 flash
```

After the reset, the device boots in setup mode (`<O>` and `192.168.1.1` on the LCD). This also removes the saved backend `token` and `ip`, so provision them again. For a wrong Wi-Fi password you may not need this: the device should fall back to the SoftAP by itself after 5 failed retries (not verified on hardware).

### 14.6 Serial log tags

`MAIN APP`, `FATFS`, `NVS Storage`, `wifi`, `wifi_ap`, `WIFI STA`, `Server App`, `Web_Controller`, `LIVELEAF_WS`, `ADC_MANAGER`, `DHT11`, `LDR`, `SOIL_SENSOR`, `WATER_LEVEL`. Filter with `idf.py monitor` or `esp_log_level_set`.

### 14.7 Testing the server link end to end

1. Run the reference stub ([§12.6](#126-backend-checklist-and-reference-stub)) on a PC on the same LAN and allow inbound TCP 5000.
2. Provision the backend (use the PC's LAN IP, no port):

   ```bash
   curl -X POST http://<device-ip>/setup/token \
     -H 'Content-Type: application/json' \
     -d '{"token":"demo-token","url":"<pc-ip>"}'
   ```

3. Reboot the device and watch `idf.py monitor`. With tag `LIVELEAF_WS` you should see, in order: `WebSocket Connected`, `Engine.IO Handshake received...`, then every 5 s `Received Event: [...]` followed by `Pushed telemetry: 42[...]`. Ping lines (`Engine.IO Ping received...`) appear every 25 s.
4. If nothing connects, check [§15.2](#152-symptoms).

---

## 15. Troubleshooting and LCD reference

### 15.1 LCD layout

```
Row 0:  [icon 3 chars][metric text, cols 3-14][flag, col 15]
Row 1:  IP address  OR  log / status message
```

Example row 0: `<->TEMP 24.0C  K`

| Icon | Meaning |
|---|---|
| `<->` | STA mode, connected, has IP (IP on row 1) |
| `<?>` | STA mode but no IP yet or failed (row 1: `Conn Fail/Wait..`). Also shown in the boot splash |
| `<O>` | SoftAP active: **setup mode** (row 1: `192.168.1.1`) |
| `<!>` | Wi-Fi off, or AP without an IP (row 1: `AP Error..`) |

Flag at column 15: `K` = reading passes its placeholder threshold; `!` = out of threshold **or read error** (the metric text shows `ERROR`).

### 15.2 Symptoms

| Symptom | Likely cause | Fix |
|---|---|---|
| Reboot loop, log says `mounting in r mode failed` | `data_r` partition missing or not flashed (custom partition table not selected) | Set the custom partition table in menuconfig, rebuild, flash |
| Blank or garbled LCD | Contrast pot, 5 V supply, or wrong LCD pin mapping | Re-check wiring vs. [§3](#3-hardware-and-pin-map) |
| No `LiveLeaf Setup` network | Device already provisioned (`wifi_setup=1`) | Factory reset ([§14.5](#145-factory-reset--re-provisioning)) |
| Joined the AP but no page | No captive portal | Open `http://192.168.1.1/` manually, disable mobile data |
| Phone cannot join the AP | AP requires PMF (802.11w) | Use a newer device; check the password `liveleaf` |
| Stuck on `<?>` / `Conn Fail/Wait..` after setup | Wrong credentials, 5 GHz-only or open network, weak signal | Wait for the SoftAP fallback (`<O>`, `192.168.1.1`), then re-submit credentials and reboot. If it never falls back, factory reset ([§14.5](#145-factory-reset--re-provisioning)) |
| Cannot find the device on the LAN | Dynamic IP, no mDNS | Read the IP from the LCD or router; set a DHCP reservation |
| `temp` and `humi` are `-1` | DHT11 wiring/pull-up, or polling faster than about 1 Hz | Check GPIO4 and the pull-up; poll every 3 s or slower |
| `soil` / `lamp` / `tank` are `-1` | ADC not initialized or driver error | Check the log for `ADC_MANAGER` errors |
| A raw value is stuck at `4095` or `0` | Floating pin or disconnected sensor | Check wiring and sensor power |
| Random resets under load | Status-task stack (2 KB) is tight for float formatting | Increase the stack in `start_app()` (for example 4096) |
| About 10 s pass at boot before Wi-Fi starts | Expected: every LCD log line blocks 2 s | None. Remove the `vTaskDelay` in `lcd_print_log()` if it matters |
| No `WebSocket Connected` in the log | `ip`/`token` never saved (check the `/setup/token` response), no reboot after saving, backend not reachable on port 5000 (firewall), or the server is not Socket.IO v4 | Re-run `POST /setup/token`, reboot, test with the reference stub |
| Connected, but no telemetry | The server never sends `push_sensor_val` (the device does not push by itself), or it rejected the token with `44` | Emit the command on a schedule; check the server-side token check |
| `pump_on` arrives but the pump does not run | Expected: the firmware only logs it | See [§16](#16-known-issues-and-technical-debt) item 1 |

---

## 16. Known issues and technical debt

This is a prototype for showcase, so this list is a **status and handover list**, not a defect list for production. Items marked 🚧 are expected to land later. File references are relative to `main/`.

**Functional gaps**

1. 🚧 **Automatic irrigation is not wired.** `relay_init()` / `start_watering()` are commented out in `app/main_app.c`; there is no control loop. The server's `pump_on` command is received but only logged.
2. **`/setup/token` and the server link landed with rough edges.** `setup_cloud_credentials` is a copy of the Wi-Fi handler (variables still named `ssid_input` / `pwd_input`, error text "Missing SSID or password", same fall-through bug). Both HTML pages declare the `url` input with `minlength="256" maxlength="256"` (copied from the token field). Both forms are headed "Wifi Station Settings", and the token input uses `type="token"` (not a valid input type) in `setup.html`.
3. 🟡 **The new Wi-Fi fallback is unverified.** After 5 failed retries `sta.c` calls `wifi_ap_setup()` from inside the Wi-Fi event handler. That runs `esp_netif_create_default_wifi_ap()` and `esp_wifi_init()` again while Wi-Fi is already initialized, on the event-loop task stack, so it may return an error or misbehave. Test on hardware. `wifi_setup` stays `1`, so every reboot retries STA first. `wifi_sta_connect()` still returns `ESP_OK` on failure.
4. **A mid-session Wi-Fi drop can strand the device in setup mode.** The disconnect handler retries 5 times (the counter resets on `GOT_IP`) and then calls `wifi_ap_setup()`; nothing ever returns the device to STA short of a reboot. This is a side effect of the new fallback (item 3).
5. 🚧 **No device ID, firmware version or timestamp** in any API or message. The token is the only identity ([§12](#12-integration-guide-backend)).

**Correctness bugs**

6. **`setup_wifi_handle` and `setup_cloud_credentials` error paths fall through** to the success response (`webserver/controller.c`).
7. **No length validation** on `ssid` / `pwd`: values over 31 / 63 bytes overflow stack buffers in `wifi/sta.c` at next boot. `token` / `url` have no limit beyond the 2048-byte body; `ws.c` truncates the URL at 511 bytes and sizes stack arrays from the stored lengths.
8. **LCD vs. dashboard disagree** on LAMP and TANK direction ([§7.3](#73-known-inconsistency-you-must-account-for)); OK thresholds are placeholders.
9. `start_app()` calls `lcd_print_log(lcd, ...)` **before** checking `lcd == NULL` (`app/main_app.c`).
10. `wifi_sta_connect()` blocks `app_main`, so the HTTP server is unavailable while connecting.
11. `statues_updater` stack is 2048 bytes, which is tight when formatting floats.

**Security (accepted prototype shortcuts)**

12. HTTP only, no authentication, CORS `*` on `/data`; anyone on the LAN can re-provision Wi-Fi via `POST /setup/wifi` or overwrite the backend token and IP via `POST /setup/token`.
13. Wi-Fi password and backend token stored in **plaintext** in NVS (NVS encryption is not enabled). The server link uses plain `ws://` with the token in the URL.
14. Default AP password `liveleaf` is hard-coded and identical on every device.

**Server link and other changes in snapshot 2**

15. **`app_websocket_start()` runs on every `WIFI_EVENT_STA_CONNECTED`** and never destroys the previous client, so each Wi-Fi reconnect can leave another client running. It also opens an NVS handle and never closes it, and it runs before DHCP assigns an IP, so the first attempt can fail until the library's auto-reconnect retries.
16. **`pump_on` only logs**, `pump_off` is commented out, and there is no duration, ack or error event.
17. **No periodic telemetry.** `push_sensor_data()` runs only in response to `push_sensor_val`.
18. **Hard-coded** `ws://`, port 5000 and path; the token is placed in the query string without URL-encoding.
19. `token` length is used for a variable-length stack array without checking for `-1` (only `ip` is checked). It is safe only because `/setup/token` writes both keys together.
20. The opcode filter accepts `0x09` (WebSocket Ping) where the continuation opcode (`0x00`) was probably intended, and fragmented messages are not reassembled.
21. Sensor reads and a blocking `esp_websocket_client_send_text(..., portMAX_DELAY)` run inside the WebSocket event callback.
22. A server that rejects the token (`44...`) is not detected by the device, and nothing on the LCD shows the server-link status.
23. **`lcd_print_log()` now blocks 2 s per call.** Boot is about 8 s longer, and while Wi-Fi is down the status line adds 2 s to every LCD cycle.
24. The dashboard labels the light tile **"Lux"**, but the value is still a percentage computed from the raw ADC reading.

**Housekeeping**

25. Unused requirements/dependencies: `openthread`, `esp_driver_ledc`, `esp_timer`, `esp_rom`, `dns_server`, and `vgerwen/lcd1602`.
26. `*_init()` declared but not defined in `ldr.h`, `soil_sensor.h`, `water_level.h`.
27. `routes.h` has no include guard; `controler.h` is misspelled; `start_setup_server()` is a misleading name.
28. `.vscode/settings.json` contains **machine-specific absolute paths** (home directory, clangd path, build dir). Adapt locally and avoid committing personal paths.
29. `read_nvs_int()` logs the pointer instead of the value; `lcd_print_value` relies on passing `"%%"` as a `%1.1s` argument to print a single `%`.
30. No license file or tests in the repository. The DHT/ADC code has no unit or host tests.
31. This README was written from a **static read of the source**; the project was not compiled or flashed while documenting it. The Socket.IO handshake was checked only against an emulation of `ws.c` and a Socket.IO server, not on a real device.

---

## 17. Proposed roadmap and API additions

💡 **Proposals only.** Nothing here exists. Agree on contracts across mobile / backend / AI / firmware before implementation.

**Firmware priorities**

1. Fix the `/setup/wifi` and `/setup/token` error paths and add input validation (§16 items 6-7).
2. Add `relay_init()` at boot and an **irrigation controller task** with safety interlocks (tank empty, max run time, cooldown, daily cap).
3. Add `GET /info` and a device identity (and include it in `sensor_data`).
4. Add SNTP (needs Wi-Fi) so any future push or log can be timestamped.
5. Verify the new Wi-Fi fallback on hardware, make it retry STA periodically instead of staying in the SoftAP until reboot (§16 item 4), and add a physical reset button (long-press to clear NVS).
6. Make `pump_on` real (relay init, non-blocking run, `pump_off`, duration, ack event) and decide between request-driven and periodic telemetry.
7. Optional: mDNS (`liveleaf-<id>.local`), OTA (partitions already exist), TLS/auth on the local API, `wss://` and a token in an auth payload instead of the URL, fix the server-link issues in §16 items 15-22.

**Proposed endpoints**

| Method | Path | Purpose |
|---|---|---|
| GET | `/info` | `{device_id, fw_version, uptime_s, wifi_rssi, wifi_mode}` |
| POST | `/pump` | `{duration_s}` start a watering run (device enforces limits) |
| GET | `/pump` | Pump state, last run, cooldown remaining |
| GET / PUT | `/config` | Soil thresholds, schedule, calibration (dry/wet raw per sensor) |
| POST | `/system/reboot` | Apply new Wi-Fi settings without a manual power-cycle |
| POST | `/system/reset` | Factory reset (clear NVS) |
| GET | `/data` (v2) | Add `ts`, `device_id`, per-field error flags, and calibrated `%` values |

**Proposed Socket.IO additions**

| Direction | Event / action | Purpose |
|---|---|---|
| device -> server | `sensor_data` (v2) | Add `device_id`, `fw`, `ts` (once SNTP exists) and per-field error flags |
| server -> device | `pump_on` with `{duration_s}` | Run the pump for a bounded time (device enforces limits) |
| server -> device | `pump_off`, `set_config` | Stop the pump; push thresholds, schedule and calibration |
| device -> server | `command_ack` | Result of a command (accepted, rejected and why) |
| device -> server | `pump_status`, `alert` | Pump started/finished; tank low, sensor failure |

**Open questions for the team**

- **Server-link contract (remaining):** `pump_on` parameters and safety limits, ack and error events, request-driven vs. periodic telemetry and its cadence, `wss://` and where the token travels. Who owns the spec?
- Who owns sensor calibration: firmware (`/config`), backend, or the app?
- What is the authoritative meaning of `lamp` and `tank` direction (wiring decision)?
- What are the agreed safety limits for the pump (max seconds per run, cooldown, runs per day)?

---

## 18. Revision history

| Snapshot | Source archive | Summary |
|---|---|---|
| 1 | `liveleaf-main.zip` | HTTP-only firmware: setup and dashboard pages, `GET /data`, `POST /setup/wifi`. `setup.html` posted to `/setup/token`, which had no route |
| 2 | `livelead-esp-main.zip` | See below |

**Changes in snapshot 2**

- **New `webserver/ws.c`**: Socket.IO v4 client (`esp_websocket_client` 1.8.0) to `ws://<ip>:5000`. Handles the Engine.IO handshake and ping/pong, receives `device_command` (`push_sensor_val`, `pump_on` log-only), emits `sensor_data`. Started from the Wi-Fi event handler on `STA_CONNECTED`.
- **New route `POST /setup/token`** (`setup_cloud_credentials`): stores `token` and `url` (as NVS key `ip`). `setup.html` gained a "Backend IP" input that sends `url`.
- **Wi-Fi fallback** (`wifi/sta.c`): after the 5th failed retry, `wifi_ap_setup()` is called to bring up the SoftAP. Unverified on hardware.
- **`lcd_print_log()` blocks 2 s** per call, which lengthens boot.
- **`get_formatted_metrics()` renamed `get_metrics()`** and declared in `main_app.h`.
- **`dashboard.html`**: now contains the Wi-Fi and token forms, and the light tile is labelled "Lux" (value unchanged).
- **Dependencies**: added `espressif/esp_websocket_client` ^1.8.0 (`dependencies.lock` also bumps the transitive `espp/*` packages to 1.3.11).
- **Unchanged**: sensors, ADC, pin map, partition table, boot order in `main.c`, `/data`, `/setup/wifi`.
