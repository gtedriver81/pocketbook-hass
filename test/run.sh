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
check "Fehler 401 wird angezeigt" 'grep -q "Anmeldung abgelehnt" $B/badtoken.log'
echo "Vorschauen: build/preview-*.png"
exit $FAIL
