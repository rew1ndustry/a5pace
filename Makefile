# libFLAC: FLACDIR is a source tree with include/; it is built once into build/flac.
PREFIX ?= $(HOME)
# without that folder, or with FLACDIR= (empty), the system's libflac-dev is used. it must be 1.4 or later: older ones have no 32 bit.
# sqlite: third_party/sqlite (run third_party/fetch.sh) if present, else the system libsqlite3-dev.
FLACDIR  ?= $(wildcard $(HOME)/arb/flac)
FLACLIB   = build/flac/src/libFLAC/libFLAC.a
CFLAGS   ?= -O2 -Wall -Wextra
# the compiler notes which headers each target was made from (a .d file beside it), and make reads them at the end of this file:
# header names need not be written in the rules
INC       = -Iinclude -Isrc -MMD -MP -MT $@

ifneq ($(FLACDIR),)
FLAC_CFLAGS = -I$(FLACDIR)/include
FLAC_LIBS   = $(FLACLIB) -lm -lpthread
FLAC_DEP    = $(FLACLIB)
else
ifneq ($(MAKECMDGOALS),clean)
ifneq ($(shell pkg-config --atleast-version=1.4 flac 2> /dev/null && echo ok),ok)
$(error no libFLAC 1.4 or later. On Debian 13 or later: apt install pkg-config libflac-dev. Otherwise get its source, and say make FLACDIR=/path/to/flac)
endif
endif
FLAC_CFLAGS = $(shell pkg-config --cflags flac)
FLAC_LIBS   = $(shell pkg-config --libs flac)
FLAC_DEP    =
endif

ifneq ($(wildcard third_party/sqlite/sqlite3.c),)
SQL_CFLAGS = -Ithird_party/sqlite
SQL_OBJ    = build/sqlite3.o
SQL_LIBS   = -lpthread -ldl -lm
else
SQL_CFLAGS =
SQL_OBJ    =
SQL_LIBS   = -lsqlite3
endif

# the codec, chosen at build time: flac (default) or raw. see include/codec.h
CODEC   ?= flac
ifeq ($(CODEC),flac)
CODEC_CFLAGS = $(FLAC_CFLAGS)
CODEC_DEP    = $(FLAC_DEP)
CODEC_LIBS   = $(FLAC_LIBS)
else
CODEC_CFLAGS =
CODEC_DEP    =
CODEC_LIBS   = -lm
endif

LIBOBJ = build/codec_$(CODEC).o build/aspjson.o build/aspdir.o build/takefile.o build/keeper.o build/scribe.o build/flacio.o build/sha256.o build/aspstore.o build/a5tick.o build/asptank.o build/aspchip.o build/aspengine.o build/reader.o build/clicklib.o build/gate.o build/gatesim.o build/sync.o build/settings.o build/aspcore.o build/asppeaks.o
# the library: everything a host needs, no main, no sockets, no audio device. see include/aspace.h
build/libaspace.a: $(LIBOBJ)
	@mkdir -p build
	ar rcs $@ $(LIBOBJ)
lib: build/libaspace.a
# a minimal host linked against the library alone: proves the library stands without the runner
bin/embed: examples/embed.c build/libaspace.a $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) $(CODEC_CFLAGS) -o $@ examples/embed.c build/libaspace.a $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

all: bin/embed bin/a5tream bin/a5tream-run.sh bin/a5tream-setup.sh bin/a5tream-echo.sh bin/a5line bin/streamcheck bin/a5web bin/a5create bin/a5click bin/a5export bin/a5import bin/a5recover bin/a5rebuild bin/a5peaks bin/a5tune bin/gateprobe bin/a5pace bin/a5control bin/a5hell bin/aspflac bin/aspstore bin/asptank bin/test_store bin/test_tank bin/test_sync bin/test_core bin/test_job bin/test_mix bin/test_gate bin/test_codec bin/test_takefile bin/test_keeper

$(FLACLIB):
	cmake -S $(FLACDIR) -B build/flac -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DWITH_OGG=OFF \
	  -DBUILD_CXXLIBS=OFF -DBUILD_PROGRAMS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF -DBUILD_DOCS=OFF \
	  -DINSTALL_MANPAGES=OFF > /dev/null
	cmake --build build/flac -j > /dev/null

src/schema_sql.h: tools/schema.sql
	awk 'BEGIN{print "static const char *SCHEMA_SQL ="} {gsub(/\\/,"\\\\");gsub(/"/,"\\\"");print "\"" $$0 "\\n\""} END{print ";"}' $< > $@

build/sqlite3.o: third_party/sqlite/sqlite3.c
	@mkdir -p build
	$(CC) -O2 -DSQLITE_THREADSAFE=1 -c -o $@ $<

