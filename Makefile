# hassframe – Home-Assistant-Display für PocketBook
#
#   make            -> build/hassframe.app (PocketBook, ARMv7 via zig cc) + build/hassframe-designer.js (Karte für HA)
#   make test       -> baut für den PC und erzeugt Vorschaubilder in build/
#
# Kein PocketBook-SDK nötig: libinkview.so wird zur Laufzeit per dlopen geladen.

ZIG     ?= $(or $(shell command -v zig),$(wildcard $(HOME)/.local/opt/zig-x86_64-linux-0.17.1/zig),zig)
TARGET  ?= arm-linux-gnueabi.2.17
ARMFLAGS = -mcpu=cortex_a9 -Os -std=gnu11 -Wall -Wextra -Wno-unused-parameter
SRC      = src/main.c src/iv.c src/http.c src/json.c src/render.c src/qrcodegen.c src/ws.c

all: build/hassframe.app wasm

# ---------- Vorschau-Renderer für den Designer (WebAssembly) ----------
WASM_SRC = src/wasm.c src/render.c src/qrcodegen.c src/json.c
wasm: build/hassframe-designer.js

build/hassframe.wasm: $(WASM_SRC) src/*.h
	@mkdir -p build
	$(ZIG) cc -target wasm32-wasi -mexec-model=reactor -Os -std=gnu11 -Wall -Wextra -Wno-unused-parameter -o $@ $(WASM_SRC) -s

# Renderer als JS (Ressource in HA) + Bündel Renderer/Karte für web/test.html
build/hassframe-designer.js: build/hassframe.wasm web/hassframe-designer.js web/wrap_wasm.py
	python3 web/wrap_wasm.py build/hassframe.wasm web/hassframe-designer.js build/

build/hassframe.app: $(SRC) src/*.h
	@mkdir -p build
	$(ZIG) cc -target $(TARGET) $(ARMFLAGS) -o $@ $(SRC) -ldl -s

# ---------- Tests auf dem PC ----------
build/host/hassframe: $(SRC) src/*.h
	@mkdir -p build/host
	cc -std=gnu11 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -o $@ $(SRC) -ldl

build/host/libinkview.so: test/stub_inkview.c
	@mkdir -p build/host
	cc -shared -fPIC -g -o $@ $<

test: build/host/hassframe build/host/libinkview.so
	./test/run.sh

clean:
	rm -rf build

.PHONY: all test clean wasm deploy

# ---------- Designer nach Home Assistant kopieren (SSH-App "Terminal & SSH") ----------
# build/hassframe-designer.js enthält Renderer + Karte in einer Datei.
#   make deploy HA_SSH=root@192.168.1.10 HA_KEY=~/.ssh/id_ed25519
HA_SSH ?= root@homeassistant.local
HA_KEY ?=
SSH_OPT = $(if $(HA_KEY),-i $(HA_KEY)) -o StrictHostKeyChecking=accept-new
deploy: build/hassframe-designer.js
	ssh $(SSH_OPT) $(HA_SSH) 'mkdir -p /config/www/hassframe'
	scp $(SSH_OPT) build/hassframe-designer.js $(HA_SSH):/config/www/hassframe/
	@echo "Kopiert. Ressource /local/hassframe/hassframe-designer.js?v=$$(sha1sum build/hassframe-designer.js | cut -c1-8) eintragen (neues ?v= gegen den Browser-Cache)."
