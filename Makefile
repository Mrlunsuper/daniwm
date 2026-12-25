CC      ?= gcc
PREFIX  ?= /usr/local
BINDIR  ?= $(PREFIX)/bin
SESSIONDIR ?= $(PREFIX)/share/xsessions
EXAMPLEDIR ?= $(PREFIX)/share/daniwm

CFLAGS  ?= -O2
CFLAGS  += -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
CFLAGS  += -Wall -Wextra -Wpedantic -Wshadow -D_FORTIFY_SOURCE=2
CFLAGS  += -fstack-protector-strong -fPIE
CFLAGS  += -Wformat=2 -Wformat-security
CFLAGS  += $(shell pkg-config --cflags xft 2>/dev/null)
CFLAGS  += -MMD -MP
LDFLAGS ?= -lX11 -lXi -lXinerama -lXrandr
LDFLAGS += $(shell pkg-config --libs xft fontconfig 2>/dev/null)
LDFLAGS += -pie -Wl,-z,relro,-z,now

# XPresent (hardware vsync) cho dani-comp: ưu tiên header hệ thống, kế đến
# dev/ (vendored cho máy thiếu libXpresent-devel), không có thì build thiếu
# XPresent -> dani-comp tự fallback XCopyArea (xem WITH_XPRESENT trong comp.c).
COMP_CFLAGS =
COMP_XPRESENT_LIBS =
ifneq ($(wildcard /usr/include/X11/extensions/Xpresent.h),)
COMP_CFLAGS += -DWITH_XPRESENT
COMP_XPRESENT_LIBS = -lXpresent
else ifneq ($(wildcard dev/include/X11/extensions/Xpresent.h),)
COMP_CFLAGS += -DWITH_XPRESENT -Idev/include
COMP_XPRESENT_LIBS = -Ldev/lib -lXpresent
endif
COMP_LDFLAGS = -lX11 -lXcomposite -lXdamage -lXfixes -lXrender -lXext $(COMP_XPRESENT_LIBS) -pie -Wl,-z,relro,-z,now
# gcc nix không thấy header/lib hệ thống và linker nix bỏ qua RUNPATH +
# cache hệ thống -> binary link xong vẫn "cannot open shared object" lúc
# chạy. Vá ở đây cho build chính (với gcc hệ thống thì vô hiệu).
# Test script tự build helper thì dùng test/toolchain.sh (cùng logic).
SYS_CFLAGS =
SYS_LDFLAGS =
ifneq ($(wildcard /usr/include/X11/Xlib.h),)
SYS_CFLAGS = -isystem /usr/include
endif
ifneq ($(wildcard /usr/lib64/libX11.so),)
SYS_LDFLAGS = -L/usr/lib64
endif
ifneq ($(findstring /nix,$(shell readlink -f $(shell command -v $(firstword $(CC)) 2>/dev/null) 2>/dev/null)),)
SYS_LDFLAGS += -Wl,-dynamic-linker,/lib64/ld-linux-x86-64.so.2
endif
CFLAGS += $(SYS_CFLAGS)
LDFLAGS += $(SYS_LDFLAGS)
COMP_LDFLAGS += $(SYS_LDFLAGS)

# cairo (real PNG app icons for dani-run, rofi-style): auto-detect; when
# missing, dani-run falls back to Nerd glyphs / first letters (like XPresent).
CAIRO_LIBS =
ifneq ($(shell pkg-config --exists cairo && echo yes),)
CFLAGS += -DHAVE_CAIRO $(shell pkg-config --cflags cairo)
CAIRO_LIBS = $(shell pkg-config --libs cairo)
endif

SRCS = src/overview.c src/state.c src/monitor.c src/sysmon.c src/bar.c src/ewmh.c \
       src/layout.c src/client.c src/mouse.c src/keys.c src/config.c src/tray.c src/rename.c src/xerr.c src/swipe.c src/gestures.c src/wallcolor.c src/main.c
OBJS = $(SRCS:.c=.o)

all: daniwm dani-comp dani-run

# Headless and isolated-display animation checks (Phases 0, 1A and 1B).
# The copied-image experiment remains test-only; exit-layer owns detached images.
.PHONY: check-animation check-animation-xvfb check-animation-wm
check-animation:
	sh test/test-animation.sh
	sh test/test-layout-prototype.sh --headless
	sh test/test-ws-capture.sh --headless

# Phase 3-P1 workspace capture prototype, test-only, never linked into binaries.
.PHONY: check-ws-capture
check-ws-capture:
	sh test/test-ws-capture.sh

