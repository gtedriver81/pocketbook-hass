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

echo "== Hochformat"
HASSFRAME_LOG=$B/portrait.log STUB_TAP=1 $B/hassframe
python3 test/render.py $B/portrait.log build/preview-hochformat.png

echo "== Querformat (aus HA umgeschaltet)"
mock_state '{"o": "Querformat"}'
HASSFRAME_LOG=$B/landscape.log $B/hassframe
python3 test/render.py $B/landscape.log build/preview-querformat.png
mock_state '{"o": "Hochformat"}'

echo "== Energiesparen: lange Lichtabfrage (WLAN trennen), dann Energiesparen aus"
mock_state '{"lp": 120, "sm": "GoSleep"}'
HASSFRAME_LOG=$B/sleep.log STUB_ROUNDS=2 $B/hassframe
HASSFRAME_LOG=$B/gosleepfail.log STUB_ROUNDS=3 STUB_NET_FAIL=1 $B/hassframe
mock_state '{"sm": "Standard"}'
mock_state '{"lp": 20, "ps": "off"}'
HASSFRAME_LOG=$B/nosleep.log STUB_ROUNDS=2 $B/hassframe
mock_state '{"ps": "on"}'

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
check "Intervall + Lichtabfrage aus HA abgefragt" 'grep -q "pocketbook_intervall" $B/mock.log && grep -q "pocketbook_lichtabfrage" $B/mock.log'
check "Takt 20 s aus HA übernommen" 'grep -q "TIMER hassframe_tick 20000" $B/portrait.log'
check "Querformat aus HA übernommen" 'grep -q "ORIENT 1 1448 1072" $B/landscape.log && grep -q "TEXT .*Temperaturen" $B/landscape.log'
check "Offline: Layout aus Zwischenspeicher" 'grep -q "TEXT .*Schlafzimmer$" $B/offline.log && grep -q "TEXT .*Fehler: " $B/offline.log'
check "Energiesparen: schläft nach der Abfrage, kein Schlafverbot" 'grep -q "^SLEEP" $B/portrait.log && ! grep -q "BANSLEEP" $B/portrait.log'
check "Energiesparen: WLAN bleibt bei 20 s verbunden" '! grep -q "NETDISCONNECT" $B/portrait.log'
check "Energiesparen: WLAN getrennt bei 120 s" 'grep -q "NETDISCONNECT" $B/sleep.log && grep -q "TIMER hassframe_tick 120000" $B/sleep.log'
check "Energiesparen aus: Schlafverbot wie bisher" 'grep -q "BANSLEEP" $B/nosleep.log && ! grep -q "^SLEEP" $B/nosleep.log'
check "Uhr auf der Seite: Weckruf jede Minute (nach dem Laden des Layouts)" 'awk "/# --- tick 0/ {t=1} t && /TIMER hassframe_clock/ {n++; if (\$3 > 61000) bad=1} END {exit bad || !n}" $B/portrait.log'
check "Diagnose (Wachanteil, WLAN, Schlafmodus) an HA gemeldet" 'grep -q "wach_prozent\":[0-9]" $B/mock.log && grep -q "schlafmodus\":1" $B/mock.log'
check "Schlafmethode GoSleep aus HA: schläft bis kurz vor dem nächsten Takt" 'grep -q "GOSLEEP 119[0-9][0-9][0-9] 0" $B/sleep.log && grep -q "arbeit_ms\":[0-9]" $B/mock.log'
check "Vor dem Verbinden WLAN eingeschaltet" 'grep -B1 "NETCONNECT" $B/sleep.log | grep -q "WIFIPOWER 1"'
check "WLAN nach GoSleep weg: Rückfall auf ForcingSleep" 'test $(grep -c "^GOSLEEP" $B/gosleepfail.log) -eq 1 && grep -q "^SLEEP" $B/gosleepfail.log'
check "Fehler 401 wird angezeigt" 'grep -q "Anmeldung abgelehnt" $B/badtoken.log'
echo "Vorschauen: build/preview-*.png"
exit $FAIL