# changing CODEC makes a new stamp, which rebuilds the codec, which relinks everything that uses it
CODEC_STAMP = build/codec.$(CODEC).stamp
$(CODEC_STAMP):
	@mkdir -p build
	@rm -f build/codec.*.stamp
	@touch $@
build/codec_$(CODEC).o: src/codec_$(CODEC).c $(CODEC_DEP) $(CODEC_STAMP)
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) $(CODEC_CFLAGS) -c -o $@ $<
build/keeper.o: src/keeper.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -c -o $@ $<
build/reader.o: src/reader.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/scribe.o: src/scribe.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/takefile.o: src/takefile.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
bin/test_takefile: tests/test_takefile.c build/takefile.o build/codec_$(CODEC).o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ $< build/takefile.o build/codec_$(CODEC).o $(CODEC_LIBS)
bin/test_keeper: tests/test_keeper.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/test_codec: tests/test_codec.c build/codec_$(CODEC).o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ $< build/codec_$(CODEC).o $(CODEC_LIBS)

build/flacio.o: src/flacio.c $(FLAC_DEP)
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) $(FLAC_CFLAGS) -c -o $@ $<
build/sha256.o: src/sha256.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
# the gate is mostly single precision fft: on a cortex-a8 (the cubieboard) the vfp is slow and neon is not used for floats
# unless told it may reassociate; that is 2.5 times faster there. other machines are left alone.
ifneq ($(filter armv7%,$(shell uname -m)),)
GATE_CFLAGS = -O3 -mfpu=neon -funsafe-math-optimizations -fno-math-errno
endif
build/gate.o: src/gate.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(GATE_CFLAGS) $(INC) -c -o $@ $<
build/aspjson.o: src/aspjson.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/aspdir.o: src/aspdir.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/asppeaks.o: src/asppeaks.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/settings.o: src/settings.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/aspcore.o: src/aspcore.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/sync.o: src/sync.c
	@mkdir -p build
	$(CC) $(CFLAGS) -Wno-misleading-indentation -Wno-sign-compare $(INC) -c -o $@ $<
build/aspchip.o: src/aspchip.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/a5tick.o: src/a5tick.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/asptank.o: src/asptank.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/aspengine.o: src/aspengine.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/aspstore.o: src/aspstore.c src/schema_sql.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -c -o $@ $<

# what several programs share and the library does not need
SHARED = build/ctlclient.o build/ctlsrv.o build/a5term.o build/a5map.o build/a5mixer.o
$(SHARED): build/%.o: src/%.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<

bin/aspflac: src/aspflac.c $(LIBOBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(FLAC_CFLAGS) -o $@ $< build/flacio.o $(FLAC_LIBS)
bin/aspstore: src/aspstore_cli.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/test_store: tests/test_store.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

bin/asptank: src/asptank_cli.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/test_helpers: tests/test_helpers.c build/aspjson.o build/aspdir.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_helpers.c build/aspjson.o build/aspdir.o
bin/test_chip: tests/test_chip.c build/aspchip.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_chip.c build/aspchip.o
bin/test_tank: tests/test_tank.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

bin/test_tick: tests/test_tick.c build/a5tick.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_tick.c build/a5tick.o -lm

bin/test_sync: tests/test_sync.c build/sync.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ $< build/sync.o -lm

bin/test_core: tests/test_core.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

bin/test_job: tests/test_job.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

bin/test_mix: tests/test_mix.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) -Wno-parentheses $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

bin/test_golden: tests/test_golden.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

bin/test_faults: tests/test_faults.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)

bin/a5pace: src/aspace_main.c build/ctlsrv.o $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) -Wno-unused-function $(INC) $(SQL_CFLAGS) -o $@ src/aspace_main.c build/ctlsrv.o $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/tickbench: tools/tickbench.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/gateprobe: tools/gateprobe.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
build/gatesim.o: src/gatesim.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
build/clicklib.o: src/clicklib.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
bin/a5create: src/a5create.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5click: src/a5click.c build/ctlclient.o $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ src/a5click.c build/ctlclient.o $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5import: src/a5import.c build/ctlclient.o $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ src/a5import.c build/ctlclient.o $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5peaks: src/a5peaks.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ src/a5peaks.c $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5recover: src/a5recover.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ src/a5recover.c $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5rebuild: src/a5rebuild.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ src/a5rebuild.c $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5export: src/a5export.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(SQL_CFLAGS) -o $@ src/a5export.c $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5tune: src/a5tune.c $(LIBOBJ) $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) -Wno-unused-function $(INC) $(SQL_CFLAGS) -o $@ $< $(LIBOBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/a5control: src/a5control.c build/ctlclient.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ src/a5control.c build/ctlclient.o
# the portable audio edge: needs SDL2 (libsdl2-dev), so it is not in `all`; `make bin/a5sdl`
bin/a5sdl: src/a5sdl.c build/ctlclient.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) $(shell pkg-config --cflags sdl2) -o $@ src/a5sdl.c build/ctlclient.o $(shell pkg-config --libs sdl2) -lpthread
bin/a5web: src/a5web.c build/ctlclient.o build/a5mixer.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ src/a5web.c build/ctlclient.o build/a5mixer.o
bin/a5hell: src/a5hell.c build/a5term.o build/a5map.o build/a5mixer.o build/ctlclient.o build/aspjson.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ src/a5hell.c build/a5term.o build/a5map.o build/a5mixer.o build/ctlclient.o build/aspjson.o

