# stone-desktop: the phone side of the external desktop (route C,
# docs/desktop-convergence.md). prepare.sh puts the sources from
# tools/convergence next to this file.
PREFIX ?= /usr
LIBDIR = $(PREFIX)/lib/stone-desktop
SHAREDIR = $(PREFIX)/share/stone-desktop
UNITDIR = $(PREFIX)/lib/systemd/user
SCHEMADIR = $(PREFIX)/share/glib-2.0/schemas
MULTIARCH := $(shell dpkg-architecture -qDEB_HOST_MULTIARCH)
CFLAGS ?= -O2
CFLAGS += -Wall
CPPFLAGS ?=
LDFLAGS ?=

all: stone-cast stone-input stone-audio

stone-cast: stone-cast.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -I/usr/include/droidmedia $$(pkg-config --cflags gio-unix-2.0) \
	  -o $@ $< $(LDFLAGS) -ldroidmedia /usr/lib/$(MULTIARCH)/libhybris-common.so.1 \
	  -lyuv $$(pkg-config --libs gio-unix-2.0) -ldl -lpthread

stone-audio: stone-audio.c stone-audio.h stone-input.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ stone-audio.c $(LDFLAGS) \
	  $$(pkg-config --cflags --libs libpulse-simple libpulse) -lpthread

vk.h: protocols/virtual-keyboard-unstable-v1.xml
	wayland-scanner client-header $< $@
vk.c: protocols/virtual-keyboard-unstable-v1.xml
	wayland-scanner private-code $< $@
vp.h: protocols/wlr-virtual-pointer-unstable-v1.xml
	wayland-scanner client-header $< $@
vp.c: protocols/wlr-virtual-pointer-unstable-v1.xml
	wayland-scanner private-code $< $@

stone-input: stone-input.c stone-input.h vk.h vk.c vp.h vp.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ stone-input.c vk.c vp.c $(LDFLAGS) \
	  $$(pkg-config --cflags --libs wayland-client xkbcommon gio-unix-2.0)

install: all
	install -d $(DESTDIR)$(LIBDIR) $(DESTDIR)$(UNITDIR) \
	  $(DESTDIR)$(SHAREDIR)/bin $(DESTDIR)$(SHAREDIR)/share/applications
	install -m 755 stone-cast stone-input stone-audio stone-desktop stone-desktop-settings \
	  nested-run.sh $(DESTDIR)$(LIBDIR)/
	install -m 644 stonedesktop.py $(DESTDIR)$(LIBDIR)/
	install -m 644 dconf-profile $(DESTDIR)$(SHAREDIR)/
	install -d $(DESTDIR)$(PREFIX)/share/applications
	install -m 644 stone-desktop-settings.desktop $(DESTDIR)$(PREFIX)/share/applications/
	install -m 755 desktop/bin/stone-desktop-firefox desktop/bin/stone-desktop-chromium $(DESTDIR)$(SHAREDIR)/bin/
	install -m 644 desktop/share/applications/firefox.desktop desktop/share/applications/chromium.desktop \
	  $(DESTDIR)$(SHAREDIR)/share/applications/
	install -d $(DESTDIR)$(PREFIX)/share/gnome-shell/extensions/stone-desktop@stone-droidian
	install -m 644 desktop/extension/stone-desktop@stone-droidian/metadata.json \
	  desktop/extension/stone-desktop@stone-droidian/extension.js \
	  $(DESTDIR)$(PREFIX)/share/gnome-shell/extensions/stone-desktop@stone-droidian/
	install -d $(DESTDIR)$(SCHEMADIR)
	install -m 644 30_stone-desktop.gschema.override $(DESTDIR)$(SCHEMADIR)/
	install -m 644 systemd/stone-desktop.service systemd/stone-cast.service \
	  systemd/stone-input.service systemd/stone-audio.service \
	  systemd/stone-desktop-power-restore.service systemd/stone-desktop-im.service \
	  systemd/stone-desktop-env.service \
	  systemd/stone-desktop-door.socket systemd/stone-desktop-door@.service \
	  $(DESTDIR)$(UNITDIR)/
	install -d $(DESTDIR)$(UNITDIR)/default.target.wants $(DESTDIR)$(UNITDIR)/sockets.target.wants
	ln -sf ../stone-desktop-power-restore.service $(DESTDIR)$(UNITDIR)/default.target.wants/
	ln -sf ../stone-desktop-door.socket $(DESTDIR)$(UNITDIR)/sockets.target.wants/

clean:
	rm -f stone-cast stone-input stone-audio vk.h vk.c vp.h vp.c

.PHONY: all install clean
