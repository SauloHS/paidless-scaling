CC      ?= gcc
CFLAGS  ?= -O2 -g -Wall -Wextra -std=gnu11
GIO_CFLAGS := $(shell pkg-config --cflags gio-2.0)
GIO_LIBS   := $(shell pkg-config --libs gio-2.0)
WL_CFLAGS  := $(shell pkg-config --cflags wayland-server xkbcommon pixman-1)
WL_LIBS    := $(shell pkg-config --libs wayland-server xkbcommon pixman-1)
EGL_CFLAGS := $(shell pkg-config --cflags egl 2>/dev/null)
EGL_LIBS   := $(shell pkg-config --libs egl 2>/dev/null)
PROTO_DIR  := /usr/share/wayland-protocols

CPPFLAGS += -Isrc -Ithird_party -Ibuild/gen $(GIO_CFLAGS) $(WL_CFLAGS) $(EGL_CFLAGS)
LDFLAGS ?=
LDLIBS  += -lX11 -lGL -lXcomposite -lXfixes -lXrandr -lm $(GIO_LIBS) $(WL_LIBS) $(EGL_LIBS) -pthread

BIN     := build/paidless

SRCS    := src/main.c src/gl.c src/capture.c src/render.c src/portal.c src/nested.c src/hud.c
OBJS    := $(SRCS:src/%.c=build/%.o) \
           build/gen/xdg-shell-protocol.o \
           build/gen/viewporter-protocol.o \
           build/gen/linux-dmabuf-v1-protocol.o

SHADERS := build/gen/shaders_blob.h
PROTO_H := build/gen/xdg-shell-server-protocol.h
PROTO_C := build/gen/xdg-shell-protocol.c
VP_H    := build/gen/viewporter-server-protocol.h
VP_C    := build/gen/viewporter-protocol.c
DM_H    := build/gen/linux-dmabuf-v1-server-protocol.h
DM_C    := build/gen/linux-dmabuf-v1-protocol.c

.PHONY: all clean shaders

all: $(BIN)

shaders: $(SHADERS)

# Regenerate the embedded GLSL whenever the sources change.
$(SHADERS): src/glsl/easu.frag src/glsl/rcas.frag third_party/ffx_fsr1.h third_party/ffx_a.h gen_shaders.py
	python3 gen_shaders.py

$(PROTO_H): $(PROTO_DIR)/stable/xdg-shell/xdg-shell.xml | build/gen
	wayland-scanner server-header $< $@

$(PROTO_C): $(PROTO_DIR)/stable/xdg-shell/xdg-shell.xml | build/gen
	wayland-scanner private-code $< $@

$(VP_H): $(PROTO_DIR)/stable/viewporter/viewporter.xml | build/gen
	wayland-scanner server-header $< $@

$(VP_C): $(PROTO_DIR)/stable/viewporter/viewporter.xml | build/gen
	wayland-scanner private-code $< $@

$(DM_H): $(PROTO_DIR)/stable/linux-dmabuf/linux-dmabuf-v1.xml | build/gen
	wayland-scanner server-header $< $@

$(DM_C): $(PROTO_DIR)/stable/linux-dmabuf/linux-dmabuf-v1.xml | build/gen
	wayland-scanner private-code $< $@

build/gen/xdg-shell-protocol.o: $(PROTO_C) $(PROTO_H)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $(PROTO_C) -o $@

build/gen/viewporter-protocol.o: $(VP_C) $(VP_H)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $(VP_C) -o $@

build/gen/linux-dmabuf-v1-protocol.o: $(DM_C) $(DM_H)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $(DM_C) -o $@

build/%.o: src/%.c $(SHADERS) src/paidless.h | build
	$(CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

build/nested.o: $(PROTO_H) $(VP_H) $(DM_H)

$(BIN): $(OBJS)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

build build/gen:
	mkdir -p $@

clean:
	rm -f build/*.o $(BIN)
