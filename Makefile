CFLAGS ?= -O2 -Wall -Wextra
XDG := $(shell pkg-config --variable=pkgdatadir wayland-protocols)/stable/xdg-shell/xdg-shell.xml
WLR := wlr-layer-shell-unstable-v1.xml

quickSoundWave: quickSoundWave.c wlr-layer-shell-unstable-v1-client-protocol.h layer.c xdg.c
	$(CC) $(CFLAGS) -o $@ quickSoundWave.c layer.c xdg.c -lwayland-client

wlr-layer-shell-unstable-v1-client-protocol.h:
	wayland-scanner client-header $(WLR) $@
layer.c:
	wayland-scanner private-code $(WLR) $@
xdg.c:
	wayland-scanner private-code $(XDG) $@

install: quickSoundWave
	install -Dm755 quickSoundWave $(HOME)/.local/bin/quickSoundWave
	@mkdir -p $(HOME)/.config/quickSoundWave
	@test -f $(HOME)/.config/quickSoundWave/config.json || cp config.json $(HOME)/.config/quickSoundWave/

clean:
	rm -f quickSoundWave layer.c xdg.c *-client-protocol.h

clean_bin:
	rm -f quickSoundWave
