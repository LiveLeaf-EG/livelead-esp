# LiveLeaf: Automatic Irrigation IoT Device

Firmware for **LiveLeaf**, an ESP32-based smart plant-care device. It measures air temperature and humidity, ambient light, soil moisture and whether the water tank is full or empty, checks the readings against thresholds you set, waters the plant through a relay-driven pump (automatically or on command), and logs readings and watering events to CSV files in flash. It exposes an HTTP/JSON API on the local network and keeps a **Socket.IO (WebSocket) connection to a backend server** for remote reads and commands, so that the mobile app, backend and AI services can build on top of it.

> **Project stage: final alpha of the prototype / showcase, not production.** Read [§16](#16-known-issues-and-technical-debt) before connecting a real pump. Three things need attention first: the Socket.IO `start_watering` command has a bug that would leave the pump running for days, `GET /action/alerts` (which the dashboard also calls on load) can start the pump, and the relay polarity is unverified.
>
> **How to read this document.** It describes what the code in the latest snapshot does **today** (see [§18](#18-revision-history) for what changed). Everything else is marked:
> ✅ implemented · 🟡 present but not wired · 🚧 under construction (planned, not in the code yet) · ➖ out of scope for the prototype · ⚠️ implemented but unsafe or broken (see §16) · 💡 proposal (needs team agreement)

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
| Read temperature and humidity (AM2301) | ✅ | On demand, `dht11_read()`. The file keeps its old name; the sensor type in code is now `DHT_TYPE_AM2301` |
| Read light and soil moisture (ADC1) | ✅ | Raw 12-bit values. `GET /data` returns them raw ([§7](#7-sensor-data-pipeline)) |
| Tank level | ✅ | Now a **digital** input on GPIO16 (full / empty), no longer analog |
| Alerts and thresholds | ⚠️ | `alert_action()` compares readings with thresholds saved in NVS and `GET /action/alerts` returns the result. **Calling it can start the pump** ([§7.5](#75-alerts-and-automatic-irrigation)) |
| Soil calibration (`GET /calibrate/soil`) | 🟡 | Still stores a raw value, but **nothing reads it**. The tank calibration route was removed |
| 16x2 LCD status UI | 🟡 | **Disabled in the code.** Every LCD function is a stub that logs to serial (tag `NO-LCD`) |
| Buzzer | ✅ | 2 startup beeps, a 3 s alarm pattern, and a 2 s reset beep |
| Reset button (GPIO17) | ✅ | Press = beep, clear `wifi_setup`, reboot into setup mode ([§6](#6-wi-fi-provisioning-and-network-modes)) |
| First-time Wi-Fi setup via SoftAP, captive portal and web page | ✅ | SSID `LiveLeaf Setup`. In setup mode the sensors, relay and logging are **not initialised** ([§5.1](#51-boot-sequence-mainmainc)) |
| Station (STA) mode with credentials from NVS | ✅ | Up to 5 retries, then falls back to the SoftAP (**not verified on hardware**, see [§6.3](#63-sta-connection-behavior)) |
| mDNS | ✅ | `liveleaf.local`, service `_http._tcp` on port 80 |
| Time (SNTP) | ✅ | `pool.ntp.org`, hard-coded Cairo time zone. Used for CSV timestamps. **Delays the HTTP server by up to about 30 s without internet** |
| Web dashboard (`GET /`) | ✅ | Served from FATFS, polls `/data` every 3 s, shows an alerts panel (calls `/action/alerts` once on load) |
| `GET /data` | ✅ | JSON. **`soil` is raw again and `tank` is 0 or 1** (changed twice, see [§18](#18-revision-history)) |
| `POST /setup/wifi`, `POST /setup/token` | ✅ | Need a reboot to apply; see [known issues](#16-known-issues-and-technical-debt) |
| CORS and `OPTIONS` preflight | ✅ | `Access-Control-Allow-Origin: *` on most responses and a wildcard `OPTIONS` handler |
| Server link: Socket.IO v4 over WebSocket (`ws.c`) | ✅ | `ws://<ip>:5000`. Commands carry an optional `req_id` and are answered with `device_response` ([§8.6](#86-socketio-server-link-websocket)) |
| Telemetry push to the server | 🟡 | Only **on request** (`push_sensor_val`). No periodic push |
| CSV logging to flash | ✅ | One row every `interval` hours (default 1) plus every watering run, in `/data` ([§7.4](#74-csv-logging-to-flash)) |
| Log upload over the server link | ✅ | Now sent as text `log_chunk` / `log_done` events, which a stock Socket.IO server accepts |
| Pump relay driver | ⚠️ | GPIO26, push-pull, **active-high in the code** (polarity unverified) |
| Automatic irrigation | ⚠️ | Part of `alert_action()`: dry soil and a full tank start a 5 s run. Runs every `interval` hours **and on every `GET /action/alerts`** |
| Remote pump control over HTTP (`POST /action/watering`) | ⚠️ | Wired now, but no limits, and a `400` request still waters for 3 s |
| Remote pump control over the server link (`start_watering`) | ⚠️ | **Bug: the pump task receives a stack address as its duration** (about 12 days) |
| Plant settings (`POST /action/plant/info/pull`, WS `save_plant_data`) | ✅ | Thresholds (raw ADC for soil) and `interval` (hours) are **used** now. Unset thresholds are uninitialised memory |
| Authentication / TLS on the local API | ➖ | Plain HTTP, open access (acceptable for the prototype) |
| OTA updates | ➖ | Single 2 MB `factory` app slot, no OTA slots |
| Device ID and firmware version in messages | 🚧 | The token is the only identity |
---

## 2. System architecture

### 2.1 What exists today (firmware)

```mermaid
flowchart LR
    subgraph IN["Inputs"]
        DHT["AM2301 temp + humidity<br/>GPIO4"]
        LDR["LDR light<br/>GPIO34 - ADC1 CH6"]
        SOIL["Soil moisture<br/>GPIO32 - ADC1 CH4"]
        TANK["Tank level switch<br/>GPIO16 - digital"]
        BTN["Reset button<br/>GPIO17"]
    end

    subgraph FW["ESP32 firmware (ESP-IDF)"]
        SENS["Sensor drivers + get_metrics()<br/>main/sensors, main/app"]
        LOGT["Logging task<br/>every interval hours: CSV row + alert_action()"]
        WSC["Socket.IO client - ws.c<br/>telemetry, commands, log upload"]
        WEB["HTTP server :80<br/>11 handlers, CORS, captive redirect"]
        NVS[("NVS<br/>wifi, token, ip, plant settings")]
        FAT[("FATFS /static read-only<br/>setup.html, dashboard.html")]
        LOGFS[("FATFS /data read-write<br/>log_metrics.csv, log_watering.csv")]
        WIFI["Wi-Fi: SoftAP setup with captive portal, or STA<br/>+ mDNS + SNTP"]
    end

    subgraph OUT["Local outputs"]
        BUZ["Buzzer GPIO13"]
        LED["LEDs GPIO2 / 14 / 27"]
        LCD["LCD 16x2 (disabled in code)"]
        RELAY["Relay GPIO26"] --> PUMP["Water pump"]
    end

    CLIENT["Mobile app / browser"] <-->|"HTTP over Wi-Fi LAN"| WEB
    SERVER["Backend server :5000<br/>Socket.IO v4"] <-->|"ws:// over Wi-Fi"| WSC

    DHT --> SENS
    LDR --> SENS
    SOIL --> SENS
    TANK --> SENS
    BTN -->|"clear wifi_setup, reboot"| NVS
    SENS --> WEB
    SENS --> WSC
    SENS --> LOGT
    LOGT --> LOGFS
    LOGT -->|"alert_action()"| RELAY
    LOGT --> BUZ
    LOGT --> LED
    WEB -->|"/action/alerts, /action/watering"| RELAY
    WSC -->|"start_watering"| RELAY
    WEB --> LOGFS
    WEB <--> NVS
    NVS --> WSC
    NVS --> LOGT
    WEB --> FAT
    NVS --> WIFI
    WIFI --- WEB
    SENS -.->|"stub: serial log only"| LCD
```

Key architectural facts for other teams:

- The device is **both** a local HTTP server (clients on the same Wi-Fi network) **and** a Socket.IO client that connects out to the backend. Over that link the server asks for data and commands, and the device answers. Nothing is pushed on a timer.
- Sensors are read **on demand** (each `GET /data`, `push_sensor_val` and `GET /action/alerts`) and every `interval` hours by the logging task, which writes a timestamped CSV row to flash.
- The **alert and irrigation logic** (`alert_action()`) runs in the logging task **and on every `GET /action/alerts`**, so a request that looks read-only can start the pump ([§7.5](#75-alerts-and-automatic-irrigation)).
- State that survives a reboot lives in NVS (Wi-Fi credentials, setup flag, backend `token` and `ip`, plant settings) and in the CSV files on the `/data` partition.

### 2.2 End-to-end picture (prototype)

The device keeps a **Socket.IO (WebSocket) connection to the backend server**:

- The **token** and the **backend IP** are given to the device through `POST /setup/token` and stored in NVS. The connection is opened after Wi-Fi associates ([§8.6](#86-socketio-server-link-websocket)).
- The **server pulls** by sending `device_command` events (`push_sensor_val`, `start_watering`, ...) and the **device pushes** the answer: a `sensor_data` event, `log_chunk` events, and a `device_response` that echoes the command's `req_id`. Earlier snapshots called these commands "interrupts" in their log text. They are server-initiated commands, not hardware GPIO interrupts.
- The mobile app provisions the device over the local HTTP API and shows data coming from the backend. How the app talks to the backend is outside this firmware repository.

The full message protocol is in [§8.6](#86-socketio-server-link-websocket). The server can start the pump, request the CSV logs and push plant settings, and can correlate answers with a `req_id`. Telemetry is still sent only when requested.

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
| Temperature + humidity | **AM2301** (DHT21 type) | **4** | Single-wire; needs a pull-up on the data line. The code selects `DHT_TYPE_AM2301` (it was `DHT_TYPE_DHT11`); the source file is still called `dht11.c` |
| Light level | LDR in a voltage divider | **34** | ADC1 channel 6, input-only pin |
| Water tank level | Digital level switch (float-switch style) | **16** | Input with the internal pull-up. The pin reads LOW when the tank is **full** (`waterlevel_read()` returns `true` = full, `false` = empty). **A disconnected sensor reads as empty**. GPIO35 / ADC1 CH7 is no longer used for the tank |
| Soil moisture | Analog soil sensor | **32** | ADC1 channel 4. An I2C soil sensor driver is declared in `soil_sensor.h` (`i2c_master_init`, `chirp_loop`) but **not implemented** |
| Pump relay | Relay module | **26** | **Push-pull output, active-high in the code**: `1` = pump ON, `0` = OFF (`RELAY_ON 1`, `RELAY_OFF 0`). A source comment still says "active low" ([§16](#16-known-issues-and-technical-debt)) |
| Buzzer | Buzzer driven by a plain GPIO level | **13** | `1` = sounding (use an *active* buzzer). Startup: 2 beeps. Alarm: 1 s on, 1 s off, 1 s on. Reset: one 2 s beep |
| Red LED | LED | **14** | On while the pump runs (toggled by `start_watering()`) |
| Yellow LED | LED | **27** | On when the tank is empty and the soil is dry (set by `alert_action()`); off when the tank is full |
| Reset button | Push button to GND | **17** | Input with the internal pull-up, polled every 1 s. LOW = 2 s beep, clear `wifi_setup`, reboot into setup mode. There is no long-press or debounce, so a stray LOW resets the device |
| Onboard LED | LED | **2** | Configured as output, never driven |
| LCD 16x2 (HD44780), 4-bit mode | HD44780-compatible | **19, 18, 23, 22** (free) | **Disabled in the code.** The old pin list was `19, 18, 17, 16, 23, 22`, passed to `lcd_bus_gpio4_create(...)`, which is now commented out in `devices/lcd.c`. **GPIO16 and 17 are now used by the tank switch and the reset button**, so the old LCD wiring conflicts. To re-enable the LCD, restore the `jef-sure/hd44780` dependency, uncomment the code, re-wire two pins, and check the component header for the RS / E / D4-D7 mapping |

**Analog front end**

- The analog sensors (LDR and soil) use **ADC1** (safe to use while Wi-Fi is active, unlike ADC2). `adc_manager_init()` still configures channel 7 (GPIO35), but nothing reads it.
- Channels are configured with `ADC_ATTEN_DB_12` and the default bit width (12-bit). Raw values run from **0 to 4095** and usable input is up to roughly 3.1 V.
- No ADC calibration (`esp_adc_cali`) is applied. Values are uncalibrated and slightly non-linear.

**Relay wiring note.** `relay_init()` now drives GPIO26 as a normal push-pull output and **presets it to 0 before enabling the output**. In the code `0` = OFF and `1` = ON (active-high), but the comment next to the constants still says "active low". Most cheap relay modules are **active-low** (input low = relay ON). With such a module the pump would run from boot and stop only while the pin is high. **Check the polarity of your relay module on the bench, without the pump connected, before first use.**

**Pin-conflict warnings to check on your board**

- GPIO16 and GPIO17 (tank switch, reset button) are **reserved for PSRAM on WROVER modules**. Use a board without PSRAM, such as an ESP32-WROOM dev kit.
- GPIO13 and GPIO14 are **JTAG** pins (MTCK, MTMS). Using JTAG debugging conflicts with the buzzer and red LED.

---

## 4. Repository layout and tech stack

```
liveleaf/
├── CMakeLists.txt              # ESP-IDF project (project name: liveleaf)
├── .openpost/                  # API-client workspace (saved request and response examples)
├── partitions.csv              # Custom partition table (4 MB flash layout)
├── dependencies.lock           # Pinned managed components (IDF 6.1.0, target esp32)
├── .devcontainer/              # Docker dev container (espressif/idf image)
├── .vscode/                    # Editor config (machine-specific paths, see §16)
└── main/
    ├── main.c                  # app_main(): boot sequence
    ├── CMakeLists.txt          # Sources, REQUIRES, FATFS image creation
    ├── idf_component.yml       # Managed dependencies
    ├── app/main_app.[ch]       # start_app(), logging task, alert_action(), Metrics_t
    ├── sensors/                # adc.c, dht11.c, ldr.c, soil_sensor.c, water_level.c
    ├── devices/                # lcd.c (stubbed), buzzer.c, led.c, water_pump.c, buttons.c (reset button)
    ├── fs/                     # fatfs_driver.c (read-only /static + read-write /data), nvs_driver.c
    ├── wifi/                   # driver.c (netif/events/DHCP), ap.c (SoftAP, captive portal, DNS), sta.c (station + mDNS),
    │                           # ntp.c (SNTP and time zone)
    ├── webserver/              # app.c (server + helpers), controller.c (handlers),
    │                           # routes.h (URI table), controler.h (handler decls),
    │                           # ws.c (Socket.IO / WebSocket client to the backend),
    │                           # WebServer.md and WebSocket.md (the team's API notes, partly outdated)
    └── storage/                # setup.html, dashboard.html -> flashed to FATFS
```

> The handler header is spelled `controler.h` (one `l`). Keep that spelling when including it.

**Other documentation in the repository.** `main/webserver/WebServer.md` and `main/webserver/WebSocket.md` are the team's earlier API notes, and `.openpost/` holds a saved request to `GET http://liveleaf.local/action/alerts` with its real response. Parts of the two Markdown files describe an earlier snapshot (for example `/calibrate/tank`, binary log frames, periodic `sensor_data`, and bugs that have since been fixed). **Where they disagree with this README, this README follows the code** in the latest snapshot.

**Tech stack**

| Item | Value |
|---|---|
| Language / framework | C, ESP-IDF **6.1.0** (pinned in `dependencies.lock`), FreeRTOS |
| Build | CMake ≥ 3.22, `idf.py` |
| Target / flash | `esp32`, **4 MB** flash layout |
| Managed components | `espressif/cjson` 1.7.19~2, `esp-idf-lib/dht` 1.2.0, `espressif/esp_websocket_client` 1.8.0, `espressif/mdns` 1.14.0. (`jef-sure/hd44780` is commented out) |
| Declared but unused | `espp/dns_server` 1.3.10 (the captive portal now has its own DNS code in `ap.c`), `vgerwen/lcd1602` 1.1.0, and `esp_driver_i2c` (no I2C code yet) |
| IDF version | The manifest says `>=4.1.0`, but the project is pinned and built with **6.1.0**. Use 6.1 |

**Flash partition table** (`partitions.csv`)

| Name | Type / subtype | Offset | Size | Purpose |
|---|---|---|---|---|
| `nvs` | data / nvs | 0xA000 | 12 KB | Wi-Fi credentials, setup flag, backend token and IP |
| `otadata` | data / ota | 0xD000 | 8 KB | OTA state (unused: there are no OTA app slots now) |
| `phy_init` | data / phy | 0xF000 | 4 KB | RF calibration data |
| `factory` | app / factory | 0x10000 | 2 MB | The firmware (single app slot; `ota_0` and `ota_1` were replaced) |
| `data_r` | data / fat | 0x210000 | 128 KB | **`/static`**: read-only FATFS with the HTML pages |
| `data_rw` | data / fat | 0x230000 | 0x1D0000 (about 1.8 MB) | **`/data`**: read-write FATFS with wear levelling for the CSV logs. Formatted automatically on the first mount |

The table still ends exactly at 4 MB, so the board needs **4 MB or more** of flash. The `ota_1` line is commented out in `partitions.csv`.

---

## 5. Device pipeline: boot to steady state

### 5.1 Boot sequence (`main/main.c`)

```mermaid
flowchart TD
    A["app_main"] --> B["storage_setup: mount /static read-only and /data read-write"]
    B --> C["nvs_init"]
    C --> D["open NVS namespace nvs"]
    D -->|"handle == 0"| X["abort"]
    D --> E["read wifi_setup flag (default 0)"]
    E --> G{"wifi_setup == 1 ?"}
    G -->|"no: setup mode"| H["start_setup_server: SoftAP 192.168.1.1, captive DNS, mDNS"]
    G -->|"yes"| I["wifi_sta_connect: blocks until IP or retries exhausted"]
    I --> F["start_app: mDNS, SNTP wait, relay, buzzer, LEDs, ADC, reset button, tank input, logging task"]
    H --> J["webserver_register: HTTP server, 11 handlers"]
    F --> J
    J --> K["close NVS handle, app_main returns"]
```

Notes:

- **`start_app()` runs only in the STA branch**, after `wifi_sta_connect()` (even if the connection failed). In a **setup-mode boot** it is never called, so the **ADC, relay, LEDs, buzzer, reset button, tank input and logging task are not initialised**. In that mode `GET /data` returns `-1` for `lamp` and `soil`, `tank` is meaningless (the pin is not configured), and watering does nothing. Provision Wi-Fi, reboot, then use the sensors. After a STA failure, the SoftAP fallback happens *and* `start_app()` still runs.
- **The HTTP server starts after `start_app()`.** `start_app()` calls `print_time()`, which waits for SNTP: 1 to 3 s with internet, **up to about 30 s without it** (15 tries of 2 s). The device is not reachable over HTTP until that wait and the startup beeps (about 1.5 s) are over.
- `start_app()` order: `start_mdns()`, `print_time()`, `relay_init()`, `init_buzzer()`, startup beeps, `led_config()`, `adc_manager_init()`, `button_init()`, `waterlevel_init()`, then the logging task.
- `storage_setup()` mounts `/static` (read-only) and `/data` (read-write, `format_if_mount_failed = true`). Both use `ESP_ERROR_CHECK` in `main.c`, so a missing partition causes an **abort and reboot loop**.
- `start_mdns()` uses `ESP_ERROR_CHECK`. It is called from `wifi_ap_setup()` (setup mode) **and** from `start_app()` (STA boot). In the **SoftAP fallback** both run in the same boot, so mDNS is initialised twice. This may abort the boot (unverified, [§16](#16-known-issues-and-technical-debt)).
- `wifi_sta_connect()` **blocks `app_main`** until the connection attempt finishes (success or 5 failed retries).
- The server link starts from the Wi-Fi event handler: on `WIFI_EVENT_STA_CONNECTED` it calls `app_websocket_start()`, which reads `ip` and `token` from NVS and opens the Socket.IO connection (skipped silently if `ip` is missing).
- `app_main` returns at the end. Everything afterwards runs in FreeRTOS tasks.

### 5.2 Runtime tasks

| Task | Created by | Priority | Stack | Responsibility |
|---|---|---|---|---|
| `Sensor Thread Read` (`statues_updater`) | `start_app()` (STA boot only) | 3 | 2048 B | Waits 5 s, logs the metrics once, waits 5 s, reads `interval` (hours) from NVS **once**, then loops: `write_metrics_logs()`, `alert_action()`, sleep `interval` hours |
| `button_task` | `button_init()` | 5 | 2048 B | Polls GPIO17 every 1 s. On LOW: beep, clear `wifi_setup`, `esp_restart()` |
| `Start Watering` (one per run) | `xTaskCreate()` in `alert_action()`, `start_watering_handle` and the WS `start_watering` command | 3 | 2048 B | Runs the pump for the given milliseconds, writes the watering log, deletes itself |
| `dns_server` | `wifi_ap_setup()` | 5 | 3072 B | Wildcard DNS on UDP 53 for the captive portal (SoftAP only) |
| `httpd` | `httpd_start()` | ESP-IDF default | default | Serves HTTP on port 80 (16 URI handlers configured, wildcard matching on) |
| WebSocket client task | `esp_websocket_client_start()` | library default | library default | Runs the Socket.IO connection. `device_command` events are handled in its event callback, **not** in the HTTP task |
| Wi-Fi / lwIP / SNTP / mDNS / event loop | ESP-IDF | n/a | n/a | Network stack |

> ⚠️ Two tasks with **2048-byte stacks** do file I/O (`Sensor Thread Read` writes the CSV, `Start Watering` writes the watering log with `fopen` and `fprintf`). That is very likely too small. If the device resets when a log row is written or a pump run ends, raise those stacks (4096 or more).

The per-sensor `*_start_thread()` functions are **no-op stubs**. There is no other background sampling.

### 5.3 Startup indications

The LCD is disabled, so everything is on the serial log (`idf.py monitor`):

1. Boot logs, `got ip:...`, SNTP and mDNS lines.
2. Two beeps from the buzzer (about 1.5 s, blocking).
3. `NO-LCD` line `Ready!` from the status task.
4. About 5 s later: one `NO-LCD` line per metric (`TEMP 24.0C K`, `HUMI ...`, `LAMP ...`, `SOIL ...`, `TANK ...`). A trailing `K` means "OK", `!` means out of range or a read error.
5. About 5 s after that: `Updating metrics...`, `Writing metrics logs...`, `Log saved!`, `Checking alerts...`. After that, the same every `interval` hours.

---

## 6. Wi-Fi provisioning and network modes

The device has two modes, selected once at boot by the NVS flag `wifi_setup`.

| | **Setup mode** (SoftAP) | **Normal mode** (Station) |
|---|---|---|
| When | `wifi_setup` missing or 0, **or** after 5 failed STA retries (fallback) | `wifi_setup == 1` |
| Network | Device creates AP `LiveLeaf Setup` | Device joins your router |
| Credentials | SSID `LiveLeaf Setup`, password `liveleaf` | From NVS (`ssid`, `pwd`) |
| Security | WPA2-PSK, PMF capable (not required) | Accepts WPA/WPA2 or stronger. **Open networks are not supported** |
| Address | `192.168.1.1/24` (device runs DHCP) | IP from router DHCP. Find it with mDNS (`liveleaf.local`) or the router's client list |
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
    U->>D: OS probe (any host): DNS answered with 192.168.1.1, HTTP 404 redirected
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
    Note over D: mDNS advertises liveleaf.local
    D->>B: Socket.IO connect ws://ip:5000 (on association)
    U->>D: GET http://IP/data
```

Important behaviors:

- **Captive portal (new).** In setup mode the DHCP server offers the ESP as the DNS server and advertises the portal URL (DHCP option 114), a small DNS task answers every A query with `192.168.1.1`, and any unknown URL gets `302` to `http://192.168.1.1/`. Phones normally open the setup page by themselves. Opening `http://192.168.1.1/` by hand still works. ⚠️ The 404 redirect is registered in **every** mode, so in STA mode a mistyped path is also redirected to `192.168.1.1` ([§16](#16-known-issues-and-technical-debt)).
- **Reset button (new).** Pressing the button on GPIO17 clears `wifi_setup` and reboots into setup mode. The Wi-Fi credentials, token and settings stay in NVS, so the setup page does not need them again unless they changed. The button only exists after a STA boot.
- **There is no automatic reboot** after saving credentials. The client must tell the user to power-cycle or reset the board.
- `setup.html` and `dashboard.html` carry three forms: **Wi-Fi**, **WebServer and Remote Settings** (token + backend IP, [§8.5](#85-post-setuptoken)) and **Soil Moisture Calibration** (the tank calibration form was removed). A provisioned device can therefore be re-configured from the LAN. The server link only starts when Wi-Fi associates, so **reboot after saving the token too**. The calibration button in the web pages is still broken ([§16](#16-known-issues-and-technical-debt)).
- **In a setup-mode boot the sensors are off** ([§5.1](#51-boot-sequence-mainmainc)). Use the soil calibration, the watering routes and the alerts only after the device has rebooted into STA mode.
- **Credentials are not validated.** `wifi_setup=1` is written as soon as the strings are saved.
- **Fallback to AP mode (new).** After the 5 failed STA retries the event handler calls `wifi_ap_setup()`, which switches the radio to the SoftAP so the user can submit new credentials. `wifi_setup` stays `1`, so after a reboot the device tries STA first again. ⚠️ **Not verified on hardware**: it re-runs `esp_wifi_init()` inside the Wi-Fi event handler ([§16](#16-known-issues-and-technical-debt)). If it does not work, erase NVS ([§14.5](#145-reset--re-provisioning)).
- After joining the router the device advertises itself with **mDNS** as `liveleaf.local` (service `_http._tcp`, port 80, [§11.2](#112-finding-the-device)). The LCD no longer shows the IP because it is disabled in the code.

### 6.2 NVS data model

Namespace: `"nvs"`.

| Key | Type | Meaning |
|---|---|---|
| `wifi_setup` | int32 | `1` = credentials stored, boot in STA mode. Missing or `0` = setup mode |
| `ssid` | string | Wi-Fi network name |
| `pwd` | string | Wi-Fi password (**stored in plaintext**) |
| `token` | string | Backend auth token (**plaintext**), written by `POST /setup/token` |
| `ip` | string | Backend host/IP, written by `POST /setup/token` from the JSON field `url` |
| `soil` | int32 | Raw ADC reading saved by `GET /calibrate/soil`. **Nothing reads it any more** |
| `tank` | int32 | Unused (the tank calibration route was removed; the tank is a digital switch now) |
| `h_soil`, `l_soil`, `h_temp`, `l_temp`, `h_humi`, `l_humi`, `interval` | int32 | Plant settings saved by `POST /action/plant/info/pull` or the WS `save_plant_data` command. **Used now** by `alert_action()` (thresholds; soil in **raw ADC counts**) and by the logging loop (`interval`, in **hours**, read once at boot). Unset thresholds are uninitialised memory ([§7.5](#75-alerts-and-automatic-irrigation)) |

### 6.3 STA connection behavior

- Scan method: all channels; minimum auth threshold `WPA_WPA2_PSK`.
- On `STA_DISCONNECTED` the event handler retries up to **5** times, then sets a fail bit and **calls `wifi_ap_setup()`** (SoftAP fallback).
- On `STA_CONNECTED` (Wi-Fi association, **before** DHCP gives an IP) it calls `app_websocket_start()`.
- The fallback SoftAP includes the captive portal and calls `start_mdns()`. `start_app()` then calls `start_mdns()` again, so in a fallback boot mDNS is initialised twice (see [§5.1](#51-boot-sequence-mainmainc)).
- On `GOT_IP` the retry counter resets. The **same handler also covers later disconnects**: if the router drops the device, it gets 5 fresh retries and then, with the new fallback, **switches to the SoftAP until the next reboot**. A short router outage can therefore leave a provisioned device in setup mode (SoftAP `LiveLeaf Setup`, `192.168.1.1`) and unreachable on the LAN. There is no timer that retries STA again.

---

## 7. Sensor data pipeline

```
Sensor -> GPIO / ADC1 -> raw value (0-4095), a float (AM2301) or true/false (tank) -> -1 on error
   -> get_metrics()
   -> (a) GET /data                temp, humi, lamp raw, soil raw, tank 0/1
   -> (b) Socket.IO sensor_data    the same five fields (also in device_response.data)
   -> (c) CSV row every interval hours   soil as percent (fixed formula), tank as full/empty
   -> (d) alert_action()           thresholds from NVS -> alerts, alarm, watering
```

### 7.1 Signals

| Signal | Sensor | `GET /data` and `sensor_data` | CSV column | Error value |
|---|---|---|---|---|
| `temp` | AM2301 | float, °C | `temperature(C)` | `-1` |
| `humi` | AM2301 | float, %RH | `humidity(%)` | `-1` |
| `lamp` | LDR | int, raw ADC 0-4095 | `lamp(LDR Raw 0-4095)`, raw | `-1` |
| `soil` | Soil moisture | int, raw ADC 0-4095 | `soil moisture(%)` = `100 - raw / 4095 * 100` | `-1` |
| `tank` | Digital level switch | `0` or `1` (`1` = full) | `tank(full/empty)` | none (always 0 or 1) |

- `temp` and `humi` fail **together**: one sensor failure sets both to `-1`.
- The AM2301 (a DHT21-class sensor) replaced the DHT11. It has a wider range and better accuracy than the DHT11, but it still allows only about one reading every 2 s. Check the datasheet of your exact part for the ranges.
- **Higher raw soil = drier.** Soil is raw everywhere except the CSV and the dashboard.
- **The tank cannot report an error.** A disconnected switch reads as "empty", which triggers the alarm instead of watering (the safe direction).
- Each `GET /data`, `push_sensor_val` and `GET /action/alerts` performs **fresh blocking reads** (no cache).
- In a **setup-mode boot** the ADC is not initialised: `lamp` and `soil` are `-1` and `tank` is meaningless ([§5.1](#51-boot-sequence-mainmainc)).

### 7.2 Soil: raw, percent and calibration

- The percent value is `100 - raw / 4095 * 100`, with **no calibration**. It is computed by the firmware for the CSV and by the browser for the dashboard. `GET /data` and the Socket.IO telemetry carry the raw value.
- `GET /calibrate/soil` still stores the current raw reading in NVS (key `soil`), and the page button now says "Calibrate **Dry** Soil". **Nothing reads the stored value any more**, so there is currently no calibration. The tank calibration route and the old calibrated percentages were removed.
- Soil thresholds for the alerts are **raw ADC counts** ([§7.5](#75-alerts-and-automatic-irrigation)). Measure the raw reading of your sensor in dry air and in water, then choose thresholds between them.

### 7.3 Where each value is used

| Output | `soil` | `tank` | `lamp` |
|---|---|---|---|
| `GET /data`, `sensor_data`, `device_response.data` | raw | `0` / `1` | raw |
| CSV `log_metrics.csv` | percent (`100 - raw / 4095 * 100`) | `full` / `empty` | raw |
| Web dashboard | percent, computed in the browser | "Full" / "Empty" (with a stray ` %` after it) | "Lux", estimated in the browser from raw (assumes a 10 kΩ divider and fixed constants, **a rough estimate**) |
| Serial `NO-LCD` flag | `K` when raw `< 2048` | `K` when the tank is full | `K` when raw `< 2048` |
| `alert_action()` | raw, compared with `l_soil` / `h_soil` | empty flag | not used |

The contradictions of the previous snapshots are gone: soil and lamp are raw over both HTTP and Socket.IO, and the tank is a boolean everywhere. Consumers should keep the **raw** values and apply their own calibration.

### 7.4 CSV logging to flash

The logging task appends one row every `interval` hours to `/data/log_metrics.csv`, and every pump run appends a row to `/data/log_watering.csv`. Read them with `GET /logs/metrics` and `GET /logs/watering` ([§8.8](#88-csv-log-endpoints)) or the Socket.IO log commands ([§8.6](#86-socketio-server-link-websocket)).

`log_metrics.csv`

```
time,soil moisture(%),temperature(C),humidity(%),lamp(LDR Raw 0-4095),tank(full/empty)
2026-11-19 18:00:12,26.739927,24.000000,55.000000,1830,full
```

`log_watering.csv`

```
time,delay(Seconds),amount(L)
2026-11-19 18:00:15,5.000000,3.000000
```

Things to know before using this data:

- **Cadence:** every `interval` hours. `interval` is read from NVS **once** when the logging task starts (default 1), so a new value needs a reboot. A value of 0 or less becomes **6 hours** (the log message wrongly says 1).
- **Timestamps are local Cairo time with no offset** (`YYYY-MM-DD HH:MM:SS`). The time zone is hard-coded as `EET-2EEST,M4.5.5/0,M10.5.4/24` in `wifi/ntp.c`, so times are ambiguous when the clocks change. The clock comes from SNTP (`pool.ntp.org`), which `start_app()` now waits for **before** the first row, so a `1970` timestamp only appears when SNTP failed.
- **The header is written only when the file is created.** A file created by an older firmware keeps its old header (the last column was `tank(%)`), so columns can mix. Erase the `data_rw` partition after upgrading ([§14.5](#145-reset--re-provisioning)).
- A failed soil read is written as `-1.000000` (the error is preserved now). Temperature and humidity show `-1.000000`.
- `amount(L)` is **not measured**. It is `0.6 * seconds`, a hard-coded flow-rate guess.
- Numbers are written with `%f` (6 decimals).
- The files live on the 1.8 MB `data_rw` partition and grow forever. There is **no rotation and no delete route**.
- If a file cannot be opened the row is skipped. The alert logic still runs.

### 7.5 Alerts and automatic irrigation

`alert_action()` in `app/main_app.c` checks the readings against the thresholds saved in NVS and acts on them. It is called from **two places**:

1. The logging task, every `interval` hours, after the CSV row.
2. **Every `GET /action/alerts`** request ([§8.11](#811-get-actionalerts)). The dashboard sends one such request each time it loads.

What it does:

1. Reads `h_temp`, `l_temp`, `h_humi`, `l_humi`, `h_soil`, `l_soil` from NVS into local variables. **There are no defaults:** a key that was never saved leaves its variable with uninitialised memory.
2. Calls `get_metrics()` and builds an alert byte.
3. If the soil is dry it either raises the alarm or starts a pump run.

| Bit | Key in `/action/alerts` | Condition |
|---|---|---|
| `0x01` | `l_temp` | `temp < l_temp` |
| `0x02` | `h_temp` | `temp > h_temp` |
| `0x04` | `l_humidity` | `humidity < l_humi` |
| `0x08` | `h_humidity` | `humidity > h_humi` |
| `0x10` | `l_soil` | raw `soil > l_soil` (the soil is **dry**) |
| `0x20` | `h_soil` | raw `soil < h_soil` (the soil is **too wet**) |
| `0x40` | `tank` | the soil is dry **and** the tank is empty (only evaluated in the dry branch) |

Actions when the soil is dry (`soil > l_soil`):

| Tank | Action |
|---|---|
| Empty | Yellow LED on, `play_alarm()` (about 3 s, **blocking the caller**) |
| Full | Yellow LED off, then a new `Start Watering` task for **5 s** (`xTaskCreate`) |

**Units and naming:**

- Soil thresholds are **raw ADC counts**, and the names are "inverted" relative to the numbers: `l_soil` is the raw value **above** which the soil counts as dry (for example 3000), `h_soil` the raw value **below** which it counts as too wet (for example 1500). So `l_soil` must be numerically **greater** than `h_soil`. The example values in `WebServer.md` (`h_soil` 80, `l_soil` 30) would make every reading "dry" and water on every check.
- Temperature and humidity thresholds are in °C and %RH.
- `interval` is in **hours**.

**Caveats (see [§16](#16-known-issues-and-technical-debt)):**

- **Save all six thresholds before connecting the pump.** On a fresh device the thresholds are uninitialised, so the first alert and watering decisions are unpredictable.
- **Read errors raise alerts:** temperature `-1` sets `l_temp`, humidity `-1` sets `l_humidity`, soil `-1` sets `h_soil` (but never waters).
- **A GET can water the plant.** While the soil is dry and the tank is full, each `GET /action/alerts` starts another 5 s run. A client that polls this route would water continuously.
- Runs are not serialised (no mutex): overlapping runs switch the relay off when the first one ends.
- The only cooldown on the automatic path is the `interval`. The duration (5 s) is hard-coded, and the pump task has a 2 KB stack.
- A captured response from a real device (`.openpost/session.json`): `{"l_temp":true,"h_temp":false,"l_humidity":true,"h_humidity":false,"l_soil":true,"h_soil":false,"tank":false}`. It shows a dry soil with a full tank, so by the code that request also started a 5 s run (the capture does not show the pump itself).

This is also the on-device baseline that any AI recommendation should be compared against ([§13.4](#134-how-ai-should-and-should-not-control-the-pump-)).

---

## 8. HTTP API reference

### 8.1 Conventions

| | |
|---|---|
| Base URL | `http://liveleaf.local/` (mDNS) or `http://<device-ip>/`. In setup mode the IP is `192.168.1.1` |
| Transport | **Plain HTTP on port 80.** No TLS |
| Auth | **None** (prototype). Any client on the same network can call every endpoint |
| Format | JSON (`application/json`) for data. Errors are plain text |
| Error bodies | ESP-IDF style: HTTP status + short text message |
| Versioning | None |
| CORS | Most handlers add `Access-Control-Allow-Origin: *`, and a wildcard `OPTIONS` handler answers any preflight with `204` and `Allow-Methods: GET, POST, PUT, DELETE, OPTIONS`, `Allow-Headers: *`. Browser clients can therefore call the POST routes. Error responses sent with `httpd_resp_send_err` may lack the header |
| Concurrency | Default ESP-IDF HTTP server: a small number of simultaneous sockets (about 7). Reuse/close connections politely |
| Always available | All routes are registered in **both** modes. The sensor, soil-calibration, pump and alert routes need `start_app()` and only work after a **STA boot** |
| 404 | **Any unknown path gets `302` to `http://192.168.1.1/`** (the captive-portal redirect), in every mode. This includes the removed `/calibrate/tank` |

**Routes at a glance**

| Method | Path | Purpose | Section |
|---|---|---|---|
| GET | `/` | HTML UI (`dashboard.html` or `setup.html`) | [§8.2](#82-get-) |
| GET | `/data` | Sensor snapshot (JSON) | [§8.3](#83-get-data) |
| POST | `/setup/wifi` | Save Wi-Fi credentials | [§8.4](#84-post-setupwifi) |
| POST | `/setup/token` | Save backend token and IP | [§8.5](#85-post-setuptoken) |
| GET | `/calibrate/soil` | Store the current raw soil reading (unused by the firmware) | [§8.7](#87-calibration-endpoint) |
| GET | `/logs/metrics`, `/logs/watering` | Download the CSV logs | [§8.8](#88-csv-log-endpoints) |
| POST | `/action/watering` | Start the pump for `duration` seconds | [§8.9](#89-watering-over-http) |
| POST | `/action/plant/info/pull` | Save thresholds and the logging interval | [§8.10](#810-plant-settings) |
| GET | `/action/alerts` | ⚠️ Evaluate the alerts **and act on them** (can start the pump) | [§8.11](#811-get-actionalerts) |
| OPTIONS | `/*` | CORS preflight (`204`) | n/a |

The server is configured for **16 URI handlers** with **wildcard URI matching**; 11 are registered.

### 8.2 `GET /`

Returns the HTML UI. The page depends on the current Wi-Fi mode:

| Wi-Fi mode | Response |
|---|---|
| STA | `dashboard.html`: temperature, humidity, soil % (computed in the browser), tank Full/Empty, a "Lux" estimate from the raw `lamp` value, and an alerts panel (**one call to `/action/alerts` per page load**, which can start the pump). It polls `/data` every 3 s and carries the Wi-Fi, token and soil-calibration forms |
| anything else (AP) | `setup.html` |

- `200 text/html`, streamed in 256-byte chunks from `/static/*.html`.
- `500 Failed to open HTML file` if the file or Wi-Fi mode can't be read.

This route is for humans and browsers. **Mobile apps should use `/data`.**

### 8.3 `GET /data`

Returns one fresh snapshot of all sensors.

```bash
curl -s http://liveleaf.local/data
```

```json
{"temp":24.5,"humi":60,"lamp":1830,"soil":3000,"tank":1}
```

| Field | Type | Unit | Range | On failure |
|---|---|---|---|---|
| `temp` | number | °C | sensor range | `-1` |
| `humi` | number | %RH | 0-100 | `-1` |
| `lamp` | integer | raw ADC counts | 0-4095 | `-1` |
| `soil` | integer | **raw ADC counts** (higher = drier) | 0-4095 | `-1` |
| `tank` | integer | `1` = full, `0` = empty | 0 or 1 | none |

> ⚠️ **Changed in snapshot 4.** `soil` is raw again (snapshot 3 returned a calibrated percentage) and `tank` is `0` or `1` (it was a percentage). The Socket.IO `sensor_data` event now carries exactly the same fields ([§8.6](#86-socketio-server-link-websocket)).

Response headers: `Content-Type: application/json`, `Access-Control-Allow-Origin: *`, `Cache-Control: no-store`.

Rules of thumb:

- A `-1` means "this sensor failed to read". It is **not a measurement**. Drop it or store it as `null`.
- In a **setup-mode boot** the ADC is not initialised, so `lamp` and `soil` are `-1` and `tank` is meaningless ([§5.1](#51-boot-sequence-mainmainc)).
- The response always has HTTP `200` as long as the server could build the JSON. Sensor errors are reported **in-band** as `-1`. `500` is returned only if JSON allocation fails.
- **Poll no faster than every 2-3 seconds**, because the AM2301 allows about one reading per 2 s.
- The payload has **no timestamp, device ID or firmware version**. Whoever polls must attach them.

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
| Status on the device | Serial log tag `LIVELEAF_WS` only |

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
    S-->>D: 42["device_command",{"req_id":"a1b2","action":"push_sensor_val"}]
    D->>S: 42["sensor_data", {"temp":24,"humi":55,"lamp":1830,"soil":3000,"tank":1}]
    D->>S: 42["device_response", {"req_id":"a1b2","status":"success","data":{...}}]
```

**Messages**

| Direction | Event | Payload | Meaning |
|---|---|---|---|
| server -> device | `device_command` | `{"action": "<name>", "req_id": "<optional string>", ...}` | A command. See the next table |
| device -> server | `device_response` | `{"req_id", "status": "success" or "failed", "data"?}` | Answer to a command that carried a string `req_id` |
| device -> server | `sensor_data` | `{"temp","humi","lamp","soil","tank"}` | One telemetry snapshot. Same fields as `GET /data` (`soil` raw, `tank` 0/1) |
| device -> server | `log_chunk` | `{"filename", "chunk"}` | One piece (up to 1024 bytes of text) of a CSV file |
| device -> server | `log_done` | `{"filename"}` | The file is complete |

**`device_command` actions**

| `action` | Extra fields | Status | What the device does |
|---|---|---|---|
| `push_sensor_val` | none | ✅ | Reads all sensors and emits one `sensor_data` event. With a `req_id` it also answers `device_response` with the same values in `data` |
| `push_sensor_log` | none | ✅ | Sends `/data/log_metrics.csv` as `log_chunk` events (20 ms apart), then `log_done` |
| `push_watering_log` | none | ✅ | The same for `/data/log_watering.csv` |
| `start_watering` | `duration` (seconds, number) | ⚠️ | Starts a pump task. **Bug: the task receives the address of a local variable instead of the duration**, so the pump would run for roughly 12 days ([§16](#16-known-issues-and-technical-debt)). Do not use until fixed |
| `save_plant_data` | `data` (object, [§8.10](#810-plant-settings)) | ✅ | Stores the optional plant settings in NVS (without `commit_nvs`) |
| anything else | n/a | n/a | `device_response` with `status: "failed"` (if there is a `req_id`) |

About `device_response`: `success` only means the command was **accepted**. For `start_watering` it is sent right after the task is created, long before the pump stops. `failed` means a missing or non-numeric `duration`, an unknown action, a missing log file, or a client that is not connected. Without a string `req_id` the device sends no response.

Raw frames, as they appear on the wire:

```
server -> device   42["device_command",{"req_id":"a1b2","action":"push_sensor_val"}]
device -> server   42["sensor_data", {"temp":24,"humi":55,"lamp":1830,"soil":3000,"tank":1}]
device -> server   42["device_response", {"req_id":"a1b2","status":"success","data":{"temp":24,"humi":55,"lamp":1830,"soil":3000,"tank":1}}]
device -> server   42["log_chunk", {"filename":"/data/log_metrics.csv","chunk":"time,soil moisture(%),..."}]
device -> server   42["log_done", {"filename": "/data/log_metrics.csv"}]
```

**Behavior to design around**

- **Telemetry is on request only.** `WebSocket.md` says `sensor_data` can also be periodic, but nothing sends it except `push_sensor_val`. To build a time series the backend must emit the command on a schedule (every 5 s or slower). The device also logs to its own CSV every `interval` hours.
- **Correlate with `req_id`.** Use a unique string per command. A log upload can take many seconds, so give such commands a long timeout.
- **Reassemble logs by `filename`**: concatenate the `chunk` strings in arrival order until `log_done`. Chunks are cut at 1024 bytes and may split a line. `log_done` is sent even if a chunk failed to send, so check the size or line count.
- The `device_response` is built in a 512-byte buffer, so a large `data` object would be cut. Only `push_sensor_val` carries `data`, and it is small.
- **No device ID or timestamp** in the messages. The connection (token) is the identity. Stamp readings when they arrive.
- **A rejected token is invisible to the device.** The server answers the CONNECT with a `44{...}` packet, which the firmware ignores, and the device keeps answering pings. Detect and log rejects on the server side.
- The pump now runs in its own task, so a watering run no longer blocks the WebSocket task. Sensor reads and log streaming still do.
- **The backend must validate and bound `duration`** (for example 1 to 10 s): the device enforces no limit, and no tank check applies to manual commands.
- Incoming events are parsed only when a single text frame holds a two-element array `["name", {object}]`. A disconnect is only logged.
- Plain `ws://`, token in the URL, fixed port: acceptable for the prototype, not for production.

> **How this was checked.** The handshake, ping/pong, `device_command`, `sensor_data`, `device_response` (with `req_id`) and the `log_chunk` / `log_done` upload were tested against a Socket.IO v4 server (`python-socketio` 5.18) using a script that re-implements the logic of `ws.c` over a raw WebSocket. Log reassembly worked and a stock server accepted every message. The `start_watering` pointer bug was found by reading the code and was **not** run. Nothing was tested on a real device. A reference server is in [§12.6](#126-backend-checklist-and-reference-stub).

### 8.7 Calibration endpoint

```bash
curl -i http://liveleaf.local/calibrate/soil
```

- Reads the **current raw soil value** and stores it in NVS (key `soil`). **Nothing reads that value any more** ([§7.2](#72-soil-raw-percent-and-calibration)), so the call has no visible effect.
- `200 OK` (`text/plain`), or `500 calibrate again` if the ADC read fails (always the case in a setup-mode boot).
- It is a **state-changing GET with no body and no auth**.
- `GET /calibrate/tank` was **removed**. It now returns the captive-portal `302`.
- The button in `setup.html` and `dashboard.html` (now labelled "Calibrate Dry Soil") still does not work: its `calibrate()` function uses an undefined variable `body`, so the browser throws before sending ([§16](#16-known-issues-and-technical-debt)).

### 8.8 CSV log endpoints

```bash
curl -s http://liveleaf.local/logs/metrics  -o log_metrics.csv
curl -s http://liveleaf.local/logs/watering -o log_watering.csv
```

- `200 text/csv`, streamed in 256-byte chunks from `/data/log_*.csv`, with `Access-Control-Allow-Origin: *`. Column formats and caveats are in [§7.4](#74-csv-logging-to-flash).
- `500 Failed to open HTML file` (a copy-pasted message) when the file does not exist yet, for example before the first row or in a setup-mode boot.
- No filtering by time, and no way to clear or rotate the files.

### 8.9 Watering over HTTP

```bash
curl -i -X POST http://liveleaf.local/action/watering \
  -H 'Content-Type: application/json' \
  -d '{"duration": 5}'
```

`POST /action/watering` is wired to `start_watering_handle` now (it was mis-wired to the page handler). It reads `duration` in **seconds** (a number), multiplies it by 1000 (so fractional seconds are truncated) and starts a `Start Watering` task, then answers `200 OK`.

> ⚠️ **No safety limits.** There is no maximum duration, no tank check and no mutex.
>
> ⚠️ **A bad request still waters.** When `duration` is missing or not a number, the handler sends `400 Missing duration`, but then continues past its `cleanup:` label, starts a **3 s** run (the default) and sends a second `200 OK`.

Other errors: `500` for a failed allocation, a failed receive or invalid JSON.

### 8.10 Plant settings

```bash
curl -i -X POST http://liveleaf.local/action/plant/info/pull \
  -H 'Content-Type: application/json' \
  -d '{"h_soil":1500,"l_soil":3000,"h_temp":32,"l_temp":15,"h_humi":80,"l_humi":30,"interval":6}'
```

| Field | Stored as (NVS key) | Meaning |
|---|---|---|
| `h_soil` | `h_soil` | Raw ADC value **below** which the soil counts as too wet |
| `l_soil` | `l_soil` | Raw ADC value **above** which the soil counts as dry. Must be greater than `h_soil` |
| `h_temp`, `l_temp` | same name | High / low temperature limit, °C |
| `h_humi`, `l_humi` | same name | High / low humidity limit, %RH |
| `interval` | `interval` | Hours between CSV rows and alert checks. Read **once at boot**: reboot to apply |

- All fields are optional numbers, stored as int32 (decimals are truncated). The response is `200 OK` (`text/plain`).
- These values are **used** now by `alert_action()` ([§7.5](#75-alerts-and-automatic-irrigation)). **Save all six thresholds before using the pump**, because unset ones are uninitialised memory.
- It has the same **error-path fall-through** as the setup routes ([§8.4](#84-post-setupwifi)), and it never calls `commit_nvs()`.
- `WebServer.md` shows percentage-style soil values (80 / 30) and `interval: 300`. Both are wrong for this firmware: soil is raw counts, and `interval` is in hours.

### 8.11 `GET /action/alerts`

```bash
curl -s http://liveleaf.local/action/alerts
```

```json
{"l_temp":true,"h_temp":false,"l_humidity":true,"h_humidity":false,"l_soil":true,"h_soil":false,"tank":false}
```

Seven booleans, one per alert bit ([§7.5](#75-alerts-and-automatic-irrigation)). `tank: true` means the soil is dry **and** the tank is empty. Headers: `application/json`, `Access-Control-Allow-Origin: *`, `Cache-Control: no-store`.

> ⚠️ **This is not a read-only call.** The handler runs `alert_action()`, which can sound the alarm (blocking the HTTP task for about 3 s) or start a 5 s pump run. The dashboard calls it once on every page load. Do not poll it.

### 8.12 Endpoints not available yet (return the `302`)

| Endpoint | Status |
|---|---|
| Device info / reboot / reset / config | 🚧 (see [§17](#17-proposed-roadmap-and-api-additions)) |
| A read-only alerts endpoint (without side effects) | 🚧 |
| Clear or rotate the CSV logs | 🚧 |
| `GET /calibrate/tank` | Removed |

---

## 9. Firmware controllers and drivers reference

"Controller" here means two layers: **web controllers** (HTTP handlers) and **device drivers** (sensors and actuators). All functions below are in `main/`.

### 9.1 Web layer (`webserver/`, `wifi/ap.c`)

| Function | File | Description |
|---|---|---|
| `webserver_register()` | `app.c` | Starts the HTTP server (`max_uri_handlers = 16`, `uri_match_fn = httpd_uri_match_wildcard`), registers the **404 handler** `captive_redirect_handler`, the 10 URI handlers from `routes.h`, and a wildcard `OPTIONS` handler (`cors_options_handler`) |
| `recv_req_data(req, buf)` | `app.c` | Reads the full request body into `buf` and null-terminates it. `buf` must be at least `content_len + 1` bytes. Rejects empty bodies and bodies over `MAX_PAYLOAD_SIZE` (2048) with `400 Invalid size` |
| `send_req_data(file, req)` | `app.c` | Streams a `FILE*` to the client in 256-byte chunks and **closes the file**. The caller must finish the response with `httpd_resp_send_chunk(req, NULL, 0)` |
| `cors_options_handler` (static) | `app.c` | `OPTIONS /*`: answers `204` with the CORS headers |
| `captive_redirect_handler(req, err)` | `ap.c` | The 404 handler: drains the body, answers `302` to `http://192.168.1.1/` (any mode) |
| `starting_page_handle` | `controller.c` | `GET /`. Chooses `dashboard.html` or `setup.html` by Wi-Fi mode |
| `setup_wifi_handle` | `controller.c` | `POST /setup/wifi`. Parses JSON with cJSON and stores values in NVS |
| `setup_cloud_credentials` | `controller.c` | `POST /setup/token`. Stores `token` and `url` in NVS as `token` and `ip`. A copy of `setup_wifi_handle`, including its error-path quirk |
| `read_endpoint_handle` | `controller.c` | `GET /data`. Calls `get_metrics()` and returns `temp`, `humi`, raw `lamp`, raw `soil` and `tank` (0/1) |
| `set_soil_calibration_handle` | `controller.c` | `GET /calibrate/soil`. Reads the ADC once, stores the raw value in NVS (`soil`) and commits. Nothing reads it. (`set_tank_calibration_handle` is commented out) |
| `send_metrics_logs_handle`, `send_watering_logs_handle` | `controller.c` | `GET /logs/metrics` and `/logs/watering`. Stream the CSV file as `text/csv` |
| `start_watering_handle` | `controller.c` | `POST /action/watering`. Parses `{"duration": seconds}` and starts a `Start Watering` task. A missing `duration` still starts a 3 s run |
| `plant_set_info_handle` | `controller.c` | `POST /action/plant/info/pull`. Stores the optional plant settings in NVS (no commit) |
| `report_alerts_handle` | `controller.c` | `GET /action/alerts`. Calls `alert_action()` and returns its alert bits as JSON. **Has side effects** |

The route table lives in `routes.h` as `static const httpd_uri_t` objects. It has no include guard, so **include it only from `app.c`**. `options_handler` is declared in `controler.h` but never defined.

### 9.2 Sensors (`sensors/`)

| API | Behavior |
|---|---|
| `adc_manager_init()` | Creates the single ADC1 one-shot unit and configures channels 6 (LDR), 7 (unused now) and 4 (soil) at 12 dB attenuation. **Must be called once before any ADC read.** Exposes `adc1_handle` |
| `ldr_read(int *out)` | Raw ADC1 CH6 (GPIO34) |
| `soilsensor_read(int *out)` | Raw ADC1 CH4 (GPIO32) |
| `dht11_read(float *temp, float *humi)` | Reads the AM2301 (`DHT_TYPE_AM2301`) on GPIO4 via `esp-idf-lib/dht`. The function and file names still say DHT11 |
| `waterlevel_init()` | Configures GPIO16 as an input with the internal pull-up. Called from `start_app()` |
| `waterlevel_read()` | Returns `bool`: `true` = full (pin LOW), `false` = empty. It has **no error return** |
| `*_start_thread()` | No-ops (periodic logging disabled) |

`ldr_read` and `soilsensor_read` return `ESP_OK` on success, otherwise an error: `ESP_ERR_INVALID_ARG` for a NULL pointer or an uninitialised ADC handle, or the underlying driver error.

> `ldr_init()` and `soilsensor_init()` are **declared in the headers but not defined**. Do not call them (link error). `soil_sensor.h` also declares `i2c_master_init()` and `chirp_loop()` for a future I2C soil sensor; they have no implementation either.

### 9.3 Local outputs and inputs (`devices/`)

| API | Behavior |
|---|---|
| `lcd_drv_init()` | **Stub.** Returns `NULL`. `hd44780_t` is a `typedef int` and the HD44780 code is commented out |
| `lcd_print_log(lcd, msg)` | **Stub.** Logs `msg` with tag `NO-LCD` (no delay) |
| `lcd_print_value(lcd, label, value, unit, ok)` | **Stub.** Logs `"<LABEL> <value><unit> K"` (or `!`), at most 12 characters. A negative value logs `<LABEL> ERROR` |
| `lcd_print_wifi(lcd)`, `lcd_print_ip(lcd, ifkey)` | **Stubs** that do nothing |
| `init_buzzer()` / `play_startup()` | Configure GPIO13 / play 2 beeps (500 ms on, 500 ms off). **Blocking** |
| `play_alarm()` | 1 s on, 1 s off, 1 s on. **Blocking** (about 3 s) |
| `play_reset()` | One 2 s beep. **Blocking** |
| `led_config()` | Configures GPIO 2, 14, 27 as outputs |
| `led_red_toggle()` | Flips the red LED (14) |
| `led_yellow_on()` / `led_yellow_off()` | Set the yellow LED (27) |
| `relay_init()` | Configures GPIO26 as a **push-pull** output, presets it to OFF (`0`), and prints `init relay` |
| `start_watering(void *pvParameters)` | **A FreeRTOS task body.** `pvParameters` is the duration **in milliseconds cast to `void *`** (`NULL` means 3000 ms). It toggles the red LED, sets GPIO26 ON (`1`), prints `RELAY ON!`, waits, sets it OFF (`0`), prints `RELAY OFF!`, toggles the LED, calls `write_watering_log()` and deletes the task |
| `write_watering_log(int ms)` | Appends `time,seconds,litres` to `/data/log_watering.csv` (litres = `0.6 * seconds`, an assumed flow rate) |
| `button_init()` | Configures GPIO17 as an input with the internal pull-up and starts `button_task` |
| `button_task` | Every 1 s: if the pin is LOW, `play_reset()`, set NVS `wifi_setup = 0`, commit, `esp_restart()` |

Start a run with `xTaskCreate(start_watering, "Start Watering", 2048, (void *)(int)duration_ms, 3, NULL)`: pass the **value**, not an address (the Socket.IO command passes `&duration`, which is the bug in [§16](#16-known-issues-and-technical-debt)). `relay_init()` and `button_init()` are called from `start_app()`, so the pump and the button only work after a STA boot. See the polarity warning in [§3](#3-hardware-and-pin-map).

### 9.4 Storage (`fs/`)

| API | Behavior |
|---|---|
| `storage_setup()` | Mounts partition `data_r` **read-only** at `/static` (never formats), then partition `data_rw` **read-write with wear levelling** at `/data` (**formats it if the mount fails**). Max 4 open files per mount |
| `nvs_init()` | `nvs_flash_init()`, erasing and retrying if the partition is full or has a new version |
| `open_nvs_handle()` | Opens namespace `"nvs"` read-write. Returns `0` on failure |
| `store_nvs_int / read_nvs_int` | int32 set / get by key. **`read_nvs_int` leaves the target untouched when the key is missing**, so initialise it first |
| `store_nvs_str / read_nvs_str / read_nvs_str_size` | String set / get. Query the size first, then read |
| `commit_nvs(handle)` / `close_nvs(handle)` | **Always commit after writes**, then close |

### 9.5 Wi-Fi (`wifi/`)

| API | Behavior |
|---|---|
| `wifi_setup()` | One-time init of netif, the default event loop and a logging handler |
| `wifi_ap_setup()` | Creates the SoftAP (`LiveLeaf Setup`, WPA2-PSK, PMF capable but not required, channel 1, max 2 clients). Sets `192.168.1.1/24` with `dhcp_setup_captive()` (DNS offer and DHCP option 114), starts Wi-Fi, creates the `dns_server` task and calls `start_mdns()` |
| `dhcp_setup(netif)` | In `driver.c`. **No longer used** by `ap.c` |
| `start_mdns()` | In `sta.c`. `mdns_init()`, hostname `liveleaf`, instance name `LiveLeaf Demo Device`, service `_http._tcp` on port 80. Uses `ESP_ERROR_CHECK`. Called from `wifi_ap_setup()` **and** from `start_app()` |
| `print_time()` | In `ntp.c`. Starts SNTP with `pool.ntp.org`, waits up to 15 x 2 s, then sets the time zone `EET-2EEST,M4.5.5/0,M10.5.4/24` (Cairo) and logs the local time. Called from `start_app()` |
| `wifi_sta_connect(&nvs_handle)` | Reads `ssid`/`pwd` from NVS, connects, **blocks** until connected or failed. Returns `ESP_OK` even on failure. Its event handler also calls `app_websocket_start()` on `STA_CONNECTED` and `wifi_ap_setup()` after the 5th failed retry |

### 9.6 App layer (`app/`)

| API | Behavior |
|---|---|
| `start_app()` | `start_mdns()`, `print_time()`, `relay_init()`, `init_buzzer()`, startup beeps, `led_config()`, `adc_manager_init()`, `button_init()`, `waterlevel_init()`, then creates the logging task. **Called only in a STA boot** |
| `start_setup_server()` | `wifi_setup()` + `wifi_ap_setup()` (the name is misleading: it starts the **SoftAP**; the HTTP server is started separately by `webserver_register()`) |
| `get_metrics()` | Reads all sensors into `Metrics_t`, using `-1` for any failed read. It no longer reads NVS. Used by `/data`, `push_sensor_data()`, the logging task and `alert_action()` |
| `statues_updater` (task) | Waits 5 s, logs the metrics once, waits 5 s, reads `interval` from NVS once, then loops: `write_metrics_logs()`, `alert_action()`, sleep `interval` hours |
| `write_metrics_logs()` | Appends the CSV row (writes the header if the file is new). Not declared in the header |
| `alert_action()` | Reads the thresholds from NVS, builds the alert byte, raises the alarm or starts a 5 s pump task ([§7.5](#75-alerts-and-automatic-irrigation)). Returns the alert byte. **Side effects**; also called by `report_alerts_handle` |
| `get_current_time(buf)` | Formats the local time as `%Y-%m-%d %H:%M:%S` into `buf` (at least 20 bytes) |
| `Metrics_t` | `{ bool tank; int soil; float soil_percent; int ldr; float temp; float humidity; }` |

`Metrics_t` is shared by the logging task, `/data`, `ws.c` and `alert_action()`. Reuse it for any new consumer.

### 9.7 Server link (`webserver/ws.c`)

| API | Behavior |
|---|---|
| `app_websocket_start()` | Reads `ip` and `token` from NVS, builds `ws://<ip>:5000/socket.io/?EIO=4&transport=websocket&token=<token>` (512-byte buffer), creates the `esp_websocket_client`, registers the event handler and starts it. Returns silently if `ip` is missing. Called from the Wi-Fi event handler on `STA_CONNECTED` |
| `push_sensor_data()` | If the client is connected, calls `get_metrics()` and sends `42["sensor_data", {...}]` (256-byte buffer). Called by the `push_sensor_val` command |
| `push_file_logs_raw(path)` | Reads the file in 1024-byte pieces and sends each as `42["log_chunk", {"filename","chunk"}]`, 20 ms apart, then `42["log_done", {...}]`. Returns `ESP_ERR_INVALID_STATE` when not connected and `ESP_ERR_NOT_FOUND` for a missing file, but **`ESP_OK` even if a send failed** |
| `send_device_response(req_id, status, data)` (static) | Builds `42["device_response", {...}]` in a 512-byte buffer and sends it. Frees `data`. It is also declared `static` in `ws.h`, which produces warnings in other files |
| `handle_plant_set_info_ws(root)` | Stores the optional plant settings in NVS (no commit). It no longer frees `root` |
| `websocket_event_handler` (static) | Engine.IO/Socket.IO state machine: replies `40` to the open packet `0...`, replies `3` to a ping `2`, and parses `42[...]` events. Handles `device_command` actions as listed in [§8.6](#86-socketio-server-link-websocket) |
| `ws_client` | Global (non-static) client handle |

The event handler runs in the WebSocket library's context. Sensor reads and log streaming block that context, so keep command handlers short. Start slow work in its own task, as `start_watering` does.

---

## 10. Extending the firmware

### 10.1 Add a new HTTP endpoint

1. Declare the handler in `webserver/controler.h`.
2. Implement it in `webserver/controller.c`. Set headers **before** `httpd_resp_send()`, and use `cJSON_PrintUnformatted` + `cJSON_free` + `cJSON_Delete` for JSON bodies.
3. Add an `httpd_uri_t` in `webserver/routes.h`.
4. Register it in `webserver_register()` in `webserver/app.c`.

`start_webserver()` sets `config.max_uri_handlers = 16` and enables **wildcard URI matching** (`httpd_uri_match_wildcard`). 11 slots are used, so 5 are free.

A wildcard `OPTIONS` handler already answers browser preflight requests. Add `httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*")` at the start of your own handler so that browser clients can read the response. Any path that matches no handler is redirected to `http://192.168.1.1/` by the 404 handler.

### 10.2 Make pump control safe 💡

The HTTP route is wired now, but pump control still needs these fixes before it can be trusted:

1. **Fix the Socket.IO pointer bug** in `ws.c`: pass the duration value, `(void *)(duration)`, not `(void *)(int)&duration`. As written the pump runs for about 12 days.
2. **Fix the HTTP `400` fall-through** in `start_watering_handle`: return right after `httpd_resp_send_err(... "Missing duration")`, so a bad request does not start a run.
3. **Add limits in one place**: a maximum duration (for example 10 s), a tank check, a cooldown, and a mutex or queue so that only one pump task runs at a time. Share it between the HTTP route, the Socket.IO command and `alert_action()`.
4. **Raise the task stack** (`Start Watering` writes a file with a 2 KB stack).
5. **Split `alert_action()`** into a pure evaluation (used by `GET /action/alerts`) and an action step (used only by the logging task), so that reading the alerts cannot start the pump.

### 10.3 Add a new analog sensor

1. Pick an **ADC1** GPIO (ADC2 conflicts with Wi-Fi).
2. Add `adc_oneshot_config_channel(...)` in `adc_manager_init()`.
3. Create `sensors/<name>.c/.h` with a `<name>_read(int *out)` modeled on `soil_sensor.c`.
4. Add the `.c` file to `main/CMakeLists.txt` (`SRCS`).
5. Add a field to `Metrics_t` and `get_metrics()`, then expose it in `read_endpoint_handle`, in `push_sensor_data()` (`ws.c`) and, if it should be logged, in `write_metrics_logs()` (CSV header and row).
6. **Document the new JSON field here and tell the mobile/backend/AI teams**, because it is an API change.

For a **digital** input (like the tank switch) follow `sensors/water_level.c` instead: configure the GPIO as an input with the internal pull-up in an `*_init()` called from `start_app()`, and return a `bool`.

### 10.4 Change the web pages

Edit `main/storage/*.html` and rebuild and flash. `fatfs_create_rawflash_image(data_r "storage" FLASH_IN_PROJECT)` packs the folder into the `data_r` partition (128 KB total). The FATFS mount is read-only, so the pages **cannot be changed at runtime**. Note that `setup.html` and `dashboard.html` now carry copies of the same three forms and JavaScript, so change both. Runtime data such as the CSV logs lives on the separate read-write `/data` partition.

### 10.5 Add a new server command (Socket.IO)

1. In `websocket_event_handler` (`webserver/ws.c`), add another `else if (strcmp(action->valuestring, "<name>") == 0)` branch to the action chain. Read extra fields from `event_data_obj` and **check every field for NULL and its type** before using it. Set `exec_status` to `ESP_FAIL` when the command cannot run: it decides the `status` in the `device_response`.
2. Keep it short and non-blocking. Start slow work in its own task (as `start_watering` does, with the **value** as argument) and report back when it is done.
3. Return data in the response with `response_data` (see `push_sensor_val`): `send_device_response()` attaches it as `data` and frees it. Without a `req_id` you must free it yourself, which the existing code already does.
4. Do not send raw binary frames. Use text events such as `log_chunk` (`42["<event>", {...}]`), which a stock Socket.IO server accepts.
5. Document the action in [§8.6](#86-socketio-server-link-websocket) and tell the backend team. Note that `WebSocket.md` is not kept in sync automatically.

---

## 11. Integration guide: Mobile client

### 11.1 Onboarding flow to implement

1. Ask the user to power on a fresh device. Its Wi-Fi network `LiveLeaf Setup` becomes visible (the LCD is disabled, so there is no on-device indication). Once a phone joins, the OS captive-portal check is redirected to the setup page, so the system may open it by itself.
2. Join SoftAP `LiveLeaf Setup` / password `liveleaf` programmatically:
   - Android: `WifiNetworkSpecifier` via `ConnectivityManager.requestNetwork`.
   - iOS: `NEHotspotConfiguration`.
3. The AP has **no internet**. Bind your HTTP traffic to that network (Android: `bindProcessToNetwork` or use the network's socket factory), or the OS may route requests over cellular or drop the AP.
4. Collect the home Wi-Fi SSID and password. **Validate**: SSID 1-31 bytes, password 8-63 bytes, 2.4 GHz network, WPA/WPA2 or stronger.
5. `POST http://192.168.1.1/setup/wifi` (JSON). Proceed only if the first response is `200 OK`. See the error-path quirk in [§8.4](#84-post-setupwifi).
6. If the device must reach the backend, `POST http://192.168.1.1/setup/token` with `{"token": "...", "url": "<backend host or IP>"}` ([§8.5](#85-post-setuptoken)). `url` has no scheme or port (the port is fixed to 5000). Get the token from your backend.
7. Tell the user to **power-cycle the device** (the firmware does not reboot itself).
8. Rejoin the phone to the home Wi-Fi, then discover the device ([§11.2](#112-finding-the-device)).
9. **Save the plant settings before the pump is connected**: `POST` to `/action/plant/info/pull` with all six thresholds and the `interval` ([§8.10](#810-plant-settings)). Soil thresholds are **raw ADC counts** and `l_soil` must be greater than `h_soil`. Reboot to apply a new `interval`. This only works after the reboot into STA mode.

If the credentials were wrong, the device should fall back to the SoftAP after its retries (the `LiveLeaf Setup` network reappears; this fallback is not verified on hardware). Repeat from step 2.

### 11.2 Finding the device

After it joins Wi-Fi, the device advertises itself with **mDNS**:

| mDNS item | Value |
|---|---|
| Hostname | `liveleaf.local` |
| Instance name | `LiveLeaf Demo Device` |
| Service | `_http._tcp`, port 80 |

- Android: browse `_http._tcp` with `NsdManager`, or resolve `liveleaf.local`. iOS: browse with Bonjour (`NWBrowser`) and add `_http._tcp` to `NSBonjourServices`.
- **The name is hard-coded**, so it is not unique per device. With two devices on one network the mDNS stack may rename one of them, and you cannot tell them apart by name. Until a device ID exists ([§17](#17-proposed-roadmap-and-api-additions)), identify a device by the token you provisioned into it.
- If mDNS is blocked (some routers and guest networks), fall back to the IP from the router's client list (set a **DHCP reservation**, the IP is dynamic), the serial log (`got ip:`), or a scan of the local /24 for hosts that answer `GET /data`.
- The same name is advertised in setup mode too (not verified on hardware).
- The LCD no longer shows the IP, because it is disabled in the code.

### 11.3 Reading data

- Call `GET /data` every **3-5 s** while the screen is visible. Use a 5 s timeout and stop polling in the background.
- Treat `-1` as "sensor error", not as a value. Show a warning state for that tile.
- `lamp` and `soil` are **raw 0-4095** (higher soil = drier), and `tank` is `0` or `1` (`1` = full) ([§7](#7-sensor-data-pipeline)). Compute the soil percentage in the app, for example `100 - raw / 4095 * 100`, ideally from the raw readings you measured for your sensor in dry air and in water. Nothing is calibrated on the device any more.
- **Do not poll `GET /action/alerts`.** It evaluates the alerts and can start the pump ([§8.11](#811-get-actionalerts)). Ask for alerts at most once when a screen opens, or compute them in the app or backend from `/data` and the thresholds.
- Attach your own timestamp and device identifier before uploading anywhere.
- A device that does not respond is either off, out of range, on a new IP, or failed to join Wi-Fi. Show an "offline / check device" state.

### 11.4 Platform requirements

- The API is **cleartext HTTP**. Allow it for local addresses: Android `usesCleartextTraffic` / network-security config; iOS ATS `NSAllowsLocalNetworking`.
- iOS requires the **Local Network** permission prompt (`NSLocalNetworkUsageDescription`), and `NSBonjourServices` for mDNS.
- The SoftAP no longer requires PMF (802.11w), so older phones can join.
- The routes send `Access-Control-Allow-Origin: *` and the device answers `OPTIONS` preflights, so hybrid or web-view apps can call the POST routes from a browser origin.

### 11.5 Actions and limits

| Action | How | Status |
|---|---|---|
| Save thresholds and the logging interval | `POST /action/plant/info/pull` ([§8.10](#810-plant-settings)) | ✅ Used by the firmware now. Soil in raw counts, `interval` in hours (reboot to apply) |
| Download history | `GET /logs/metrics`, `GET /logs/watering` ([§8.8](#88-csv-log-endpoints)) | ✅ One row per `interval` hours, local-time CSV |
| Read alerts | `GET /action/alerts` ([§8.11](#811-get-actionalerts)) | ⚠️ Has side effects (alarm, pump). Do not poll |
| Start the pump on the LAN | `POST /action/watering` with `{"duration": seconds}` ([§8.9](#89-watering-over-http)) | ⚠️ Works, but no limits, and a `400` request still waters 3 s. Bound the duration in the app |
| Start the pump through the backend | Socket.IO `start_watering` | ⚠️ Do not use: pointer bug ([§8.6](#86-socketio-server-link-websocket)) |
| Reset the Wi-Fi setup | The hardware button on GPIO17 (no API) | ✅ |
| Calibrate soil | `GET /calibrate/soil` | 🟡 No effect (nothing reads it) |
| Device info, reboot, firmware update | Not available | 🚧 |
| Wi-Fi or server-link status after provisioning | The device reports neither (the LCD is disabled) | 🚧 |

Plan UI states and feature flags accordingly.

---

## 12. Integration guide: Backend

### 12.1 What the device can and cannot do

| Question | Answer |
|---|---|
| Does the device call a server? | **Yes (prototype).** After Wi-Fi associates it opens a Socket.IO v4 connection to `ws://<ip>:5000` using the `ip` and `token` saved by `POST /setup/token` |
| Can the backend call the device? | Over HTTP only from the **same network / VPN / tunnel**. Over the **Socket.IO connection** it can send `device_command` events from anywhere the device can reach it |
| Does the device have an ID? | Not in any message. The **token is the only identity**: map it to a device record. (The MAC is available in firmware via `esp_read_mac` but not exposed) |
| Does it send timestamps? | Not in `sensor_data`. It has SNTP time now, but only uses it for CSV rows (local Cairo time, no offset) |
| Does it buffer data while offline? | Partly: a CSV row every `interval` hours in flash (`GET /logs/*` or the `push_sensor_log` / `push_watering_log` commands). Nothing is queued for the server link |
| Does it acknowledge commands? | Yes, if the command has a string `req_id`: it answers `device_response` (`success` means *accepted*, not *finished*) |
| Does it authenticate? | To the server, weakly: it sends the token in the connection URL over plain `ws://`. Its own HTTP API has no auth |

### 12.2 Integration options

| Option | How | Pros | Cons |
|---|---|---|---|
| **A. Mobile app as gateway** (works today) | App polls `GET /data` on the LAN and uploads to your API | No firmware change | Data only flows while the phone is nearby; no history when the app is closed |
| **B. Device Socket.IO link** ✅ (target for the prototype) | Device connects to the server with the provisioned token and IP. The server sends `push_sensor_val`, the device answers with `sensor_data` | Remote, works anywhere the device has internet, no phone needed | Telemetry only on request; `start_watering` has a pointer bug and no limits; no timestamps or device ID; plain `ws://` |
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
  "soil_raw": 3000,
  "tank_full": true,
  "errors": []
}
```

Ingestion rules:

- Map `-1` to `null` and add the field name to `errors` (for example `["temp","humi"]`).
- Store **raw** values as received, and compute percentages at read time from per-device calibration data. Then you can fix conversions retroactively.
- Reject out-of-range data: `0 <= raw <= 4095`.
- Use server-side or gateway time for `ts` (the device has none), and store an ingestion time separately.
- Map the `sensor_data` event 1:1 onto this contract: `device_id` from the token, `ts` from the receive time. `sensor_data`, `device_response.data` and `GET /data` now carry the same fields: raw `lamp` and `soil`, and `tank` as `0` / `1`. Compute percentages in one place.
- To fill gaps or backfill, pull the device's own CSV (`GET /logs/metrics` or `push_sensor_log`, one row per `interval` hours). Its timestamps are **local Cairo time**: convert them to UTC, and discard `1970` rows ([§7.4](#74-csv-logging-to-flash)).
- Expect duplicate or irregular samples, because sampling is driven by whoever sends `push_sensor_val` or polls `/data`.

### 12.4 Data you will want to model

`devices` (id, owner, name, plant profile, calibration), `readings` (device_id, ts, the five signals, errors), `irrigation_events` (device_id, ts, duration, trigger: manual/auto/AI, result), `alerts` (tank low, soil dry, sensor failure, device offline). Note that the device also **waters by itself every `interval` hours, and whenever anyone calls `GET /action/alerts`** ([§7.5](#75-alerts-and-automatic-irrigation)) and tells the server nothing: ingest `log_watering.csv` to learn about those runs.

### 12.5 Security expectations

The device-side HTTP API is unauthenticated, plain HTTP, and the Wi-Fi password is stored unencrypted. That is acceptable for the prototype, but do not assume device-level trust: authenticate users at the backend, and validate and range-check everything the device sends. The device connects over plain `ws://` with the token in the query string, so treat tokens as low-security: rotate them and keep them out of access logs.

### 12.6 Backend checklist and reference stub

Your server must:

1. Speak **Socket.IO v4** (`EIO=4`) with the **WebSocket transport** enabled, listen on **port 5000**, and be reachable at the IP stored in the device (open inbound TCP 5000).
2. Read `token` from the connect query string and map it to a device. To reject a device, refuse the connection (the device will not notice, see [§8.6](#86-socketio-server-link-websocket)).
3. Handle `sensor_data`: stamp it with server time, store the raw values and map `-1` to `null`.
4. **Emit `device_command` with `{"action":"push_sensor_val"}` on a schedule** (5 s or slower). The device does not push by itself. Add a unique string `req_id` and wait for the `device_response` with the same id.
5. Reassemble `log_chunk` events by `filename` until `log_done` (for `push_sensor_log` and `push_watering_log`).
6. **Do not send `start_watering` until the firmware bug is fixed** ([§16](#16-known-issues-and-technical-debt)): the pump would run for roughly 12 days. For watering use `POST /action/watering` on the LAN. Whatever you use, **validate and cap `duration`** (for example 1 to 10 s): the device enforces nothing.
7. Do not poll `GET /action/alerts`, and compute alerts yourself from the telemetry and the thresholds.

A minimal reference server (`pip install python-socketio aiohttp`, then `python server.py`). It authenticates the token, polls every device every 5 s with a correlated command, and reassembles log uploads:

```python
"""Reference LiveLeaf backend stub: Socket.IO v4 server on port 5000."""
import asyncio, uuid
from urllib.parse import parse_qs
import socketio
from aiohttp import web

sio = socketio.AsyncServer(async_mode="aiohttp", cors_allowed_origins="*")
app = web.Application()
sio.attach(app)

TOKENS = {"demo-token": "device-1"}      # token -> device id (replace with your DB)
pending = {}                              # req_id -> Future
log_parts = {}                            # (sid, filename) -> [chunks]

@sio.event
async def connect(sid, environ, auth=None):
    token = parse_qs(environ.get("QUERY_STRING", "")).get("token", [""])[0]
    device_id = TOKENS.get(token)
    if device_id is None:
        return False                      # refuse (the device will not notice)
    await sio.save_session(sid, {"device_id": device_id})
    print("device connected:", device_id)

@sio.event
async def disconnect(sid, *args):
    print("device disconnected:", sid)

@sio.on("sensor_data")
async def sensor_data(sid, data):
    session = await sio.get_session(sid)
    print("telemetry from", session["device_id"], data)    # -1 means a failed read

@sio.on("device_response")
async def device_response(sid, data):
    fut = pending.pop(data.get("req_id"), None)
    if fut and not fut.done():
        fut.set_result(data)

@sio.on("log_chunk")
async def log_chunk(sid, data):
    log_parts.setdefault((sid, data["filename"]), []).append(data["chunk"])

@sio.on("log_done")
async def log_done(sid, data):
    csv_text = "".join(log_parts.pop((sid, data["filename"]), []))
    print("received", data["filename"], len(csv_text), "bytes")

async def command(sid, action, timeout=10, **fields):
    """Send a device_command and wait for the matching device_response."""
    req_id = uuid.uuid4().hex[:8]
    fut = asyncio.get_running_loop().create_future()
    pending[req_id] = fut
    await sio.emit("device_command", {"req_id": req_id, "action": action, **fields}, to=sid)
    try:
        return await asyncio.wait_for(fut, timeout)
    finally:
        pending.pop(req_id, None)

async def poll_loop():
    while True:                           # pull model: ask every device every 5 s
        await asyncio.sleep(5)
        for sid in list(sio.manager.rooms.get("/", {}).get(None, {})):
            try:
                print("response:", await command(sid, "push_sensor_val"))
            except asyncio.TimeoutError:
                print("no response from", sid)

async def on_start(app):
    app["poll"] = asyncio.create_task(poll_loop())

app.on_startup.append(on_start)
web.run_app(app, port=5000, print=None)
```

To request a log file, call `await command(sid, "push_sensor_log", timeout=60)` from your own code; the pieces arrive as `log_chunk` events and `log_done` signals the end.

> Tested with `python-socketio` 5.18, `python-engineio` 4.15 and `aiohttp` 3.14 against a raw-WebSocket script that follows the logic of the latest `ws.c`. A valid token received `sensor_data` and a correlated `device_response` every 5 s, and a `push_sensor_log` upload was reassembled correctly. A wrong token was refused with a `44` packet. It was **not** tested against a real device.

---

## 13. Integration guide: AI engineering

### 13.1 What the device gives you

A **snapshot** of 5 signals per request (HTTP `GET /data`, or the Socket.IO `sensor_data` event after a `push_sensor_val` command). The device also keeps **CSV logs** (one row every `interval` hours, default 1) of readings and a CSV of every pump run in flash ([§7.4](#74-csv-logging-to-flash)). They carry local timestamps and use uncalibrated formulas, and they are the only on-device history. For anything finer than hourly, whoever requests the readings (backend scheduler, mobile or gateway) must create and store the time series.

| Signal | Quality notes for modeling |
|---|---|
| `temp`, `humi` | AM2301 (a DHT21-class sensor): better than the DHT11 it replaced, still only about one reading per 2 s. Fails in pairs. Good for trends |
| `soil` | Raw 0-4095 over HTTP and Socket.IO (higher = drier), percent in the CSV (`100 - raw / 4095 * 100`). **No calibration is applied.** Per-sensor; drift and corrosion (if resistive) are likely over weeks |
| `lamp` | Raw light divider value; useful as a day/night and shading proxy, not lux (the dashboard's PPFD is a rough estimate) |
| `tank` | A **boolean** (full / empty) from a switch: no level, only a threshold event. Good as a safety interlock and a refill signal, **not** for predicting depletion time |
| all | 12-bit ADC, no `esp_adc_cali`, noisy. Apply median or EMA smoothing |

### 13.2 Collecting training data today

If the device is connected to your backend, collect through the server link: have a scheduler emit `push_sensor_val` and store every `sensor_data` ([§12.6](#126-backend-checklist-and-reference-stub)). To backfill history, download the device CSVs (`GET /logs/metrics`, `GET /logs/watering`) or request them over the server link (`push_sensor_log`, `push_watering_log`). The logger below is for a device on your own LAN (over HTTP, `soil` is raw and `tank` is 0 or 1):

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
- Watering events **are** recorded now (`log_watering.csv`: time, seconds, *estimated* litres), but not what triggered them (the automatic rule, `GET /action/alerts` or a command). Trigger labels must come from the backend.
- CSV hygiene: convert local Cairo time to UTC, drop `1970` rows, and treat `-1.000000` as a read error. Files written by older firmware may mix columns (the last column used to be `tank(%)`), and may hold `100.02` / `-0.02` where a read failed.
- `tank` is `full` / `empty` in the CSV and `1` / `0` over the API. It carries no level information.
- Soil is uncalibrated. Normalise per device from measured dry and wet raw values.

### 13.3 Suggested use cases

1. **Irrigation recommendation:** when and how long to water, from soil trend, temperature, humidity and light.
2. **Soil-moisture forecasting:** time until the soil crosses the dry threshold, which also lets you notify users ahead of time.
3. **Sensor fault and anomaly detection:** stuck values (`4095` constant = disconnected or floating pin), drift, impossible jumps, repeated `-1`.
4. **Tank depletion forecast:** time to refill, based on the tank level and the number of irrigation events.

### 13.4 How AI should (and should not) control the pump 💡

What exists on the device today:

- **An on-device baseline rule** ([§7.5](#75-alerts-and-automatic-irrigation)): every `interval` hours, if the raw soil reading is above `l_soil` and the tank is full, water for 5 s; if the tank is empty, sound an alarm. The thresholds come from the plant settings, and they are uninitialised until you save them. Any AI recommendation should be measured against this rule.
- **Two ways to start the pump**: `POST /action/watering` on the LAN, and the Socket.IO `start_watering` command (which has a pointer bug, so do not use it yet). Neither has limits or a tank check.
- **A side effect to avoid**: `GET /action/alerts` runs the same rule and can start a 5 s run on every call.
- **A record of every run** in `log_watering.csv` (duration and estimated litres).

Follow this split:

- **Cloud AI recommends** (for example "water 4 s now"), and the backend validates the request and sends the command.
- **The backend enforces the safety limits for now**, because the device does not: cap the duration, set a minimum interval between runs and a daily cap, and refuse to water when the tank is empty. Firmware should later enforce the same limits locally, so that a model bug or a lost connection can never flood the plant or run the pump dry.
- **Write the thresholds yourself.** A model can tune `l_soil`, `h_soil` and `interval` through the plant settings, which is the safest way to steer the on-device rule.
- Keep the loop **observable**: log every command and match it against the device's own watering log.

---

## 14. Build, flash and debug

### 14.1 Prerequisites

- **ESP-IDF 6.1** (the version pinned in `dependencies.lock`).
- A USB cable and an ESP32 board with **4 MB** flash. The repo's editor config uses `/dev/ttyUSB0`.
- Internet access on first build: the IDF Component Manager downloads `cjson`, `dht`, `esp_websocket_client`, `mdns` and the other components listed in `idf_component.yml`.

### 14.2 Configure (required: `sdkconfig` is git-ignored)

```bash
. $IDF_PATH/export.sh              # load the ESP-IDF environment
idf.py set-target esp32
idf.py menuconfig
```

In `menuconfig` set:

- **Partition Table -> Partition Table -> Custom partition table CSV**, filename `partitions.csv`
- **Serial flasher config -> Flash size -> 4 MB**

Without the custom table, the `data_r` and `data_rw` partitions do not exist and the device **aborts at boot** (`mounting in r mode failed`). On the first boot the `/data` partition is formatted automatically.

### 14.3 Build, flash, monitor

```bash
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor     # exit the monitor with Ctrl+]
```

`FLASH_IN_PROJECT` means a normal `flash` also writes the FATFS image with the HTML pages.

### 14.4 Dev container (optional)

`.devcontainer/` builds from `espressif/idf` (tag `latest` by default) with the Espressif VS Code extensions and `--privileged` for USB access. Pin the Docker tag to the IDF version you target (`DOCKER_TAG` build arg) for reproducible builds.

### 14.5 Reset / re-provisioning

**Reset button (fastest).** While the device runs after a STA boot, press the button on GPIO17 (wired to GND). You hear a 2 s beep, `wifi_setup` is cleared and the device reboots into setup mode (`LiveLeaf Setup`). The Wi-Fi credentials, token, plant settings and CSV logs are **kept**. There is no long-press or debounce, so any LOW seen by the 1 s poll resets the device.

**Clear NVS** (credentials, token, plant settings) with the partition tool or a full erase:

```bash
# Erase only the NVS partition (keeps firmware and HTML)
python $IDF_PATH/components/partition_table/parttool.py -p /dev/ttyUSB0 \
    erase_partition --partition-name nvs

# or wipe everything, then re-flash
idf.py -p /dev/ttyUSB0 erase-flash
idf.py -p /dev/ttyUSB0 flash
```

After an NVS erase the device boots in setup mode (the `LiveLeaf Setup` network is visible). This also removes the saved backend `token` and `ip` and the plant settings, so provision again and **save all six thresholds before connecting the pump** (unset thresholds are uninitialised memory).

**Clear the CSV logs** by erasing the `data_rw` partition the same way (`--partition-name data_rw`); it should be formatted again on the next boot. Do this after upgrading from older firmware: the CSV header changed (`tank(%)` became `tank(full/empty)`), and an existing file keeps its old header.

For a wrong Wi-Fi password you may not need any of this: the device should fall back to the SoftAP by itself after 5 failed retries (not verified on hardware).

### 14.6 Serial log tags

`MAIN APP`, `FATFS`, `NVS Storage`, `wifi`, `wifi_ap`, `captive`, `WIFI STA`, `Server App`, `Web_Controller`, `LIVELEAF_WS`, `NO-LCD` (the stubbed LCD output), `WATER_PUMP`, `NTP`, `ADC_MANAGER`, `DHT11`, `LDR`, `SOIL_SENSOR`, `WATER_LEVEL`. Filter with `idf.py monitor` or `esp_log_level_set`.

### 14.7 Testing the server link end to end

1. Run the reference stub ([§12.6](#126-backend-checklist-and-reference-stub)) on a PC on the same LAN and allow inbound TCP 5000.
2. Provision the backend (use the PC's LAN IP, no port):

   ```bash
   curl -X POST http://<device-ip>/setup/token \
     -H 'Content-Type: application/json' \
     -d '{"token":"demo-token","url":"<pc-ip>"}'
   ```

3. Reboot the device and watch `idf.py monitor`. With tag `LIVELEAF_WS` you should see, in order: `WebSocket Connected`, `Engine.IO Handshake received...`, then every 5 s `Received Event: [...]`, `Pushed telemetry: 42[...]` and `Sent device_response: 42[...]`. Ping lines (`Engine.IO Ping received...`) appear every 25 s.
4. If nothing connects, check [§15.2](#152-symptoms).
5. To test the pump (**disconnect the pump or point it at a bucket, and check the relay polarity first**, [§3](#3-hardware-and-pin-map)), send `POST /action/watering` with `{"duration":2}` to the device. Do **not** use the Socket.IO `start_watering` command until the pointer bug is fixed. You should see `RELAY ON!` and `RELAY OFF!` (plain prints), `Log saved!` (tag `WATER_PUMP`), and a new row in `log_watering.csv`.
6. To test the log upload, call `await command(sid, "push_sensor_log", timeout=60)` from the stub. The server prints `received /data/log_metrics.csv N bytes`.

---

## 15. Troubleshooting and LCD reference

### 15.1 LCD reference (currently disabled)

The LCD is **disabled in the code**, so no icon, IP or metric appears on the display. The same information is printed to the serial log with tag `NO-LCD`, for example:

```
TEMP 24.0C K
HUMI 55.0% K
SOIL 53.5% !
```

`K` means the reading passes its placeholder threshold, `!` means out of threshold or a read error (`TEMP ERROR` when the read failed). The thresholds are in [§7.3](#73-where-each-value-is-used).

For reference, this is what the display showed before it was stubbed out (useful if you re-enable it, [§3](#3-hardware-and-pin-map)):

```
Row 0:  [icon 3 chars][metric text, cols 3-14][flag, col 15]
Row 1:  IP address  OR  log / status message
```

| Icon | Meaning |
|---|---|
| `<->` | STA mode, connected, has IP (IP on row 1) |
| `<?>` | STA mode but no IP yet or failed (row 1: `Conn Fail/Wait..`). Also shown in the boot splash |
| `<O>` | SoftAP active: **setup mode** (row 1: `192.168.1.1`) |
| `<!>` | Wi-Fi off, or AP without an IP (row 1: `AP Error..`) |

### 15.2 Symptoms

| Symptom | Likely cause | Fix |
|---|---|---|
| Reboot loop, log says `mounting in r mode failed` | `data_r` partition missing or not flashed (custom partition table not selected) | Set the custom partition table in menuconfig, rebuild, flash |
| LCD stays blank | Expected: the LCD is disabled in the code | Use the serial log, or re-enable the LCD ([§3](#3-hardware-and-pin-map)) |
| No `LiveLeaf Setup` network | Device already provisioned (`wifi_setup=1`) | Factory reset ([§14.5](#145-reset--re-provisioning)) |
| Joined the AP but no page | The phone blocked the captive-portal sheet, or prefers mobile data | Open `http://192.168.1.1/` manually, disable mobile data |
| Phone cannot join the AP | Wrong password, or two clients are already connected (max 2) | Check the password `liveleaf`; disconnect other devices |
| Cannot reach the device after provisioning | Wrong credentials, 5 GHz-only or open network, weak signal | Wait for the SoftAP fallback (the `LiveLeaf Setup` network reappears), re-submit credentials and reboot. If it never falls back, factory reset ([§14.5](#145-reset--re-provisioning)) |
| Cannot find the device on the LAN | mDNS blocked, or the IP changed | Try `liveleaf.local`, read the IP from the serial log (`got ip:`) or the router, set a DHCP reservation |
| `temp` and `humi` are `-1` | AM2301 wiring or pull-up, or polling faster than about once per 2 s | Check GPIO4 and the pull-up; poll every 3 s or slower |
| `soil` / `lamp` are `-1` and `tank` looks random | **Setup-mode boot** (ADC and tank input not initialised), or a driver error | Provision Wi-Fi and reboot into STA mode; check the log for `ADC_MANAGER` errors |
| A raw value is stuck at `4095` or `0` | Floating pin or disconnected sensor | Check wiring and sensor power |
| Resets about 10 s after boot, when a log row is written, or when a pump run ends | A 2 KB task stack is too small for file I/O | Raise the stacks of `Sensor Thread Read` and `Start Watering` (4096 or more) |
| The device is unreachable over HTTP for up to about 30 s after boot, and CSV rows are dated 1970 | `start_app()` waits for SNTP before the HTTP server starts, and SNTP cannot reach `pool.ntp.org` (no internet, or UDP 123 blocked) | Fix connectivity. After the timeout the clock stays at 1970 |
| No `WebSocket Connected` in the log | `ip`/`token` never saved (check the `/setup/token` response), no reboot after saving, backend not reachable on port 5000 (firewall), or the server is not Socket.IO v4 | Re-run `POST /setup/token`, reboot, test with the reference stub |
| Connected, but no telemetry | The server never sends `push_sensor_val` (the device does not push by itself), or it rejected the token with `44` | Emit the command on a schedule; check the server-side token check |
| The pump runs from boot, or does not stop | The relay module is **active-low** but the code is active-high; or a Socket.IO `start_watering` was sent (pointer bug, about 12 days) | Check polarity with the pump disconnected ([§3](#3-hardware-and-pin-map)); cut the pump power and reboot to end a runaway run |
| The pump starts by itself when the dashboard opens, or when an app checks the alerts | `GET /action/alerts` runs `alert_action()`, which waters when the soil is dry and the tank is full | Do not poll it ([§8.11](#811-get-actionalerts)) |
| `/calibrate/soil` returns `500 calibrate again` | Setup-mode boot (ADC not initialised) | Reboot into STA mode |
| `/calibrate/tank` answers `302` | The route was removed | Nothing to calibrate: the tank is a switch |
| `/logs/metrics` returns `500 Failed to open HTML file` | No log file yet (before the first row, or a setup-mode boot) | Wait about 10 s after a STA boot |
| `POST /action/watering` answers `400 Missing duration` but the pump runs for 3 s | The handler falls through its `cleanup:` label | Always send a numeric `duration` ([§8.9](#89-watering-over-http)) |
| The tank always shows empty and the alarm sounds | The switch is disconnected, or wired the wrong way (GPIO16 must read LOW when full) | Check GPIO16 and GND ([§3](#3-hardware-and-pin-map)) |
| Alerts or watering behave randomly on a new device | The thresholds were never saved, so they are uninitialised | Save all six thresholds ([§8.10](#810-plant-settings)) |
| The pump runs at every check although the soil is wet | Soil thresholds were entered as percentages | `l_soil` and `h_soil` are **raw counts** and `l_soil` must be greater ([§7.5](#75-alerts-and-automatic-irrigation)) |
| A mistyped URL in STA mode lands on `192.168.1.1` | The captive-portal 404 redirect is active in every mode | Use the documented routes ([§8.1](#81-conventions)) |
| The device reboots when the reset button wire is touched | GPIO17 has no debounce and reacts to any LOW | Use a proper button; keep the wire short |

---

## 16. Known issues and technical debt

This is the final alpha of a prototype, so this list is a **status and handover list**, not a defect list for production. ⚠️ marks things that can crash the device or harm the plant or the hardware. File references are relative to `main/`.

**Pump and plant safety (check first)**

1. ⚠️ **Socket.IO `start_watering` passes the wrong argument.** `webserver/ws.c` calls `xTaskCreate(start_watering, ..., (void *)(int)&duration, ...)`, which passes the **address** of a local variable. `start_watering()` treats its argument as the duration in milliseconds. A stack address on the ESP32 is about 1.07 billion, so the pump would stay on for **roughly 12 days**. The HTTP route and `alert_action()` pass the value correctly. Fix: pass `(void *)duration`.
2. ⚠️ **`GET /action/alerts` is not read-only**, and `dashboard.html` calls it on every page load. `alert_action()` can start a 5 s pump run or sound a 3 s alarm that blocks the HTTP task.
3. ⚠️ **Thresholds are uninitialised until plant settings are saved.** `alert_action()` reads six NVS keys into local variables without defaults, and `read_nvs_int()` leaves the target untouched when a key is missing.
4. ⚠️ **Relay polarity is unverified.** `devices/water_pump.c` drives GPIO26 push-pull with `RELAY_ON 1` and `RELAY_OFF 0`, while the comment says "active low". With an active-low module the pump runs whenever the pin is low, starting at `relay_init()`.
5. ⚠️ **No limits on any watering path:** no maximum duration (HTTP or Socket.IO), no tank check for manual runs, no cooldown, and no mutex, so overlapping runs switch the relay off when the first one ends.
6. ⚠️ **`POST /action/watering` with a bad body still waters.** The handler sends `400 Missing duration`, continues past `cleanup:`, starts a 3 s run and sends a second `200 OK`.
7. **Read errors raise alerts.** Temperature `-1` sets `l_temp`, humidity `-1` sets `l_humidity`, soil `-1` sets `h_soil`.
8. **The soil threshold names are inverted** relative to the raw numbers (`l_soil` is the upper raw bound). The examples in `WebServer.md` (80 and 30) would make every check "dry" and water.
9. A disconnected tank switch reads as "empty": the alarm sounds and nothing is watered (the safe direction), but a broken sensor cannot be told from an empty tank.

**Stability and memory**

10. ⚠️ **2048-byte task stacks do file I/O**: `Sensor Thread Read` (CSV and `alert_action()`), `Start Watering` (watering log) and `button_task`. Overflow is likely.
11. `start_mdns()` runs twice in the SoftAP fallback (from `wifi_ap_setup()` and from `start_app()`). The second `ESP_ERROR_CHECK` may abort the boot (unverified).
12. **No length validation** on `ssid` / `pwd`: values over 31 / 63 bytes overflow stack buffers in `wifi/sta.c` at next boot. `token` / `url` have no limit beyond the 2048-byte body; `ws.c` truncates the URL at 511 bytes.
13. `ws.c` sizes a stack array from the stored `token` length without checking for `-1` (only `ip` is checked). Safe only because `/setup/token` writes both keys together.
14. `app_websocket_start()` runs on every `WIFI_EVENT_STA_CONNECTED` and never destroys the previous client. It also leaks an NVS handle and runs before DHCP assigns an IP.

**Behavior and API inconsistencies**

15. **Any unknown URL redirects to `http://192.168.1.1/`**, in every mode. In STA mode that is usually the user's router.
16. **The HTTP server starts after the SNTP wait** in `start_app()`: up to about 30 s without internet.
17. **In a setup-mode boot `start_app()` is not called**, so the ADC, relay, LEDs, buzzer, reset button, tank input and logging task are off.
18. **Soil calibration does nothing.** `GET /calibrate/soil` stores a value that no code reads, the web button is broken (its `calibrate()` function uses an undefined variable `body`), and its label changed to "Calibrate Dry Soil". The tank calibration route was removed.
19. `interval` is read **once** at boot (hours). A value of 0 or less becomes 6 hours while the log says 1.
20. **CSV:** the header is written only when the file is created (mixed columns after an upgrade); local Cairo time with a hard-coded time zone and no offset; no rotation or delete route; `amount(L)` is a guess (`0.6 L/s`).
21. **`GET /data` changed twice** (raw, then percent, then raw again): older clients may misread `soil` and `tank`.
22. **`WebServer.md` and `WebSocket.md` are partly outdated**: `/calibrate/tank`, the mis-wired watering route and the double free (already fixed), binary log frames, periodic `sensor_data`, percentage-style thresholds and `interval: 300`.
23. **The LCD is disabled**, so nothing on the device shows Wi-Fi or server-link state. Discovery relies on mDNS, whose hostname is the same on every device.
24. 🚧 **No device ID, firmware version or UTC timestamp** in any API or message. The token is the only identity.
25. **OTA is gone:** one 2 MB `factory` slot, `otadata` unused.
26. **The reset button** has no debounce or long-press, only clears `wifi_setup`, and exists only after a STA boot.
27. **Dashboard details:** the soil percentage is not rounded, the tank text reads "Full %" or "Empty %", the "Lux" value comes from assumed constants (a 10 kΩ divider and fixed exponents), the token input uses the invalid `type="token"`, and the three result lines share one id.
28. **Copy-pasted error texts:** `Missing SSID or password` for token errors and `Failed to open HTML file` for missing CSV files.

**Wi-Fi and server link**

29. 🟡 **The Wi-Fi fallback is unverified.** After 5 failed retries `sta.c` calls `wifi_ap_setup()` from the Wi-Fi event handler, which re-runs `esp_wifi_init()` while Wi-Fi is already initialised, on the event-loop stack. Test on hardware. `wifi_sta_connect()` still returns `ESP_OK` on failure.
30. **A mid-session Wi-Fi drop can strand the device in setup mode.** The handler retries 5 times (the counter resets on `GOT_IP`) and then calls `wifi_ap_setup()`. Nothing returns the device to STA short of a reboot or the reset button.
31. **Telemetry is request-only; `ws://`, port 5000 and path are hard-coded;** the token is in the query string without URL-encoding.
32. **The WebSocket callback still blocks** for sensor reads and log streaming, and `esp_websocket_client_send_text(..., portMAX_DELAY)` can wait forever.
33. The opcode filter accepts `0x09` (WebSocket Ping) where the continuation opcode (`0x00`) was probably intended, and fragmented incoming messages are not reassembled.
34. A server that rejects the token (`44...`) is not detected by the device.
35. `wifi_sta_connect()` blocks `app_main`.
36. **`setup_wifi_handle`, `setup_cloud_credentials`, `plant_set_info_handle` and `start_watering_handle` error paths fall through** to the success response.
37. `device_response` is built in a 512-byte buffer; `push_file_logs_raw()` returns `ESP_OK` even when a chunk failed to send, and `log_done` is always sent.
38. `save_plant_data` and `plant_set_info_handle` store values without `commit_nvs()`.

**Security (accepted prototype shortcuts)**

39. HTTP only, no authentication, `Access-Control-Allow-Origin: *` on most routes. Anyone on the LAN can re-provision Wi-Fi, overwrite the backend token and IP, change the thresholds, start the pump, or call the state-changing `GET /calibrate/soil`.
40. The Wi-Fi password and backend token are stored in **plaintext** in NVS. The server link uses plain `ws://` with the token in the URL.
41. The default AP password `liveleaf` is hard-coded and identical on every device.

**Housekeeping**

42. Unused requirements and dependencies: `dns_server` (the portal has its own DNS code now), `vgerwen/lcd1602`, `esp_driver_ledc`, `esp_driver_i2c`.
43. Declared but not defined: `ldr_init()`, `soilsensor_init()`, `i2c_master_init()`, `chirp_loop()`, `options_handler()`. `ws.h` declares a `static` function.
44. `routes.h` has no include guard; `controler.h` is misspelled; `start_setup_server()` is a misleading name; `statues_updater` and the `dht11.c` name (the sensor is an AM2301) are misleading.
45. `devices/lcd.c`, the tank calibration handler and `buttons.h` contain dead or unused code.
46. `.vscode/settings.json` contains **machine-specific absolute paths**, and `.openpost/` (an API-client workspace) is committed.
47. `read_nvs_int()` logs the pointer instead of the value.
48. No license file or tests in the repository.
49. This README was written from a **static read of the source**; the project was not compiled or flashed while documenting it. The Socket.IO protocol was checked only against an emulation of `ws.c` and a `python-socketio` server, not on a real device. The `.openpost` capture is the only evidence from a real device.

**Fixed since snapshot 3** (for the handover): the `save_plant_data` double free, the `start_watering` NULL dereference (without `duration`), the double free in the HTTP watering handler, the mis-wired `/action/watering`, the binary log upload (now text events), the tank direction contradiction (the tank is a switch now), the HTTP-vs-Socket.IO value mismatch, the unused plant settings, the missing captive portal and PMF requirement, the error value leaking into the CSV, command acknowledgements (`device_response`), the hard-coded hourly rule (now `interval`) and the missing reset button.

---

## 17. Proposed roadmap and API additions

💡 **Proposals only.** Nothing here exists. Agree on contracts across mobile / backend / AI / firmware before implementation.

**Firmware priorities (in order)**

1. **Fix `start_watering` over Socket.IO** (pass the duration value, §16 item 1) and the HTTP `400` fall-through (item 6). These are small changes with a large safety effect.
2. **Make `GET /action/alerts` read-only.** Split `alert_action()` into an evaluation and an action step, and call the action step only from the logging task. Update the dashboard accordingly (§16 item 2).
3. **Give the thresholds defaults** (or refuse to water until they are saved), and decide the units: raw ADC counts as today, or percentages with a real soil calibration (§16 items 3, 8, 18).
4. **Add a firmware safety layer for the pump**: one pump task or queue, a mutex, a maximum duration, a cooldown, a daily cap, a tank check for manual runs, bigger stacks, and a completion event (§16 items 5, 10).
5. **Verify the relay polarity** on the bench and fix the misleading comment (§16 item 4).
6. **Fix the network edge cases**: restrict the 404 redirect to setup mode, call `start_mdns()` once, verify the Wi-Fi fallback, and retry STA periodically (§16 items 11, 15, 29, 30).
7. **Do not block the HTTP server on SNTP**, and initialise the ADC, relay and tank input in setup mode too (§16 items 16, 17).
8. **Add a device identity**: `GET /info`, a per-device mDNS hostname (`liveleaf-<id>`), and a UTC `ts` and `device_id` in `sensor_data`; consider periodic telemetry.
9. Optional: re-enable the LCD (restore the dependency, re-wire pins 16 and 17), restore two OTA slots, `wss://` with the token outside the URL, log rotation, the I2C soil sensor, a debounced long-press reset button, and update `WebServer.md` and `WebSocket.md` (or delete them in favour of this README).

**Proposed HTTP additions**

| Method | Path | Purpose |
|---|---|---|
| GET | `/info` | `{device_id, fw_version, uptime_s, wifi_rssi, wifi_mode, time_synced}` |
| GET | `/alerts` | The alert flags **without** side effects |
| POST | `/pump` | `{duration_s}`: start a run (replaces `/action/watering`; the device enforces limits) |
| GET | `/pump` | Pump state, last run, cooldown remaining |
| GET / PUT | `/config` | Thresholds, interval and calibration in one place, with units in the response |
| DELETE | `/logs/metrics`, `/logs/watering` | Clear the CSV logs |
| POST | `/system/reboot` | Apply new settings without a manual power-cycle |
| POST | `/system/reset` | Factory reset (clear NVS) |
| GET | `/data` (v2) | Add `ts`, `device_id`, per-field error flags, and both raw and percent values |

**Proposed Socket.IO additions**

| Direction | Event / action | Purpose |
|---|---|---|
| device -> server | `sensor_data` (v2) | Add `device_id`, `fw`, `ts` (UTC) and per-field error flags |
| device -> server | `pump_status` | Pump started / finished (the `device_response` only says "accepted") |
| device -> server | `alert` | An alert changed: tank empty, soil dry, sensor failure, automatic run |
| server -> device | `start_watering` (v2) | Bounded `duration_s`, enforced on the device |
| server -> device | `set_config` | Push thresholds, interval and calibration |

**Open questions for the team**

- **Who fixes `start_watering` and when?** Until then the server must not send it.
- **Threshold units and calibration:** keep raw ADC counts (and the inverted names) or move to percentages with a real calibration?
- **Automatic rule location:** should the on-device rule stay on when the server link is up, or become a server decision? Should `GET /action/alerts` keep its side effects?
- **Pump safety limits:** the agreed maximum seconds per run, cooldown and runs per day, and where they are enforced.
- **Time standard:** should logs and messages use UTC (recommended) instead of hard-coded Cairo local time?
- **Tank sensor:** confirm the switch type and polarity (GPIO16 reads LOW when full), and whether a level sensor is planned.
- **Documentation:** is this README the single source of truth, or should `WebServer.md` and `WebSocket.md` be updated and kept?

---

## 18. Revision history

| Snapshot | Source archive | Summary |
|---|---|---|
| 1 | `liveleaf-main.zip` | HTTP-only firmware: setup and dashboard pages, `GET /data`, `POST /setup/wifi`. `setup.html` posted to `/setup/token`, which had no route |
| 2 | `livelead-esp-main.zip` | Socket.IO server link, `POST /setup/token`, Wi-Fi fallback. See below |
| 3 | `liveleaf-main_1_.zip` | Pump, calibration, CSV logging, NTP, mDNS, LCD disabled, partition change. See below |
| 4 | `livelead-esp-main_1_.zip` | Final alpha: alerts, digital tank, reset button, captive portal, CORS, acknowledgements. See below |

**Changes in snapshot 2**

- **New `webserver/ws.c`**: Socket.IO v4 client (`esp_websocket_client` 1.8.0) to `ws://<ip>:5000`. Handles the Engine.IO handshake and ping/pong, receives `device_command` (`push_sensor_val`, `pump_on` log-only), emits `sensor_data`. Started from the Wi-Fi event handler on `STA_CONNECTED`.
- **New route `POST /setup/token`** (`setup_cloud_credentials`): stores `token` and `url` (as NVS key `ip`). `setup.html` gained a "Backend IP" input that sends `url`.
- **Wi-Fi fallback** (`wifi/sta.c`): after the 5th failed retry, `wifi_ap_setup()` is called to bring up the SoftAP. Unverified on hardware.
- **`lcd_print_log()` blocks 2 s** per call, which lengthens boot.
- **`get_formatted_metrics()` renamed `get_metrics()`** and declared in `main_app.h`.
- **`dashboard.html`**: now contains the Wi-Fi and token forms, and the light tile is labelled "Lux" (value unchanged).
- **Dependencies**: added `espressif/esp_websocket_client` ^1.8.0 (`dependencies.lock` also bumps the transitive `espp/*` packages to 1.3.11).
- **Unchanged**: sensors, ADC, pin map, partition table, boot order in `main.c`, `/data`, `/setup/wifi`.

**Changes in snapshot 3**

- **`GET /data` changed (breaking):** `soil` and `tank` are now **calibrated percentages** (floats), no longer raw integers. The Socket.IO `sensor_data` still sends raw values.
- **Calibration:** new `GET /calibrate/soil` and `GET /calibrate/tank` store the current raw reading in NVS (`soil`, `tank`). Defaults: 2048 (soil wet), 1930 (tank full).
- **Pump and automatic irrigation:** `relay_init()` is now called from `start_app()`. The relay is a **push-pull, active-high** output (it was open-drain, active-low). `start_watering(int *delay_ms)` takes a duration and logs to `log_watering.csv`. An hourly rule in the logging task waters for 3 s when raw soil is at least 3000 and raw tank is above 1228, and raises a low-tank alarm (yellow LED and `play_alarm()`).
- **CSV logging:** new read-write `/data` partition (`data_rw`) with `log_metrics.csv` (hourly) and `log_watering.csv`. New routes `GET /logs/metrics` and `GET /logs/watering`.
- **Time:** new `wifi/ntp.c` (SNTP, `pool.ntp.org`, hard-coded Cairo time zone).
- **mDNS:** `liveleaf.local`, service `_http._tcp` on port 80 (`espressif/mdns` 1.14.0).
- **New routes:** `/action/watering` (mis-wired to the page handler) and `POST /action/plant/info/pull` (stored, unused). The server now uses all 10 URI handlers.
- **Socket.IO commands:** `pump_on` and `pump_off` removed. Added `push_sensor_log`, `push_watering_log` (raw binary CSV frames), `start_watering` and `save_plant_data`.
- **Boot order:** `start_app()` now runs only in the STA branch, after `wifi_sta_connect()`. `start_mdns()` and `print_time()` run after the Wi-Fi branch, and `print_time()` follows `webserver_register()`.
- **LCD disabled:** `hd44780` removed from the manifest and CMake; every LCD function is a stub that logs with tag `NO-LCD`. The 2 s delay in `lcd_print_log()` is gone, and the 15 s display cycle is replaced by one metrics dump plus an hourly logging loop.
- **Buzzer and LEDs:** new `play_alarm()`; `led_yellow_toggle()` replaced by `led_yellow_on()` / `led_yellow_off()`.
- **Partition table:** `ota_0` replaced by a 2 MB `factory` app; `ota_1` commented out.
- **Web pages:** the token form is now titled "WebServer and Remote Settings" and the `minlength=256` limit was removed; calibration forms were added (buttons broken); the light tile now shows an estimated PPFD; soil and tank tiles show the firmware's percentages.
- **Dependencies:** added `espressif/mdns`, removed `jef-sure/hd44780`; `openthread`, `esp_timer` and `esp_rom` removed from the CMake requirements; transitive `espp/*` packages updated to 1.4.2.
- **Repository:** a copy of this README (the snapshot 2 version) was added at the repository root.
- **Unchanged:** the ADC and DHT drivers, the pin map, `/setup/wifi`, `/setup/token`, and the Socket.IO handshake.

**Changes in snapshot 4 (final alpha)**

- **Alerts and irrigation:** new `alert_action()` and `GET /action/alerts`. It reads six thresholds from NVS and a raw soil reading, sets seven alert flags, and on a dry soil either raises the alarm (tank empty) or starts a 5 s pump task (tank full). The logging loop now sleeps `interval` **hours** (read once from NVS) instead of a fixed hour, and the old rule inside the CSV function is gone. **Side effects on GET** and **uninitialised thresholds** are new risks.
- **Tank sensor:** now a **digital input on GPIO16** (internal pull-up, LOW = full). `metrics.tank` is a `bool`. The analog tank code, `/calibrate/tank` and the calibrated percentages were removed.
- **Soil and `/data`:** `GET /data` returns raw `soil` and `tank` as 0/1 again. `get_metrics()` no longer reads NVS. The CSV `tank` column is `full` / `empty` and the soil column keeps `-1` on a failed read. `/calibrate/soil` remains but nothing reads its value.
- **Air sensor:** `DHT_TYPE_AM2301` instead of `DHT_TYPE_DHT11`.
- **Pump:** `start_watering()` is now a FreeRTOS **task** that receives the duration in milliseconds as its argument. `POST /action/watering` is wired to `start_watering_handle`. The HTTP handler's double free is fixed. The **Socket.IO `start_watering` passes the address of a local variable** (bug).
- **Reset button:** new `devices/buttons.c` on **GPIO17**. A press plays `play_reset()`, clears `wifi_setup` and reboots into setup mode.
- **Captive portal:** `wifi/ap.c` rewritten: static `192.168.1.1/24`, DNS offer and DHCP option 114, a wildcard DNS task, PMF capable but not required, `start_mdns()` inside `wifi_ap_setup()`. A 404 handler redirects unknown URLs to `http://192.168.1.1/` in every mode.
- **HTTP server:** `max_uri_handlers = 16`, wildcard URI matching, a wildcard `OPTIONS` handler, and `Access-Control-Allow-Origin: *` on most handlers.
- **Boot order:** `start_mdns()` and `print_time()` moved from `main.c` into `start_app()`, so the HTTP server now starts after the SNTP wait. `start_app()` also calls `button_init()` and `waterlevel_init()`.
- **Socket.IO:** commands accept a `req_id` and are answered with `device_response` (with `data` for `push_sensor_val`). Logs are sent as text `log_chunk` / `log_done` events instead of binary frames. `start_watering` without `duration` no longer crashes, unknown actions answer `failed`, and the `save_plant_data` double free is fixed.
- **Web pages:** the tank form was removed, the soil button now reads "Calibrate Dry Soil" (still broken), an alerts panel calls `/action/alerts` once on load, the tank shows Full / Empty, soil % is computed in the browser, and the light tile shows "Lux" from the raw value.
- **Repository:** added `main/webserver/WebServer.md`, `main/webserver/WebSocket.md` (the team's API notes, partly outdated) and the `.openpost/` API-client workspace.
- **Dependencies:** `esp_driver_i2c` added to the CMake requirements (no I2C code yet); `soil_sensor.h` declares `i2c_master_init()` and `chirp_loop()` without an implementation.
- **Unchanged:** the LCD stubs, the ADC and LDR drivers, the partition table, `/setup/wifi`, `/setup/token`, the Socket.IO handshake and the Wi-Fi fallback.
