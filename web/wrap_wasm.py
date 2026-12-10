#!/usr/bin/env python3
"""Verpackt hassframe.wasm (deflate-raw, Base64 in 100er-Zeilen) als JS-Modul für eine
Inline-Dashboard-Ressource in HA, und baut zusätzlich ein Bündel mit der Designer-Karte.

    wrap_wasm.py build/hassframe.wasm web/hassframe-designer.js build/
      -> build/hassframe-wasm.js       (Ressource 1: Renderer)
      -> build/hassframe-designer.js   (Bündel: Renderer + Karte, für die Testseite)
"""
import base64
import os
import sys
import zlib

wasm, card, outdir = sys.argv[1:4]
with open(wasm, "rb") as f:
    c = zlib.compressobj(9, zlib.DEFLATED, -15)  # deflate-raw, entpackt per DecompressionStream
    b64 = base64.b64encode(c.compress(f.read()) + c.flush()).decode()
lines = ",\n".join(f'"{b64[i:i + 100]}"' for i in range(0, len(b64), 100))
blob = ("// hassframe – Vorschau-Renderer (src/render.c als WebAssembly), erzeugt von web/wrap_wasm.py\n"
        f"window.__hassframeWasmZ = [\n{lines}\n].join(\"\");\n"
        'window.dispatchEvent(new Event("hassframe-wasm"));\n')
with open(os.path.join(outdir, "hassframe-wasm.js"), "w", encoding="utf-8") as f:
    f.write(blob)
with open(card, encoding="utf-8") as f:
    code = f.read()
with open(os.path.join(outdir, "hassframe-designer.js"), "w", encoding="utf-8") as f:
    f.write(blob + code)
for n in ("hassframe-wasm.js", "hassframe-designer.js"):
    print(n, os.path.getsize(os.path.join(outdir, n)), "Bytes")
