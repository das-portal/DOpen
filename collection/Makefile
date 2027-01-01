CC ?= cc
CFLAGS ?= -O2 -g
PKGS = libxml-2.0 libarchive zlib
CPPFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS += $(shell pkg-config --libs $(PKGS))
WARN = -std=c11 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
all: whdget
whdget: src/main.c src/core.c src/core.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) src/main.c src/core.c -o $@ $(LDFLAGS) $(LDLIBS)
test: whdget
	python3 tests/test_core.py
clean:
	rm -f whdget whdget-gtk test-filters test-session test-layout test-prefs test-remote test-collection test-live-dat test-best test-cleanup test-snapshot test-management
.PHONY: all test clean

GUI_PKGS = gtk4 libcurl
whdget-gtk: src/gui.c src/hdf_session.c src/hdf_session.h src/management.c src/management.h src/core.c src/core.h src/best.c src/best.h src/cleanup.c src/cleanup.h src/filters.c src/filters.h src/layout.c src/layout.h src/prefs.c src/prefs.h src/state.c src/state.h src/remote.c src/remote.h src/publish.c src/publish.h
	$(CC) $(CPPFLAGS) $(shell pkg-config --cflags $(GUI_PKGS)) $(CFLAGS) $(WARN) src/gui.c src/hdf_session.c src/management.c src/core.c src/best.c src/cleanup.c src/filters.c src/layout.c src/prefs.c src/state.c src/remote.c src/publish.c -o $@ $(LDFLAGS) $(LDLIBS) $(shell pkg-config --libs $(GUI_PKGS))
gui: whdget-gtk
test-filters:
	$(CC) $(CFLAGS) $(WARN) -Isrc src/filters.c tests/test_filters.c -o test-filters
	./test-filters
.PHONY: gui test-filters
test-session: src/core.c src/core.h tests/test_session.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc src/core.c tests/test_session.c -o $@ $(LDFLAGS) $(LDLIBS)
	./test-session
.PHONY: test-session

test-layout:
	$(CC) $(CFLAGS) $(WARN) -Isrc src/layout.c src/filters.c tests/test_layout.c -o test-layout
	./test-layout
test-prefs:
	$(CC) $(CFLAGS) $(WARN) $(shell pkg-config --cflags glib-2.0) -Isrc src/prefs.c src/layout.c src/filters.c tests/test_prefs.c -o test-prefs $(shell pkg-config --libs glib-2.0)
	./test-prefs
.PHONY: test-layout test-prefs

test-remote:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(shell pkg-config --cflags libcurl) -Isrc src/core.c src/layout.c src/filters.c src/remote.c src/publish.c tests/test_remote.c -o $@ $(LDLIBS) $(shell pkg-config --libs libcurl)
	python3 tests/test_remote.py
.PHONY: test-remote
test-collection:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc src/core.c src/layout.c src/filters.c src/publish.c tests/test_collection.c -o $@ $(LDLIBS)
	./test-collection
.PHONY: test-collection

# Explicit metadata-only integration test; never downloads game archives.
test-live-dat:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(shell pkg-config --cflags libcurl) -Isrc src/core.c src/layout.c src/filters.c src/remote.c src/publish.c tests/test_live_dat.c -o test-live-dat $(LDLIBS) $(shell pkg-config --libs libcurl)
	./test-live-dat
.PHONY: test-live-dat

test-best:
	$(CC) $(CFLAGS) $(WARN) -Isrc src/best.c tests/test_best.c -o test-best
	./test-best
.PHONY: test-best

test-cleanup:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc src/core.c src/best.c src/cleanup.c src/publish.c src/layout.c src/filters.c tests/test_cleanup.c -o $@ $(LDLIBS)
	./test-cleanup
.PHONY: test-cleanup

test-snapshot:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc src/core.c tests/test_snapshot.c -o $@ $(LDLIBS)
	./test-snapshot
.PHONY: test-snapshot

test-management:
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Isrc src/core.c src/best.c src/cleanup.c src/publish.c src/layout.c src/filters.c src/management.c tests/test_management.c -o $@ $(LDLIBS)
	./test-management
.PHONY: test-management

# Private pinned drive export tools. Never replace system AmiDisk/DOpen tools.
drive-tools: whdget-drive-copy
	$(MAKE) -C vendor/libpfs3 pfs3tool pfs3rw fusepfs3 extras/pfs3check-0.15.0/build/pfs3check
whdget-drive-copy: src/drive_copy.c src/core.c src/publish.c src/layout.c src/filters.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $^ -o $@ $(LDFLAGS) $(LDLIBS)
.PHONY: drive-tools

whdget.so: src/gui.c src/hdf_session.c src/management.c src/core.c src/best.c src/cleanup.c src/filters.c src/layout.c src/prefs.c src/state.c src/remote.c src/publish.c
	$(CC) $(CPPFLAGS) $(shell pkg-config --cflags $(GUI_PKGS) gmodule-2.0) $(CFLAGS) $(WARN) -DDOPEN_COMPONENT -fPIC -shared $^ -o $@ $(LDFLAGS) $(LDLIBS) $(shell pkg-config --libs $(GUI_PKGS) gmodule-2.0)
