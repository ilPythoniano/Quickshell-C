# make            optimised build in build/
# make test       unit + integration tests, built with the sanitizers in build-san/
# make install    PREFIX=/usr/local, DESTDIR for packages
# make SAN=1 ...  AddressSanitizer + UBSan build in build-san/
CC      ?= gcc
PREFIX  ?= /usr/local
B       := $(if $(SAN),build-san,build)
PKGS    := wayland-client xkbcommon freetype2 harfbuzz fontconfig libpng libjpeg libwebp libwebpdemux libsystemd zlib
ARCH    := $(firstword $(subst -, ,$(shell $(CC) -dumpmachine)))
CF      := $(if $(filter x86_64 i%86,$(ARCH)),-fcf-protection)$(if $(filter aarch64,$(ARCH)),-mbranch-protection=standard)
HARDEN  := -fstack-protector-strong -fstack-clash-protection $(CF) -fPIE $(if $(SAN),,-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3)
, := ,
MAP     := -ffile-prefix-map=$(CURDIR)=. # no build path in the binary
OPT     := $(if $(SAN),-O1 -fsanitize=address$(,)undefined -fno-omit-frame-pointer,-O2 -flto=auto)
CPPFLAGS += -D_GNU_SOURCE -Isrc -I$(B)/gen -Ithird_party/quickjs -Ithird_party/vulkan $(shell pkg-config --cflags $(PKGS)) \
            $(shell pkg-config --cflags libpipewire-0.3)
WARN    := -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-trigraphs -Wvla
CFLAGS  += -std=gnu2x -g1 $(MAP) $(OPT) $(HARDEN)
LDFLAGS += $(MAP) -pie -Wl,-z,relro,-z,now,-z,noexecstack,--as-needed $(OPT)
LDLIBS  := $(shell pkg-config --libs $(PKGS)) -lgif -lm -ldl -lpthread

SRC   := $(wildcard src/*.c)
QJS   := quickjs dtoa libregexp libunicode
PROTO := $(basename $(notdir $(wildcard protocols/*.xml)))
SPV   := $(patsubst shaders/%,$(B)/gen/%.spv.h,$(wildcard shaders/*.vert shaders/*.frag))
QML   := $(shell find qml -type f 2>/dev/null)
OBJ   := $(SRC:src/%.c=$(B)/%.o) $(QJS:%=$(B)/qjs-%.o) $(PROTO:%=$(B)/proto-%.o) $(B)/embed.o
LIBOBJ := $(filter-out $(B)/main.o,$(OBJ))
GENH  := $(PROTO:%=$(B)/gen/%-client-protocol.h)
TESTS := $(patsubst tests/%.c,$(B)/tests/%,$(wildcard tests/test_*.c))

.PHONY: all test check clean install
.SECONDARY:
all: $(B)/quickshell $(B)/qs
$(B)/quickshell: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
$(B)/qs: $(B)/quickshell
	ln -sf quickshell $@
$(B)/%.o: src/%.c $(GENH) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -MMD -c -o $@ $<
$(B)/qjs-%.o: third_party/quickjs/%.c | $(B)
	$(CC) -D_GNU_SOURCE $(CFLAGS) -w -c -o $@ $<
$(B)/proto-%.o: $(B)/gen/%-protocol.c
	$(CC) $(CFLAGS) -w -c -o $@ $<
$(B)/gen/%-protocol.c: protocols/%.xml | $(B)
	wayland-scanner private-code $< $@
$(B)/gen/%-client-protocol.h: protocols/%.xml | $(B)
	wayland-scanner client-header $< $@
$(B)/render_vk.o: $(SPV)
$(B)/gen/%.spv.h: shaders/% $(wildcard shaders/*.glsl) | $(B)
	glslc -O --target-env=vulkan1.3 -mfmt=num -o $@ $<
# Built-in QML files, compiled into the binary: { "Quickshell/Widgets/IconImage.qml", data, len }
$(B)/gen/embed.c: $(QML) tools/embed.sh | $(B)
	sh tools/embed.sh qml > $@
$(B)/embed.o: $(B)/gen/embed.c
	$(CC) $(CFLAGS) -w -c -o $@ $<
# test_auth replaces libpam with a fake and must not run without it
$(B)/tests/fake_pam.so: tests/fake_pam.c | $(B)
	$(CC) -std=gnu2x -g1 -shared -fPIC -o $@ $<
$(B)/tests/test_auth: tests/test_auth.c $(LIBOBJ) $(B)/tests/fake_pam.so | $(B)
	$(CC) $(CPPFLAGS) -DFAKE_PAM='"$(CURDIR)/$(B)/tests/fake_pam.so"' $(CFLAGS) $(WARN) -o $@ $(filter-out %.so,$^) -Wl,--wrap=dlopen $(LDFLAGS) $(LDLIBS)
# test_hyprland brings its own stand-ins for the rest of the program
$(B)/tests/test_hyprland: tests/test_hyprland.c $(patsubst %,$(B)/%.o,base loop engine values js_qt qml_parse qml_load qtcore qs_hyprland embed $(QJS:%=qjs-%)) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -o $@ $^ $(LDFLAGS) $(LDLIBS)
$(B)/tests/pointer: tests/pointer.c $(B)/proto-wlr-virtual-pointer-unstable-v1.o $(B)/proto-virtual-keyboard-unstable-v1.o | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $^ $(LDFLAGS) $(LDLIBS)
$(B)/tests/%: tests/%.c $(LIBOBJ) | $(B)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -o $@ $^ $(LDFLAGS) $(LDLIBS)
# these feed pointer events to a tree that has no window
$(B)/tests/test_pathview $(B)/tests/test_controls: LDFLAGS += -Wl,--wrap=win_set_cursor
# clipboard, blinking and input method state are watched without a compositor
$(B)/tests/test_edit: private CPPFLAGS += -DWRAP
$(B)/tests/test_edit: private LDFLAGS += -Wl,--wrap=win_schedule,--wrap=win_text_cursor,--wrap=wl_clipboard_get,--wrap=wl_clipboard_set
$(B):
	mkdir -p $(B)/gen $(B)/tests
test: # always with the sanitizers; T="name..." runs a selection
	$(MAKE) SAN=1 check
check: all $(TESTS) $(B)/tests/pointer
	bash tests/run.sh $(B) $(T)
install: all
	install -Dm755 $(B)/quickshell $(DESTDIR)$(PREFIX)/bin/quickshell
	ln -sf quickshell $(DESTDIR)$(PREFIX)/bin/qs
clean:
	rm -rf build build-san
-include $(wildcard $(B)/*.d)
