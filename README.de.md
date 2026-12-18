# hassframe: PocketBook als Home-Assistant-Display

[English version](README.md)

hassframe ist eine native App für PocketBook-E-Reader. Sie macht aus einem alten Reader ein E-Ink-Display für
[Home Assistant](https://www.home-assistant.io), zum Beispiel im Bilderrahmen.
Sie zeigt Uhrzeit, Datum, Wetter mit Vorhersage, beliebige HA-Werte und Template-Texte.
Was wo erscheint, legst du in HA mit einem WYSIWYG-Designer fest, getrennt für Hoch- und Querformat.

| Hochformat | Querformat |
|---|---|
| ![Hochformat](docs/portrait.png) | ![Querformat](docs/landscape.png) |

![Designer-Karte in Home Assistant](docs/designer.png)

**Funktionen**

- **Designer-Karte** für Home Assistant (`custom:hassframe-designer`). Du ziehst Widgets auf ein Raster und änderst ihre Größe.
  Die Vorschau zeichnet derselbe C-Code wie das Gerät, sie sieht also genau aus wie das E-Ink-Display.
  Widgets: Uhr, Datum, Wetter, Vorhersage, Wert, Werteliste, Text (auch mit Jinja-Templates) und WLAN-QR-Code (Gäste scannen ihn mit der Handykamera; QR-Encoder: Project Nayuki, MIT).
- **Hoch- und Querformat**, umschaltbar aus HA, jeweils mit eigenem Layout.
- **Beleuchtung** an/aus und Helligkeit, gesteuert aus HA.
- **Akkumeldung**: Die App meldet `sensor.pocketbook_akku` und `binary_sensor.pocketbook_ladt` an HA.
  Eine Blueprint schickt eine Handy-Benachrichtigung, wenn der Akku leer wird.
- **Schonend fürs E-Ink-Display**: Neu gezeichnet wird nur bei Änderungen, ein komplettes Neuzeichnen höchstens einmal pro Stunde,
  und die Uhr wird nur teilweise aktualisiert.
- **Funktioniert offline**: Das letzte Layout wird zwischengespeichert. So startet die App auch ohne Netz mit dem richtigen Layout.
- Kein PocketBook-SDK nötig: `libinkview.so` wird zur Laufzeit geladen.

## Voraussetzungen

- Ein PocketBook-E-Reader mit Firmware 5.x/6.x (InkView). Entwickelt und getestet auf dem **Touch HD (PB631)**.
  Andere ARM-Modelle mit derselben Firmware sollten laufen, sind aber nicht getestet.
- Home Assistant (aktuelle Version), vom Reader im lokalen Netz über **`http://`** erreichbar.
  Die App braucht unverschlüsseltes HTTP, weil sie das Layout ohne TLS über die WebSocket-API liest.
  `https://` über einen Reverse-Proxy funktioniert für das Layout nicht.
- Ein USB-Kabel zum Kopieren der Dateien. Für den Dauerbetrieb im Rahmen ein USB-Netzteil.

## Installation

### 1. Herunterladen

Aus dem neuesten [Release](../../releases/latest):

- `hassframe-pocketbook.zip`: die App fürs PocketBook (`applications/hassframe.app`) und die Beispiel-Konfiguration
- `hassframe-designer.js`: die Designer-Karte für Home Assistant

Oder beides selbst bauen (siehe [Bauen](#bauen)).

### 2. Home Assistant: Helfer

Die App liest ihre Einstellungen aus diesen Helfern. Leg sie an unter
*Einstellungen → Geräte & Dienste → Helfer → Helfer erstellen*. Die Entitäts-IDs müssen genau stimmen.
Sonst trägst du die abweichenden IDs in `hassframe.cfg` ein.

| Typ | Entitäts-ID | Einstellungen |
|---|---|---|
| Dropdown | `input_select.pocketbook_ausrichtung` | Optionen genau so: `Hochformat`, `Querformat`, `Hochformat (gedreht)`, `Querformat (gedreht)` |
| Schalter | `input_boolean.pocketbook_licht` | Beleuchtung an/aus |
| Zahlenwert | `input_number.pocketbook_helligkeit` | 1–100, Einheit % |
| Zahlenwert | `input_number.pocketbook_intervall` | 1–60, Einheit min: wie oft der Reader aktualisiert. Jede Aktualisierung lädt alle Werte neu und prüft Licht und Einstellungen; dazwischen schläft der Reader. Kurz = Änderungen erscheinen schnell, lang = Akku hält länger |
| Schalter | `input_boolean.pocketbook_energiesparen` | Energiesparen (Standard an, auch wenn der Helfer fehlt): Der Reader schläft zwischen den Abfragen |

Tipp: Beim Anlegen bestimmt der Name die Entitäts-ID. Nenn den Helfer also zuerst z. B. `pocketbook_licht` und benenn ihn danach um.

Oder nimm das YAML-Package [`ha/hassframe_package.yaml`](ha/hassframe_package.yaml) (Anleitung oben in der Datei).

Alle Helfer sind optional. Ohne sie zeigt die App Hochformat, lässt die Beleuchtung unverändert und nimmt die Intervalle aus `hassframe.cfg`.

### 3. Home Assistant: Designer-Karte

**Mit HACS:** *HACS → ⋮ → Benutzerdefinierte Repositories*. Die URL dieses Repositorys mit Typ **Dashboard** eintragen,
dann „hassframe designer“ installieren.

**Von Hand:**

1. `hassframe-designer.js` nach `/config/www/hassframe/` im HA-Konfigurationsordner kopieren
   (z. B. mit der App *File editor* oder *Samba*, oder mit `make deploy`, siehe unten).
2. *Einstellungen → Dashboards → ⋮ → Ressourcen → Ressource hinzufügen*.
   URL `/local/hassframe/hassframe-designer.js?v=1`, Typ **JavaScript-Modul**.
   Nach jedem Update `?v=` hochzählen, sonst behält der Browser die alte Datei.

### 4. Home Assistant: Dashboard

1. *Einstellungen → Dashboards → Dashboard hinzufügen → Neues Dashboard von Grund auf*.
   Titel `Pocketbook`, **URL `pocketbook-display`**. In diesem Dashboard sucht die App ihr Layout.
   Wählst du eine andere URL, trag sie als `dashboard` in `hassframe.cfg` ein.
2. Dashboard öffnen → ✏️ Bearbeiten → ⋮ → *Raw-Konfigurationseditor*. Den Inhalt von
   [`ha/dashboard.yaml`](ha/dashboard.yaml) einfügen und speichern.

In der ersten Ansicht liegen die Regler für Licht, Helligkeit, Intervalle, Ausrichtung und Akku.
Die Ansicht **Designer** enthält die Karte. Nötig ist nur ein Dashboard, das in `hassframe.cfg` steht und eine
Karte `custom:hassframe-designer` enthält. Das Layout wird in der Konfiguration dieser Karte gespeichert.

### 5. PocketBook

1. In HA ein Token erstellen: *Profil → Sicherheit → Langlebige Zugriffstoken → Token erstellen*.
2. `hassframe-pocketbook.zip` entpacken, PocketBook per USB anschließen und kopieren:
   - `hassframe.app` → `applications/hassframe.app`
   - `hassframe.cfg.example` → `applications/hassframe.cfg`, dann `url` und `token` eintragen:
     ```ini
     url   = http://192.168.1.10:8123
     token = eyJhbGciOi...
     ```
3. Einstellungen am Reader:
   - *Einstellungen → Energiesparen*: automatisches Ausschalten und Sperren auf **Nie**
   - *WLAN*: automatisch verbinden, Netz gespeichert
4. App über *Anwendungen → hassframe* starten. Mit Home/Zurück wird sie beendet.
   Tippst du aufs Display, lädt es sofort neu.

PocketBook hat keinen Autostart. Nach einem Neustart des Readers musst du die App wieder von Hand starten.

### 6. Gestalten

In HA *Pocketbook → Designer* öffnen:

- Mit **Hochformat / Querformat** wechselst du die Seite, die du bearbeitest. **Gerät zeigt** legt fest, was das Gerät anzeigt.
- Klick auf eine leere Zelle fügt ein Widget hinzu. Widgets verschiebst du per Ziehen, die Größe änderst du am Griff in der Ecke.
  Tastatur: Pfeile verschieben, Umschalt+Pfeile ändern die Größe, Entf löscht.
- **Speichern** sichert beide Layouts. Das Gerät übernimmt sie beim nächsten Aktualisieren.

### 7. Optional: Warnung bei leerem Akku

Die Blueprint [`ha/blueprints/hassframe_battery_low.yaml`](ha/blueprints/hassframe_battery_low.yaml) importieren
(*Einstellungen → Automationen & Szenen → Blueprints → Blueprint importieren*, URL der Datei auf GitHub einfügen).
Daraus eine Automation erstellen und für jedes Handy eine Benachrichtigungs-Aktion hinzufügen
(*Benachrichtigungen: Benachrichtigung über mobile_app_… senden*).

## Konfiguration (`hassframe.cfg`)

Pflicht sind nur `url` und `token`. Alles andere stellst du in HA ein.

| Schlüssel | Standard | Bedeutung |
|---|---|---|
| `url` | – | `http://IP:8123` deines Home Assistant |
| `token` | – | Langlebiges Zugriffstoken |
| `dashboard` | `pocketbook-display` | URL des Dashboards mit der Designer-Karte |
| `orientation` | `input_select.pocketbook_ausrichtung` | Helfer für die Ausrichtung |
| `light` | `input_boolean.pocketbook_licht` | Helfer für die Beleuchtung |
| `brightness` | `input_number.pocketbook_helligkeit` | Helfer für die Helligkeit (1–100) |
| `refresh` | `input_number.pocketbook_intervall` | Aktualisierungsintervall in Minuten |
| `powersave` | `input_boolean.pocketbook_energiesparen` | Energiesparen an/aus |
| `battery` | `sensor.pocketbook_akku` | Sensor, an den die App den Akkustand meldet |
| `charging` | `binary_sensor.pocketbook_ladt` | Sensor, an den die App den Ladezustand meldet |
| `interval` | `60` | Sekunden, nur wenn der Helfer `refresh` fehlt |
| `forecast_min` | `30` | Minuten zwischen zwei Abrufen der Vorhersage |
| `battery_min` | `5` | Minuten zwischen zwei Akkumeldungen (bei Änderung sofort) |
| `flash_min` | `60` | Minuten zwischen zwei kompletten Neuzeichnungen (gegen Geisterbilder) |
| `insecure` | `0` | `1` = Zertifikat bei https nicht prüfen (das Layout braucht trotzdem http) |

Die Akku-Sensoren legt die App selbst an. Sie stehen nicht in der Entitätsliste von HA:
Nach einem HA-Neustart fehlen sie bis zur nächsten Meldung (höchstens 5 Minuten).

## Fehlersuche

| Meldung auf dem Display | Ursache |
|---|---|
| `HTTP 401` | Token falsch oder gelöscht |
| `Verbindung fehlgeschlagen` | URL/IP falsch oder WLAN aus |
| `https nicht verfügbar` / `WebSocket nicht verfügbar` | `http://IP:8123` statt https verwenden |
| `Noch kein Layout` | Im Designer einmal speichern; `dashboard` in `hassframe.cfg` prüfen |
| Designer: „Custom element doesn't exist“ | Ressource fehlt oder Browser-Cache: `?v=` hochzählen, mit Strg+Umschalt+R neu laden |

### Akkulaufzeit

Mit **Energiesparen** (Standard) schläft der Reader zwischen zwei Aktualisierungen, so wie beim Lesen zwischen zwei Seiten.
Ein Timer weckt ihn zur nächsten Aktualisierung.

- Es gibt nur einen Takt: die **Aktualisierung**. Licht, Helligkeit, Ausrichtung und Energiesparen werden bei jeder
  Aktualisierung geprüft, nicht dazwischen. Eine Änderung in HA erscheint also spätestens bei der nächsten Aktualisierung.
- Das WLAN wird zwischen den Aktualisierungen getrennt, wenn sie mindestens 60 s auseinanderliegen. Das Wiederverbinden
  dauert einige Sekunden, bei kürzeren Abständen bleibt das WLAN deshalb verbunden.
- **Firmware 6.5 und neuer**: Die App schaltet zwischen den Aktualisierungen zusätzlich den Flugmodus ein, der WLAN-Chip ist dann aus.
- **Firmware 5.x** bietet Apps keinen Flugmodus. Der WLAN-Chip bleibt an (nur getrennt), denn beide anderen Wege, ihn
  abzuschalten, rufen die Lesesoftware auf den Plan: Bei ausgeschaltetem WLAN öffnen ihre Hintergrunddienste immer wieder
  die Netzwerksuche (5–10 % Akku pro Mal), bei ausgeschaltetem Netzwerk fragt sie „WLAN einschalten?" und blockiert damit
  auch die App. Die Akkuwerte unten sind so gemessen.
- Ein **Uhr**-Widget auf der Seite weckt den Reader jede Minute. Ohne Uhr wacht er nur zu den Aktualisierungen und um Mitternacht (Datum) auf.
- Vor dem Trennen wartet die App, bis die eigenen Hintergrund-Downloads der Firmware (Cloud-Sync, Update-Prüfung …)
  fertig sind, meist ein bis zwei Sekunden. Wurden sie abgeschnitten, blieb die Firmware danach minutenlang beschäftigt.
- Jedes Aufwachen kostet etwas Akku (WLAN verbinden und 6–8 s Arbeit), die **Aktualisierung** bestimmt also die
  Laufzeit. Gemessen auf einem PocketBook Touch HD (PB631, Firmware 5.20) mit ausgeschaltetem Licht und ohne Uhr-Widget:

  | Aktualisierung alle | Wach | Akku hält etwa |
  |---|---|---|
  | 15 min | 0–1 % der Zeit | ~10 Tage (0,4 %/h) |
  | 30 min | 0–1 % | ~2 Wochen (0,3 %/h) |

- Am längsten hält der Akku ohne Uhr-Widget und mit einer Aktualisierung so selten wie für dich vertretbar (z. B. 60 min).

#### Experimentell: SD-Mod für Firmware 5.x

[`tools/pb5-mod.sh`](tools/pb5-mod.sh) ist für Reader, deren interne microSD-Karte du herausnehmen kannst. Es legt die
Sync-Dienste der Firmware (Dropbox, PocketBook Cloud, Send-to-PocketBook, Update-Prüfung …) still und verhindert, dass
die Netzwerksuche aufgeht, solange hassframe das WLAN absichtlich ausgeschaltet hat. Mit der Mod schaltet die App das
WLAN zwischen den Aktualisierungen ganz aus. Geändert werden nur Symlinks auf Partition 2 (`/ebrmain`);
`sudo tools/pb5-mod.sh restore` stellt den Originalzustand wieder her (`status` zeigt ihn an). Vorher ein Abbild der Karte machen.

Gemessen spart sie gegenüber dem Standard keinen klaren zusätzlichen Akku (0,41 %/h bei 15 min gegenüber ~0,3 %/h bei
30 min ohne Mod), und Cloud-Sync und Update-Prüfung des Readers funktionieren nicht, solange sie installiert ist. Nötig ist sie also nicht.

Energiesparen aus = der Reader schläft nie und das WLAN bleibt verbunden. Das kostet mehrere Prozent Akku pro Stunde,
also nur mit USB-Netzteil verwenden.

## Bauen

Voraussetzungen: [Zig](https://ziglang.org) 0.17 (Cross-Compiler für ARM und WebAssembly), `make`, Python 3.
Für `make test` zusätzlich ein `cc` für den PC mit AddressSanitizer und Pillow.

```sh
make            # build/hassframe.app (PocketBook) + build/hassframe-designer.js (Karte für HA)
make test       # Test auf dem PC gegen Mock-HA und Fake-libinkview, Vorschauen in build/preview-*.png
make deploy HA_SSH=root@192.168.1.10 HA_KEY=~/.ssh/id_ed25519   # Karte über die App „Terminal & SSH“ kopieren
```

`web/test.html` testet die Designer-Karte ohne HA: `make` ausführen, im Projektordner `python3 -m http.server` starten
und `http://localhost:8000/web/test.html` öffnen.

### Aufbau

- `src/main.c`: Ablauf, HA-Abfragen, Ausrichtung, Licht, Akku, Zwischenspeicher des Layouts
- `src/render.c`: zeichnet das Layout (Raster, Widgets, Wettersymbole) und baut das HA-Template. Läuft auf dem Gerät und im Designer.
- `src/wasm.c`: Brücke, über die `render.c` als WebAssembly im Browser zeichnet
- `src/ws.c`: minimaler WebSocket-Client (liest das Layout über `lovelace/config`)
- `src/iv.c`: InkView-Funktionen per `dlopen`; Funktionen neuerer Firmware sind optional
- `src/http.c`: HTTP-Client (Sockets, https über die libcurl der Firmware)
- `src/json.c`: kleiner JSON-Parser
- `web/hassframe-designer.js`: Designer-Karte; `web/wrap_wasm.py` bündelt sie mit dem Renderer
- `test/`: Fake-libinkview, Mock-HA-Server, PNG-Renderer
- `ha/`: Helfer-Package, Beispiel-Dashboard, Akku-Blueprint

## Lizenz

[MIT](LICENSE). Kein offizielles Projekt von PocketBook oder Home Assistant.
