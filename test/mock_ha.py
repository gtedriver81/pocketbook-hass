#!/usr/bin/env python3
"""Mini-Home-Assistant für Tests: REST-Endpunkte der App + WebSocket (lovelace/config)."""
import base64
import hashlib
import json
import os
import re
import struct
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

TOKEN = "testtoken"
HERE = os.path.dirname(os.path.abspath(__file__))
STATE = {"light": "on", "bri": 35, "iv": 2, "lp": 20, "o": "Hochformat", "ps": "on", "sm": "Standard"}

ENTITIES = {
    "sensor.outdoor_temperature": ("Außentemperatur", "4,6", "°C"),
    "sensor.bedroom_temperature": ("Schlafzimmer Temperatur", "21,2", "°C"),
    "sensor.bedroom_humidity": ("Schlafzimmer Luftfeuchtigkeit", "38,4", "%"),
    "sensor.hallway_temperature": ("Flur Temperatur", "21,8", "°C"),
    "sensor.entrance_temperature": ("Eingang Temperatur", "19,7", "°C"),
    "binary_sensor.haustuer": ("Haustür", "Geschlossen", ""),
}
WEATHER = {"c": "partlycloudy", "ct": "Teilweise bewölkt", "t": 3.3, "h": 98, "ws": 7.6, "wu": "km/h"}
FORECAST = [
    {"datetime": "2026-12-04T11:00:00+00:00", "condition": "fog", "temperature": 5.1, "templow": 1.2, "precipitation": 0},
    {"datetime": "2026-12-05T11:00:00+00:00", "condition": "rainy", "temperature": 7.0, "templow": 3.4, "precipitation": 4.2},
    {"datetime": "2026-12-06T11:00:00+00:00", "condition": "cloudy", "temperature": 6.2, "templow": 2.0, "precipitation": 0.3},
    {"datetime": "2026-12-07T11:00:00+00:00", "condition": "snowy", "temperature": 1.0, "templow": -3.5, "precipitation": 2},
    {"datetime": "2026-12-08T11:00:00+00:00", "condition": "sunny", "temperature": 2.4, "templow": -5.0, "precipitation": 0},
    {"datetime": "2026-12-09T11:00:00+00:00", "condition": "lightning-rainy", "temperature": 9, "templow": 4},
]


def layout():
    with open(os.environ.get("MOCK_LAYOUT", os.path.join(HERE, "layout.json")), encoding="utf-8") as f:
        return json.load(f)


def dashboard():
    return {"views": [
        {"title": "Designer", "path": "designer", "panel": True,
         "cards": [{"type": "custom:hassframe-designer", "layout": layout()}]},
        {"title": "Gerät", "path": "pocketbook", "type": "sections", "sections": []},
    ]}


def render(tpl):
    """Beantwortet die beiden Template-Arten der App."""
    if "ns.e" in tpl:
        lists = re.findall(r"for e in \[(.*?)\]", tpl)
        ents = re.findall(r"'([^']+)'", lists[0]) if lists else []
        weathers = re.findall(r"'([^']+)'", lists[1]) if len(lists) > 1 else []
        e = []
        for eid in ents:
            n, v, u = ENTITIES.get(eid, (eid, "–", ""))
            e.append({"e": eid, "n": n, "v": v, "u": u})
        w = [dict(WEATHER, e=eid) for eid in weathers]
        texts = {m: "Guten Abend" for m in re.findall(r"'([A-Za-z0-9_-]+)': t_\d+", tpl)}
        d = {"e": e, "w": w, "t": texts}
        if "'light'" in tpl:
            d.update(light=STATE["light"], bri=STATE["bri"], iv=STATE["iv"], lp=STATE["lp"], o=STATE["o"], ps=STATE["ps"], sm=STATE["sm"])
        return json.dumps(d, ensure_ascii=False)
    return f"{STATE['light']}|{STATE['bri']}|{STATE['iv']}|{STATE['lp']}|{STATE['o']}|{STATE['ps']}|{STATE['sm']}"


class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *a):
        pass

    def reply(self, code, body, ctype="application/json"):
        b = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def auth(self):
        if self.headers.get("Authorization") != f"Bearer {TOKEN}":
            self.reply(401, '{"message":"401: Unauthorized"}')
            return False
        return True

    # ---------- WebSocket ----------
    def ws_send(self, obj):
        data = json.dumps(obj, ensure_ascii=False).encode()
        n = len(data)
        hdr = bytes([0x81]) + (bytes([n]) if n < 126 else
                               bytes([126]) + struct.pack(">H", n) if n < 65536 else
                               bytes([127]) + struct.pack(">Q", n))
        self.wfile.write(hdr + data)
        self.wfile.flush()

    def ws_recv(self):
        b0, b1 = self.rfile.read(2)
        n = b1 & 0x7F
        if n == 126:
            n = struct.unpack(">H", self.rfile.read(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self.rfile.read(8))[0]
        assert b1 & 0x80, "Client-Frames müssen maskiert sein"
        mask = self.rfile.read(4)
        data = bytes(c ^ mask[i % 4] for i, c in enumerate(self.rfile.read(n)))
        return json.loads(data)

    def websocket(self):
        key = self.headers.get("Sec-WebSocket-Key", "")
        # wie HA (aiohttp): Schlüssel muss genau 16 Byte ergeben, sonst 400
        try:
            ok = len(base64.b64decode(key, validate=True)) == 16
        except Exception:
            ok = False
        if not ok or self.headers.get("Sec-WebSocket-Version") != "13":
            self.send_error(400, "Handshake error")
            return
        acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.send_response(101)
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", acc)
        self.end_headers()
        self.wfile.flush()
        self.ws_send({"type": "auth_required", "ha_version": "2026.12.0"})
        a = self.ws_recv()
        if a.get("access_token") != TOKEN:
            self.ws_send({"type": "auth_invalid", "message": "Invalid access token"})
            return
        self.ws_send({"type": "auth_ok", "ha_version": "2026.12.0"})
        cmd = self.ws_recv()
        print("WS", json.dumps(cmd), file=sys.stderr, flush=True)
        if cmd.get("type") == "lovelace/config" and cmd.get("url_path") == "pocketbook-display":
            self.ws_send({"id": cmd["id"], "type": "result", "success": True, "result": dashboard()})
        else:
            self.ws_send({"id": cmd["id"], "type": "result", "success": False,
                          "error": {"code": "config_not_found", "message": "No config found."}})

    def do_GET(self):
        if self.path == "/api/websocket" and self.headers.get("Upgrade", "").lower() == "websocket":
            return self.websocket()
        if self.auth():
            self.reply(404, "{}")

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        if self.path == "/test/state":  # Steuerung aus run.sh
            STATE.update(json.loads(body))
            return self.reply(200, "{}")
        if not self.auth():
            return
        print("POST", self.path, body[:300].replace("\n", " "), file=sys.stderr, flush=True)
        if self.path == "/api/template":
            self.reply(200, render(json.loads(body)["template"]), "text/plain; charset=utf-8")
        elif self.path.startswith("/api/services/weather/get_forecasts"):
            eid = json.loads(body)["entity_id"]
            self.reply(200, json.dumps({"changed_states": [], "service_response": {eid: {"forecast": FORECAST}}}))
        elif self.path.startswith("/api/states/"):
            json.loads(body)  # muss gültiges JSON sein
            self.reply(201, body)
        else:
            self.reply(404, "{}")


if __name__ == "__main__":
    ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