# Phase 3-P2 workspace crossfade prototype, test-only, never linked into binaries.
.PHONY: check-ws-render
check-ws-render:
	sh test/test-ws-render.sh

# Phase 2 mandatory coordination/input prototype, never linked into binaries.
.PHONY: check-layout-prototype
check-layout-prototype:
	sh test/test-layout-prototype.sh

check-animation-xvfb:
	sh test/test-animation-xvfb.sh

check-animation-wm:
	sh test/test-animation-wm.sh

# Phase 2 best-effort layout movement on a private Xvfb.
.PHONY: check-layout-animation
check-layout-animation:
	sh test/test-layout-animation.sh

# Phase 3-I workspace crossfade on a private Xvfb (copy and Present paths).
.PHONY: check-workspace-animation
check-workspace-animation:
	sh test/test-workspace-animation.sh

# Phase 4 overview fade on a private Xvfb (copy and Present paths).
.PHONY: check-overview-animation
check-overview-animation:
	sh test/test-overview-animation.sh

.PHONY: check-overview
check-overview:
	sh test/test-overview.sh
	sh test/test-overview-xvfb.sh

daniwm: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS) -lXcomposite -lXrender -lm

dani-run: src/run.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS) $(CAIRO_LIBS) -lXrender -lm

dani-comp: src/comp.o src/animation.o src/exit-layer.o
	$(CC) $(CFLAGS) -o $@ $^ $(COMP_LDFLAGS)

src/comp.o: src/comp.c
	$(CC) $(CFLAGS) $(COMP_CFLAGS) -c -o $@ $<

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

-include $(OBJS:.o=.d) src/comp.d src/animation.d src/exit-layer.d

test/dock-helper: test/dock-helper.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -o $@ $< -lX11 $(SYS_LDFLAGS)

test/click-helper: test/click-helper.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -o $@ $< -lX11 $(SYS_LDFLAGS)

test/tray-icon-helper: test/tray-icon-helper.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -o $@ $< -lX11 $(SYS_LDFLAGS)

test/menu-helper: test/menu-helper.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -o $@ $< -lX11 $(SYS_LDFLAGS)

test/dialog-helper: test/dialog-helper.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -o $@ $< -lX11 $(SYS_LDFLAGS)

test/float-click-helper: test/float-click-helper.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -o $@ $< -lX11 $(SYS_LDFLAGS)

# Opt-in diagnostic only; never run by startup, install, or normal check.
test/xi2-gesture-probe: test/xi2-gesture-probe.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -o $@ $< -lXi -lX11 $(SYS_LDFLAGS)

test/xi2-gesture-probe-unsupported: test/xi2-gesture-probe.c
	$(CC) $(filter-out -MMD -MP,$(CFLAGS)) -DPROBE_NO_GESTURES -o $@ $< -lXi -lX11 $(SYS_LDFLAGS)

check-xi2-probe: test/xi2-gesture-probe test/xi2-gesture-probe-unsupported
	sh ./test/test-xi2-gesture-probe.sh

check-swipe:
	sh ./test/test-swipe.sh

check-ai:
	./test/test-ai.sh

check: check-ai daniwm dani-comp dani-run test/dock-helper test/tray-icon-helper test/click-helper \
       test/menu-helper test/dialog-helper test/float-click-helper
	./test/run-all.sh

install: daniwm dani-comp dani-run install-examples
	install -Dm755 daniwm $(DESTDIR)$(BINDIR)/daniwm
	install -Dm755 dani-comp $(DESTDIR)$(BINDIR)/dani-comp
	install -Dm755 dani-run $(DESTDIR)$(BINDIR)/dani-run
	install -Dm755 dani-ai $(DESTDIR)$(BINDIR)/dani-ai
	sed -e 's|^Exec=.*|Exec=$(BINDIR)/daniwm|' -e 's|^TryExec=.*|TryExec=$(BINDIR)/daniwm|' \
		daniwm.desktop | install -Dm644 /dev/stdin $(DESTDIR)$(SESSIONDIR)/daniwm.desktop
	@if [ -z "$(DESTDIR)" ]; then $(MAKE) install-user; \
	else echo "skip install-user (DESTDIR set; run 'make install-user' as user)"; fi

