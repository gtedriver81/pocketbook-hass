#!/bin/bash
# Startet Mock-HA, lässt die App gegen die Fake-libinkview laufen und rendert Vorschauen.
set -euo pipefail
cd "$(dirname "$0")/.."
B=build/host
PORT=18123
rm -f $B/hassframe.layout.json
python3 test/mock_ha.py $PORT 2> $B/mock.log &
MOCK=$!
trap 'kill $MOCK 2>/dev/null' EXIT
sleep 0.5
mock_state() { curl -s -X POST -d "$1" http://127.0.0.1:$PORT/test/state > /dev/null; }

cat > $B/hassframe.cfg <<EOF
# Testkonfiguration
url = http://127.0.0.1:$PORT/
token = testtoken
EOF

export HASSFRAME_INKVIEW=$PWD/$B/libinkview.so
export HASSFRAME_CONFIG=$PWD/$B/hassframe.cfg
export ASAN_OPTIONS=detect_leaks=1
rm -f $B/netagent.log
printf '#!/bin/sh\necho "$*" >> %s\n[ "$1" = status ] && printf "nagtpid=123\\nwifiready=0\\n"\nexit 0\n' "$PWD/$B/netagent.log" > $B/netagent && chmod +x $B/netagent
export HASSFRAME_NETAGENT=$PWD/$B/netagent
# Gefälschte /proc/net: eine Übertragung der Firmware nach außen (1.2.3.4:443) und Loopback, das nicht zählt
mkdir -p $B/procnet
printf '  sl  local_address rem_address   st\n   0: 9401000A:A000 04030201:01BB 01 0\n   1: 0100007F:B000 0100007F:1F90 01 0\n' > $B/procnet/tcp
printf '  sl  local_address rem_address   st\n   0: 00000000000000000000000001000000:C000 00000000000000000000000001000000:0050 01 0\n' > $B/procnet/tcp6
export HASSFRAME_PROCNET=$PWD/$B/procnet HASSFRAME_WAIT_MS=600 HASSFRAME_APPEAR_MS=300

echo "== Hochformat"
HASSFRAME_LOG=$B/portrait.log STUB_TAP=1 $B/hassframe
python3 test/render.py $B/portrait.log build/preview-hochformat.png

echo "== Querformat (aus HA umgeschaltet)"
mock_state '{"o": "Querformat"}'
HASSFRAME_LOG=$B/landscape.log $B/hassframe
python3 test/render.py $B/landscape.log build/preview-querformat.png
mock_state '{"o": "Hochformat"}'

echo "== Energiesparen: kurzer Takt aus hassframe.cfg (WLAN bleibt), dann Energiesparen aus"
mock_state '{"iv": 0}'
echo "interval = 20" >> $B/hassframe.cfg
HASSFRAME_LOG=$B/sleep.log STUB_ROUNDS=2 $B/hassframe
sed -i '/^interval = 20$/d' $B/hassframe.cfg
mock_state '{"iv": 2, "ps": "off"}'
HASSFRAME_LOG=$B/nosleep.log STUB_ROUNDS=2 $B/hassframe
mock_state '{"ps": "on"}'

echo "== WLAN kommt nach dem Abschalten nicht zurück"
HASSFRAME_LOG=$B/netfail.log STUB_ROUNDS=4 STUB_NET_FAIL=1 $B/hassframe

echo "== Ältere Firmware ohne Flugmodus: Funk bleibt an, nur getrennt"
HASSFRAME_LOG=$B/oldfw.log STUB_ROUNDS=2 HASSFRAME_NO_FLIGHTMODE=1 $B/hassframe

echo "== Firmware 5.x mit SD-Mod: WLAN zwischen den Abrufen ganz aus"
rm -f $B/netagent-mod.log $B/mod-flag; printf 'dropbox_sync\n' > $B/hassframe_dienste.log; : > $B/hassframe_netzsuche.log
printf '#!/bin/sh\necho "$*" >> %s\n[ "$1" = status ] && printf "nagtpid=123\\nwifiready=0\\n"\nexit 0\n' "$PWD/$B/netagent-mod.log" > $B/netagent-mod && chmod +x $B/netagent-mod
HASSFRAME_LOG=$B/mod.log STUB_ROUNDS=3 HASSFRAME_NO_FLIGHTMODE=1 HASSFRAME_MOD=$PWD/test/run.sh HASSFRAME_MOD_FLAG=$PWD/$B/mod-flag \
  HASSFRAME_MOD_LOGDIR=$PWD/$B HASSFRAME_NETAGENT=$PWD/$B/netagent-mod $B/hassframe

echo "== Ohne Verbindung (Layout aus dem Zwischenspeicher)"
sed -i "s/$PORT/18999/" $B/hassframe.cfg
HASSFRAME_LOG=$B/offline.log STUB_ROUNDS=1 $B/hassframe
python3 test/render.py $B/offline.log build/preview-offline.png
sed -i "s/18999/$PORT/" $B/hassframe.cfg

echo "== Falsches Token"
rm -f $B/hassframe.layout.json
sed -i 's/testtoken/falsch/' $B/hassframe.cfg
HASSFRAME_LOG=$B/badtoken.log STUB_ROUNDS=1 $B/hassframe
python3 test/render.py $B/badtoken.log build/preview-fehler.png

echo "== Ohne Konfiguration"
HASSFRAME_CONFIG=/nonexistent HASSFRAME_LOG=$B/nocfg.log $B/hassframe || true
python3 test/render.py $B/nocfg.log build/preview-ohne-config.png

echo "== Checks"
ok() { echo "ok  $1"; }
bad() { echo "FEHLER  $1"; FAIL=1; }
FAIL=0
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
check "Statusleiste deaktiviert" 'grep -q "PANEL 0" $B/portrait.log'
check "Licht an, 35 %" 'grep -q "FRONTLIGHT state=35" $B/portrait.log && grep -q "FRONTLIGHT enabled=1" $B/portrait.log'
check "Layout per WebSocket geholt" 'grep -q "WS .*lovelace/config.*pocketbook-display" $B/mock.log'
check "Template enthält Entitäten des Layouts" 'grep -q "sensor.outdoor_temperature" $B/mock.log'
check "Text-Widget gezeichnet" 'grep -q "TEXT .*Guten Abend" $B/portrait.log'
check "Kachelname aus dem Layout" 'grep -q "TEXT .*Schlafzimmer$" $B/portrait.log'
check "Akku an HA gemeldet" 'grep -q "/api/states/sensor.pocketbook_akku" $B/mock.log'
check "Ladezustand an HA gemeldet" 'grep -q "/api/states/binary_sensor.pocketbook_ladt" $B/mock.log'
check "Vorhersage abgefragt" 'grep -q "get_forecasts" $B/mock.log'
check "Aktualisierung aus HA abgefragt, keine eigene Lichtabfrage mehr" 'grep -q "pocketbook_intervall" $B/mock.log && ! grep -q "lichtabfrage" $B/mock.log'
check "Takt = Aktualisierung aus HA (2 min)" 'grep -q "TIMER hassframe_tick 120000" $B/portrait.log && ! grep "TIMER hassframe_tick" $B/portrait.log | grep -qvE " (50|300|120000)$"'
check "Querformat aus HA übernommen" 'grep -q "ORIENT 1 1448 1072" $B/landscape.log && grep -q "TEXT .*Temperaturen" $B/landscape.log'
check "Offline: Layout aus Zwischenspeicher" 'grep -q "TEXT .*Schlafzimmer$" $B/offline.log && grep -q "TEXT .*Fehler: " $B/offline.log'
check "Energiesparen: schläft nach der Abfrage, kein Schlafverbot" 'grep -q "^SLEEP" $B/portrait.log && ! grep -q "BANSLEEP" $B/portrait.log'
check "Energiesparen: WLAN bleibt bei 20 s verbunden" '! grep -q "NETDISCONNECT" $B/sleep.log && grep -q "TIMER hassframe_tick 20000" $B/sleep.log'
check "Energiesparen: WLAN getrennt bei 2 min" 'grep -q "NETDISCONNECT" $B/portrait.log'
check "Energiesparen aus: Schlafverbot wie bisher" 'grep -q "BANSLEEP" $B/nosleep.log && ! grep -q "^SLEEP" $B/nosleep.log'
check "Uhr auf der Seite: Weckruf jede Minute (nach dem Laden des Layouts)" 'awk "/# --- tick 0/ {t=1} t && /TIMER hassframe_clock/ {n++; if (\$3 > 61000) bad=1} END {exit bad || !n}" $B/portrait.log'
check "Nach dem Trennen Flugmodus an, WLAN-Chip nicht extra abgeschaltet" 'grep -A1 "NETDISCONNECT" $B/portrait.log | grep -q "FLIGHTMODE 1" && ! grep -q "WIFIPOWER 0" $B/portrait.log && grep -q "^status" $B/netagent.log'
check "Vor dem Verbinden Flugmodus aus" 'grep -A1 "FLIGHTMODE 0" $B/portrait.log | grep -q "NETCONNECT ok"'
check "Beim Beenden Flugmodus aus (Lesesoftware nicht im Flugmodus lassen)" 'test "$(grep FLIGHTMODE $B/portrait.log | tail -1)" = "FLIGHTMODE 0"'
check "Ohne Flugmodus (Firmware 5.x): nur trennen, Funk und Netzwerk bleiben an" 'grep -q "NETDISCONNECT" $B/oldfw.log && ! grep -q "WIFIPOWER 0" $B/oldfw.log && ! grep -qE "^(net|wifi) off" $B/netagent.log && ! grep -q "FLIGHTMODE" $B/oldfw.log'
check "SD-Mod: nach dem Trennen WLAN aus, vor dem Verbinden wieder an" 'grep -q "^wifi off" $B/netagent-mod.log && test $(grep -c "^wifi off" $B/netagent-mod.log) -ge 2 && awk "/^wifi off/{o=1} o && /^wifi on/{ok=1} END{exit !ok}" $B/netagent-mod.log'
check "SD-Mod: Merkdatei beim Beenden gelöscht, WLAN wieder an" 'test ! -e $B/mod-flag && test "$(grep "^wifi" $B/netagent-mod.log | tail -1)" = "wifi on"'
check "SD-Mod: nicht auf Dienste gewartet, Zähler und Modus gemeldet" 'grep -q "sd_mod.:1,.netzsuche_blockiert.:0,.dienste_blockiert.:1" $B/mock.log && grep -q "funk_aus.:.WLAN aus (SD-Mod)" $B/mock.log && grep -q "sd_mod.:0,.netzsuche_blockiert.:-1" $B/mock.log'
check "Flugmodus und Firmware an HA gemeldet" 'grep -q "funk_aus.:.Flugmodus" $B/mock.log && grep -q "funk_aus.:.nein (Firmware ohne Flugmodus)" $B/mock.log && grep -q "firmware.:.U631.6.8.1234" $B/mock.log'
check "Prozess-Diagnose an HA gemeldet" 'grep -q "cpu_top.:.[a-z]" $B/mock.log && grep -q "prozesse_gestartet.:[0-9]" $B/mock.log && grep -q "cpu_prozent.:[0-9]" $B/mock.log'
check "netagent-Status an HA gemeldet" 'grep -q "netagent.:.nagtpid=123; wifiready=0" $B/mock.log'
check "Verbindung scheitert: Firmware-WLAN-Schalter wieder an (netagent wifi on)" 'grep -q "^wifi on" $B/netagent.log'
check "Verbindung klappt nach dem Abschalten zweimal nicht: Funk bleibt an" 'test $(grep -c "FLIGHTMODE 1" $B/netfail.log) -eq 2'
check "IP und Chip-Status an HA gemeldet" 'grep -q "wlan_chip_nach_trennen" $B/mock.log && grep -q "\"ip\":" $B/mock.log'
check "Diagnose (Wachanteil, WLAN, Schlafmodus) an HA gemeldet" 'grep -q "wach_prozent\":[0-9]" $B/mock.log && grep -q "arbeit_ms\":[0-9]" $B/mock.log && grep -q "schlafmodus\":1" $B/mock.log'
check "Vor dem Trennen auf Übertragungen der Firmware gewartet, Gegenstelle gemeldet" 'grep -q "offen_beim_trennen.:.1.2.3.4:443\"" $B/mock.log && grep -q "offen_nach_warten.:.1.2.3.4:443\"" $B/mock.log && grep -qE "warten_ms.:(6|7|8)[0-9]{2}," $B/mock.log'
check "Prozesse nach dem Warten gemeldet" 'grep -q "prozesse_nach_warten" $B/mock.log'
check "uid der App gemeldet" 'grep -q "app_uid.:[0-9]" $B/mock.log'
check "Fehler 401 wird angezeigt" 'grep -q "Anmeldung abgelehnt" $B/badtoken.log'
echo "Vorschauen: build/preview-*.png"
exit $FAIL
