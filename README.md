# hassframe: a Home Assistant display for PocketBook e-readers

[Deutsche Version](README.de.md)

hassframe is a native app for PocketBook e-readers. It turns an old reader into an e-ink wall display for
[Home Assistant](https://www.home-assistant.io), for example in a picture frame.
It shows the time, the date, the weather with a forecast, any HA values and template texts.
You decide what appears where in a WYSIWYG designer in Home Assistant, with separate layouts for portrait and landscape.

| Portrait | Landscape |
|---|---|
| ![Portrait](docs/portrait.png) | ![Landscape](docs/landscape.png) |

![Designer card in Home Assistant](docs/designer.png)

**Features**

- **Designer card** for Home Assistant (`custom:hassframe-designer`). You drag widgets on a grid and resize them.
  The preview is drawn by the same C code as the device, so it looks exactly like the e-ink screen.
  Widgets: clock, date, weather, forecast, value, value list, text (Jinja templates allowed) and Wi-Fi QR code (guests scan it with their phone camera; QR encoder: Project Nayuki, MIT).
- **Portrait and landscape**, switchable from HA, each with its own layout.
- **Front light** on/off and brightness, controlled from HA.
- **Battery reporting**: the app reports `sensor.pocketbook_akku` and `binary_sensor.pocketbook_ladt` to HA.
  A blueprint sends a phone notification when the battery runs low.
- **Gentle on the e-ink screen**: it redraws only when something changes, does a full refresh at most once an hour,
  and updates the clock with partial refreshes.
- **Works offline**: the last layout is cached, so the app starts with the right layout even without a network.
- No PocketBook SDK needed: `libinkview.so` is loaded at runtime.

> The texts on the device and in the designer are **German** (weekdays, labels, messages). The layout,
> your entities and your text widgets can be in any language.

## Requirements

- A PocketBook e-reader with firmware 5.x/6.x (InkView). Developed and tested on the **Touch HD (PB631)**.
  Other ARM models with the same firmware should work, but are untested.
- Home Assistant (a current version), reachable from the reader over the local network via **`http://`**.
  The app needs plain HTTP because it reads the layout over the WebSocket API without TLS.
  `https://` with a reverse proxy does not work for the layout.
- A USB cable to copy files onto the reader. For permanent use in a frame, a USB power supply.

## Installation

### 1. Download

From the latest [release](../../releases/latest):

- `hassframe-pocketbook.zip`: the app for the PocketBook (`applications/hassframe.app`) and the example configuration
- `hassframe-designer.js`: the designer card for Home Assistant

Or build both yourself (see [Building](#building)).

### 2. Home Assistant: helpers

The app reads its settings from these helpers. Create them under
*Settings → Devices & services → Helpers → Create helper*. The entity IDs must match exactly,
or you change them in `hassframe.cfg`.

| Type | Entity ID | Settings |
|---|---|---|
| Dropdown | `input_select.pocketbook_ausrichtung` | Exactly these four options (portrait, landscape, portrait rotated, landscape rotated): `Hochformat`, `Querformat`, `Hochformat (gedreht)`, `Querformat (gedreht)` |
| Toggle | `input_boolean.pocketbook_licht` | Front light on/off |
| Number | `input_number.pocketbook_helligkeit` | 1–100, unit % |
| Number | `input_number.pocketbook_intervall` | 1–60, unit min: how often the reader updates. Each update reloads all values and checks light and settings; in between the reader sleeps. Short = changes show up fast, long = longer battery life |
| Toggle | `input_boolean.pocketbook_energiesparen` | Power saving (default on, also when the helper is missing): the reader sleeps between updates |

The default entity IDs are German (*Ausrichtung* = orientation, *Licht* = light, *Helligkeit* = brightness,
*Intervall* = interval; the app's own sensors: *Akku* = battery, *lädt* = charging). You can use any IDs: set them in `hassframe.cfg`.
The option texts of the orientation dropdown must stay as listed, because the app and the designer look for them.

Tip: when you create a helper, the name determines the entity ID. So name it e.g. `pocketbook_licht` first and rename it afterwards.

Or use the YAML package [`ha/hassframe_package.yaml`](ha/hassframe_package.yaml) (instructions at the top of the file).

All helpers are optional: without them the app uses portrait, leaves the light alone, and uses the intervals from `hassframe.cfg`.

### 3. Home Assistant: designer card

**With HACS:** *HACS → ⋮ → Custom repositories*. Enter this repository's URL with type **Dashboard**,
then install "hassframe designer".

**Manually:**

1. Copy `hassframe-designer.js` to `/config/www/hassframe/` in your HA config folder
   (for example with the *File editor* or *Samba* app, or `make deploy`, see below).
2. Go to *Settings → Dashboards → ⋮ → Resources → Add resource*.
   Use the URL `/local/hassframe/hassframe-designer.js?v=1` with type **JavaScript module**.
   After every update, increase `?v=`, otherwise the browser keeps the old file.

### 4. Home Assistant: dashboard

1. *Settings → Dashboards → Add dashboard → New dashboard from scratch*.
   Title `Pocketbook`, **URL `pocketbook-display`**. The app looks for its layout in this dashboard.
   If you pick another URL, set it as `dashboard` in `hassframe.cfg`.
2. Open the dashboard → ✏️ edit → ⋮ → *Raw configuration editor*. Paste the content of
   [`ha/dashboard.yaml`](ha/dashboard.yaml) and save.

The first view has the controls for light, brightness, intervals, orientation and battery.
The **Designer** view contains the card. All you need is a dashboard named in `hassframe.cfg`
with a `custom:hassframe-designer` card in it. The layout is stored in that card's configuration.

### 5. PocketBook

1. Create a token in HA: *Profile → Security → Long-lived access tokens → Create token*.
2. Unzip `hassframe-pocketbook.zip`, connect the PocketBook via USB and copy:
   - `hassframe.app` → `applications/hassframe.app`
   - `hassframe.cfg.example` → `applications/hassframe.cfg`, then enter `url` and `token`:
     ```ini
     url   = http://192.168.1.10:8123
     token = eyJhbGciOi...
     ```
3. Settings on the reader:
   - *Settings → Power saving*: set auto power-off and auto lock to **Never**
   - *Wi-Fi*: connect automatically, network saved
4. Start the app with *Applications → hassframe*. Home/Back closes it.
   Tap the screen to reload immediately.

PocketBook has no autostart. After restarting the reader, start the app again by hand.

### 6. Design

Open *Pocketbook → Designer* in HA:

- The tabs **Hochformat** (portrait) and **Querformat** (landscape) switch the page you are editing.
  The dropdown **Gerät zeigt** (device shows) sets which orientation the device displays.
- Click an empty cell to add a widget. Drag widgets to move them, and use the corner handle to resize them.
  Keyboard: arrows move, Shift+arrows resize, Del deletes.
- **Speichern** (save) stores both layouts, **Verwerfen** (discard) undoes unsaved changes.
  The device picks up the saved layouts at its next refresh.

### 7. Optional: low-battery notification

Import the blueprint [`ha/blueprints/hassframe_battery_low.yaml`](ha/blueprints/hassframe_battery_low.yaml)
(*Settings → Automations & scenes → Blueprints → Import blueprint*, paste the file's URL on GitHub).
Then create an automation from it and add a notification action for each phone
(*Notifications: Send a notification via mobile_app_…*).

## Configuration (`hassframe.cfg`)

Only `url` and `token` are required. Everything else is set in HA.

| Key | Default | Meaning |
|---|---|---|
| `url` | – | `http://IP:8123` of your Home Assistant |
| `token` | – | Long-lived access token |
| `dashboard` | `pocketbook-display` | URL of the dashboard with the designer card |
| `orientation` | `input_select.pocketbook_ausrichtung` | Orientation helper |
| `light` | `input_boolean.pocketbook_licht` | Front light helper |
| `brightness` | `input_number.pocketbook_helligkeit` | Brightness helper (1–100) |
| `refresh` | `input_number.pocketbook_intervall` | Reload interval in minutes |
| `powersave` | `input_boolean.pocketbook_energiesparen` | Power saving on/off |
| `battery` | `sensor.pocketbook_akku` | Sensor the app reports the battery level to |
| `charging` | `binary_sensor.pocketbook_ladt` | Sensor the app reports charging to |
| `interval` | `60` | Seconds, used only if the `refresh` helper is missing |
| `forecast_min` | `30` | Minutes between forecast updates |
| `battery_min` | `5` | Minutes between battery reports (also sent immediately on change) |
| `flash_min` | `60` | Minutes between full refreshes (against ghosting) |
| `insecure` | `0` | `1` = skip the certificate check for https (layout still needs http) |

The battery sensors are created by the app. They are not registry entities: after an HA restart
they are missing until the next report (at most 5 minutes later).

## Troubleshooting

| Message on the display | Meaning | Fix |
|---|---|---|
| `HTTP 401` | Not authorized | Token is wrong or has been deleted |
| `Verbindung fehlgeschlagen` | Connection failed | Wrong URL/IP, or Wi-Fi is off |
| `https nicht verfügbar` / `WebSocket nicht verfügbar` | https / WebSocket not available | Use `http://IP:8123` instead of https |
| `Noch kein Layout` | No layout yet | Save once in the designer; check `dashboard` in `hassframe.cfg` |
| Designer: "Custom element doesn't exist" | The card is not loaded | Resource missing or browser cache: increase `?v=`, reload with Ctrl+Shift+R |

### Battery life

With **power saving** on (default), the reader sleeps between two updates, like it does between two pages
when you read. A timer wakes it up for the next update.

- There is one rhythm: the **refresh interval**. Light, brightness, orientation and power saving are checked at
  each update, not in between. A change in HA therefore shows up at the next update at the latest.
- Wi-Fi is disconnected between updates when they are at least 60 s apart. Reconnecting takes a few seconds,
  so with shorter intervals Wi-Fi stays connected.
- **Firmware 6.5 and newer**: the app also switches on flight mode between updates, so the Wi-Fi chip is off.
- **Firmware 5.x** has no flight mode for apps. The Wi-Fi chip stays on (disconnected), because both other ways to
  switch it off make the reader's firmware get in the way: with Wi-Fi switched off, its background services keep
  opening the network picker (5–10 % battery each time); with networking switched off, it shows a
  "Turn on Wi-Fi?" dialog that also blocks the app. The battery figures below were measured this way.
- A **clock** widget on the page wakes the reader every minute. Without a clock it only wakes for the updates
  and at midnight (date).
- Before disconnecting, the app waits until the firmware's own background downloads (cloud sync, update check, …)
  have finished, usually a second or two. Cutting them off used to keep the firmware busy for minutes afterwards.
- Each wake-up costs a little battery (reconnecting Wi-Fi and 6–8 s of work), so the **refresh interval** sets battery
  life. Measured on a PocketBook Touch HD (PB631, firmware 5.20) with the light off and no clock widget:

  | Refresh interval | Awake | Battery lasts about |
  |---|---|---|
  | 15 min | 0–1 % of the time | ~10 days (0.4 %/h) |
  | 30 min | 0–1 % | ~2 weeks (0.3 %/h) |

- The best battery life: no clock widget and a refresh interval as long as you can accept (e.g. 60 min).

#### Experimental: SD card mod for firmware 5.x

[`tools/pb5-mod.sh`](tools/pb5-mod.sh) is for readers whose internal microSD card you can take out. It points the
firmware's sync services (Dropbox, PocketBook Cloud, Send-to-PocketBook, update check, …) to a script that exits at
once and keeps the network picker from opening while hassframe has switched Wi-Fi off on purpose. With the mod
present, the app switches Wi-Fi off completely between updates. Only symlinks on partition 2 (`/ebrmain`) change;
`sudo tools/pb5-mod.sh restore` puts the originals back (`status` shows the state). Make an image of the card first.

Measured, it saves no clear extra battery over the default (0.41 %/h at 15 min vs. ~0.3 %/h at 30 min without it), and
the reader's cloud sync and update check stop working while it is installed. So it is not needed.

Power saving off = the reader never sleeps and Wi-Fi stays connected. That uses several percent of the battery
per hour, so only use it on a USB power supply.

## Building

Requirements: [Zig](https://ziglang.org) 0.17 (cross compiler for ARM and WebAssembly), `make`, Python 3.
For `make test`, also a host `cc` with AddressSanitizer and Pillow.

```sh
make            # build/hassframe.app (PocketBook) + build/hassframe-designer.js (HA card)
make test       # test on the PC against a mock HA and a fake libinkview, previews in build/preview-*.png
make deploy HA_SSH=root@192.168.1.10 HA_KEY=~/.ssh/id_ed25519   # copy the card via the "Terminal & SSH" app
```

`web/test.html` tests the designer card without HA: run `make`, start `python3 -m http.server` in the project folder
and open `http://localhost:8000/web/test.html`.

### How it works

- `src/main.c`: main loop, HA requests, orientation, light, battery, layout cache
- `src/render.c`: draws the layout (grid, widgets, weather icons) and builds the HA template. Used on the device and in the designer.
- `src/wasm.c`: bridge that runs `render.c` as WebAssembly in the browser
- `src/ws.c`: minimal WebSocket client (reads the layout via `lovelace/config`)
- `src/iv.c`: InkView functions loaded with `dlopen`; functions of newer firmware are optional
- `src/http.c`: HTTP client (sockets, https via the firmware's libcurl)
- `src/json.c`: small JSON parser
- `web/hassframe-designer.js`: designer card; `web/wrap_wasm.py` bundles it with the renderer
- `test/`: fake libinkview, mock HA server, PNG renderer
- `ha/`: helper package, example dashboard, battery blueprint

## License

[MIT](LICENSE). Not affiliated with PocketBook or Home Assistant.