# System-wide examples (packaging-safe, never touches $$HOME).
install-examples:
	install -Dm644 config $(DESTDIR)$(EXAMPLEDIR)/config.example
	install -Dm644 run.config $(DESTDIR)$(EXAMPLEDIR)/run.config.example
	install -Dm755 autostart.sh $(DESTDIR)$(EXAMPLEDIR)/autostart.sh.example
	install -Dm644 ai.system.example $(DESTDIR)$(EXAMPLEDIR)/ai.system.example
	install -Dm644 ai.config.example.json $(DESTDIR)$(EXAMPLEDIR)/ai.config.example.json
	install -Dm644 ai.tools/btc_market.json $(DESTDIR)$(EXAMPLEDIR)/ai.tools/btc_market.json
	install -Dm755 ai.tools/btc_market.py $(DESTDIR)$(EXAMPLEDIR)/ai.tools/btc_market.py
	install -Dm644 ai.tools/xauusd_market.json $(DESTDIR)$(EXAMPLEDIR)/ai.tools/xauusd_market.json
	install -Dm755 ai.tools/xauusd_market.py $(DESTDIR)$(EXAMPLEDIR)/ai.tools/xauusd_market.py

# User config: copies repo config + autostart.sh into
# $${XDG_CONFIG_HOME:-$$HOME/.config}/daniwm/ (honours SUDO_USER under sudo).
# Never overwrites existing files. Run without sudo:
#   make install-user
install-user:
	@confdir="$${XDG_CONFIG_HOME:-$$HOME/.config}/daniwm"; \
	if [ -n "$(SUDO_USER)" ] && [ "$(SUDO_USER)" != "root" ]; then \
	  userhome=$$(getent passwd "$(SUDO_USER)" | cut -d: -f6); \
	  [ -n "$$userhome" ] && confdir="$$userhome/.config/daniwm"; \
	fi; \
	mkdir -p "$$confdir"; \
	if [ ! -e "$$confdir/config" ]; then install -m644 config "$$confdir/config"; echo "installed $$confdir/config"; \
	else echo "keep existing $$confdir/config"; fi; \
	if [ ! -e "$$confdir/autostart.sh" ]; then install -m755 autostart.sh "$$confdir/autostart.sh"; echo "installed $$confdir/autostart.sh"; \
	else echo "keep existing $$confdir/autostart.sh"; fi; \
	for s in set-wallpaper.sh power-profile.sh; do \
	  if [ ! -e "$$confdir/$$s" ]; then install -m755 "$$s" "$$confdir/$$s"; echo "installed $$confdir/$$s"; \
	  else echo "keep existing $$confdir/$$s"; fi; \
	done; \
	if [ ! -e "$$confdir/run.config" ]; then install -m644 run.config "$$confdir/run.config"; echo "installed $$confdir/run.config"; \
	else echo "keep existing $$confdir/run.config"; fi; \
	aidir="$$(dirname "$$confdir")/dani-ai"; \
	mkdir -p "$$aidir/tools"; \
	if [ ! -e "$$aidir/system.md" ]; then install -m644 ai.system.example "$$aidir/system.md"; echo "installed $$aidir/system.md"; \
	else echo "keep existing $$aidir/system.md"; fi; \
	for tool in ai.tools/*.json ai.tools/*.py; do \
	  [ -e "$$tool" ] || continue; \
	  if [ ! -e "$$aidir/tools/$$(basename "$$tool")" ]; then \
	    install -m644 "$$tool" "$$aidir/tools/"; echo "installed $$aidir/tools/$$(basename "$$tool")"; \
	  else echo "keep existing $$aidir/tools/$$(basename "$$tool")"; fi; \
	done

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/daniwm $(DESTDIR)$(BINDIR)/dani-comp $(DESTDIR)$(BINDIR)/dani-run $(DESTDIR)$(BINDIR)/dani-ai $(DESTDIR)$(SESSIONDIR)/daniwm.desktop
	rm -f $(DESTDIR)$(EXAMPLEDIR)/config.example $(DESTDIR)$(EXAMPLEDIR)/run.config.example $(DESTDIR)$(EXAMPLEDIR)/autostart.sh.example $(DESTDIR)$(EXAMPLEDIR)/ai.system.example
	rm -f $(DESTDIR)$(EXAMPLEDIR)/ai.config.example.json
	rm -f $(DESTDIR)$(EXAMPLEDIR)/ai.tools/btc_market.json $(DESTDIR)$(EXAMPLEDIR)/ai.tools/btc_market.py
	rm -f $(DESTDIR)$(EXAMPLEDIR)/ai.tools/xauusd_market.json $(DESTDIR)$(EXAMPLEDIR)/ai.tools/xauusd_market.py

clean:
	rm -f daniwm dani-comp dani-run test/dock-helper test/tray-icon-helper test/click-helper test/menu-helper test/dialog-helper test/float-click-helper test/xi2-gesture-probe test/xi2-gesture-probe-unsupported src/*.o src/*.d
	rm -rf __pycache__

.PHONY: all clean check check-ai check-swipe check-xi2-probe install install-examples install-user uninstall