# live sound over the network (docs/A5TREAM.md). the parts that decide are apart from the sockets, so tests can drive them
STREAM = build/a5ear.o build/a5say.o build/a5pack.o build/a5seal.o build/a5chunk.o build/a5rate.o build/a5jit.o build/a5keep.o build/a5show.o
build/a5ear.o build/a5say.o build/a5fill.o build/a5both.o build/a5pack.o build/a5seal.o build/a5chunk.o build/a5rate.o build/a5jit.o build/a5meet.o build/a5net.o build/a5keep.o build/a5show.o: build/%.o: src/%.c
	@mkdir -p build
	$(CC) $(CFLAGS) $(INC) -c -o $@ $<
# a5tream stands alone: no database, so that a machine that only listens needs little
STREAM_BASE = build/codec_$(CODEC).o build/aspchip.o build/sha256.o
bin/a5tream: src/a5tream.c build/a5both.o build/a5fill.o build/a5net.o build/a5meet.o build/ctlsrv.o $(STREAM) $(STREAM_BASE)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ src/a5tream.c build/a5both.o build/a5fill.o build/a5net.o build/a5meet.o build/ctlsrv.o $(STREAM) $(STREAM_BASE) $(FLAC_LIBS) -lpthread
# only that: build it, prove it on this machine, put it in place
# the scripts that run a5tream by name, beside the program as when installed
bin/a5tream-%.sh: tools/a5tream-%.sh
	@mkdir -p bin
	install -m 755 $< $@

SCRIPTS = bin/a5tream-run.sh bin/a5tream-setup.sh bin/a5tream-echo.sh
a5tream: bin/a5tream bin/a5control $(SCRIPTS)
check-a5tream: bin/a5tream bin/a5control $(SCRIPTS) bin/a5line bin/streamcheck
	tests/test_launch.sh
	tests/test_tream.sh
	tests/test_duplex.sh
install-a5tream: bin/a5tream bin/a5control $(SCRIPTS)
	@mkdir -p $(PREFIX)/bin
	install -m 755 bin/a5tream bin/a5control $(SCRIPTS) $(PREFIX)/bin/
	@echo "installed a5tream and a5control in $(PREFIX)/bin"
bin/test_stream: tests/test_stream.c $(STREAM) build/libaspace.a $(SQL_OBJ)
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_stream.c $(STREAM) build/libaspace.a $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
bin/test_pack: tests/test_pack.c build/a5pack.o build/codec_$(CODEC).o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_pack.c build/a5pack.o build/codec_$(CODEC).o $(FLAC_LIBS)
bin/test_both: tests/test_both.c build/a5ear.o build/a5say.o build/a5pack.o build/codec_$(CODEC).o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_both.c build/a5ear.o build/a5say.o build/a5pack.o build/codec_$(CODEC).o $(FLAC_LIBS)
# levels, and the line on the terminal
bin/test_show: tests/test_show.c build/a5show.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_show.c build/a5show.o
# the store of what was said and heard
bin/test_keep: tests/test_keep.c build/a5keep.o build/aspchip.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_keep.c build/a5keep.o build/aspchip.o -lpthread
# a bad line in a box, and a sound that can be checked: for testing only
bin/a5line: tools/a5line.c build/a5meet.o build/a5seal.o build/sha256.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tools/a5line.c build/a5meet.o build/a5seal.o build/sha256.o -lpthread
bin/streamcheck: tools/streamcheck.c
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ tools/streamcheck.c

bin/test_mixparse: tests/test_mixparse.c build/a5mixer.o build/ctlclient.o
	$(CC) $(CFLAGS) $(INC) -o $@ tests/test_mixparse.c build/a5mixer.o build/ctlclient.o

bin/test_gate: tests/test_gate.c build/gate.o
	@mkdir -p bin
	$(CC) $(CFLAGS) $(INC) -o $@ $< build/gate.o -lm

# the tests, several at once (tests/run.sh; JOBS=1 for one at a time). each makes its own artist, not yours
UNIT = test_helpers test_chip test_codec test_takefile test_keeper test_job test_faults test_golden test_mixparse test_gate test_mix \
       test_store test_tank test_tick test_sync test_core test_stream test_pack test_keep test_both test_show
