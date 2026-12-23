# SQLite's command-line shell (public domain), from the official amalgamation.
SQLITE_VER  := 3550000
SQLITE_URL  := https://www.sqlite.org/2026/sqlite-amalgamation-$(SQLITE_VER).zip
SQLITE_HASH := sha3_256:d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214
SQLITE_DIR  := $(PORTS_OUT)/sqlite3
SQLITE_SRC  := $(SQLITE_DIR)/sqlite-amalgamation-$(SQLITE_VER)
SQLITE_DEFS := -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_WAL -DSQLITE_OMIT_LOAD_EXTENSION \
               -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_NOHAVE_SYSTEM \
               -D_WASI_EMULATED_SIGNAL -D_WASI_EMULATED_PROCESS_CLOCKS -D_WASI_EMULATED_GETPID

$(SQLITE_SRC)/sqlite3.c:
	tools/ports/fetch.sh $(SQLITE_URL) $(SQLITE_HASH) $(SQLITE_DIR)
	touch $@

$(PROGS_OUT)/sqlite3.wasm: $(SQLITE_SRC)/sqlite3.c ports/sqlite3/compat.c ports/sqlite3/compat.h $(WASI_DEPS) | $(WASI_READY)
	$(WASI_CC) $(WASI_CFLAGS) -w $(SQLITE_DEFS) -include ports/sqlite3/compat.h -I$(SQLITE_SRC) \
	    $(SQLITE_SRC)/sqlite3.c $(SQLITE_SRC)/shell.c ports/sqlite3/compat.c $(WASI_LIBS) \
	    -lwasi-emulated-signal -lwasi-emulated-process-clocks -lwasi-emulated-getpid -o $@

PORT_KXES += $(PROGS_OUT)/sqlite3.kxe
