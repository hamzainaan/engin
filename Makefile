CC ?= cc
CFLAGS ?= -O3 -flto -Wall -Wextra
WASI_CC ?= clang --target=wasm32-wasip1
WASI_CFLAGS ?= -Oz -flto -Wall -Wextra -Wl,--strip-all -Wl,-z,stack-size=2097152
SOURCES = $(wildcard src/*.c)
HEADERS = $(wildcard headers/*.h)

bin/engin: $(SOURCES) $(HEADERS)
	mkdir -p bin
	$(CC) $(CFLAGS) -Iheaders -o $@ $(SOURCES) -lm

wasm: bin/engin.wasm

bin/engin.wasm: $(SOURCES) $(HEADERS)
	mkdir -p bin
	$(WASI_CC) $(WASI_CFLAGS) -Iheaders -o $@ $(SOURCES) -lm

clean:
	rm -rf bin

.PHONY: wasm clean