ENDS = test_cal.sh test_runner.sh test_sdl.sh test_recover.sh test_start.sh test_export.sh test_import.sh test_web.sh \
       test_click.sh test_tream.sh test_duplex.sh test_launch.sh test_embed.sh test_pure.sh test_rebuild.sh test_ur22c.py
test: all $(UNIT:%=bin/%)
	tests/run.sh $(ENDS:%=tests/%) $(UNIT:%=bin/%)

# the unit tests again, built to stop at a bad memory access or undefined arithmetic. test_faults drops a running core on purpose
# (as a kill does), so what that leaves behind is not looked for there
SAN      = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined
SAN_OBJ  = $(LIBOBJ:build/%=build/san/%) $(STREAM:build/%=build/san/%)
SAN_UNIT = $(filter-out test_mixparse test_faults,$(UNIT))
build/san/%.o: src/%.c src/schema_sql.h $(FLAC_DEP)
	@mkdir -p build/san
	$(CC) $(CFLAGS) $(SAN) $(INC) $(SQL_CFLAGS) $(CODEC_CFLAGS) $(FLAC_CFLAGS) -w -c -o $@ $<
bin/san/%: tests/%.c $(SAN_OBJ) $(SQL_OBJ)
	@mkdir -p bin/san
	$(CC) $(CFLAGS) $(SAN) $(INC) $(SQL_CFLAGS) -w -o $@ $< $(SAN_OBJ) $(SQL_OBJ) $(FLAC_LIBS) $(SQL_LIBS)
check-san: $(SAN_UNIT:%=bin/san/%) bin/san/test_faults
	tests/run.sh $(SAN_UNIT:%=bin/san/%)
	ASAN_OPTIONS=detect_leaks=0 tests/run.sh bin/san/test_faults

gate-diff:
	tests/gate_diff.sh $(FILES)
install: bin/a5tream bin/a5web bin/a5pace bin/a5control bin/a5hell bin/a5tune bin/a5create bin/a5click bin/a5export bin/a5import bin/a5recover bin/a5rebuild bin/a5peaks bin/aspflac bin/a5tream-run.sh bin/a5tream-setup.sh bin/a5tream-echo.sh
	@mkdir -p $(PREFIX)/bin
	install -m 755 bin/a5pace bin/a5control bin/a5hell bin/a5web bin/a5tream $(PREFIX)/bin/
	@if [ -x bin/a5sdl ]; then install -m 755 bin/a5sdl $(PREFIX)/bin/; fi
	@mkdir -p $(PREFIX)/etc/a5web
	install -m 644 web/index.html web/a5web.js $(PREFIX)/etc/a5web/
	install -m 755 tools/a5card tools/a5doctor tools/a5play tools/a5cal tools/a5start tools/a5live bin/a5tream-run.sh bin/a5tream-setup.sh bin/a5tream-echo.sh $(PREFIX)/bin/
	install -m 755 bin/a5tune bin/a5create bin/a5click bin/a5export bin/a5import bin/a5recover bin/a5rebuild bin/a5peaks $(PREFIX)/bin/
	install -m 755 bin/aspflac $(PREFIX)/bin/a5flac
	install -m 755 tools/ur22c tools/a5ur22c.a5p $(PREFIX)/bin/
	@mkdir -p $(PREFIX)/etc/a5ur22c
	install -m 644 share/ur22c-unknown.json $(PREFIX)/etc/a5ur22c/unknown.json
	@mkdir -p $(PREFIX)/share/applications
	sed 's|@BIN@|$(PREFIX)/bin|' share/a5ur22c.desktop > $(PREFIX)/share/applications/a5ur22c.desktop
	@mkdir -p $(PREFIX)/etc
	@[ -f $(PREFIX)/etc/a5hell.cfg ] || install -m 644 share/a5hell.cfg $(PREFIX)/etc/a5hell.cfg
	bin/a5pace profiles install
	@echo "installed a5pace a5tream a5control a5hell a5card a5doctor a5play a5cal a5start a5tune a5create a5click a5export a5import a5recover a5rebuild a5peaks a5flac ur22c a5ur22c.a5p in $(PREFIX)/bin"
clean:
	rm -rf bin build/san build/*.o build/*.d src/schema_sql.h
.PHONY: a5tream check-a5tream install-a5tream all lib test check-san clean gate-diff install

# a change to the rules makes everything again (and so do targets from before the .d files)
$(LIBOBJ) $(SHARED) bin/a5control bin/a5hell bin/a5web bin/a5sdl bin/test_chip bin/test_mixparse: Makefile
.SECONDARY: $(SAN_OBJ)
-include $(wildcard build/*.d build/san/*.d bin/*.d bin/san/*.d)
