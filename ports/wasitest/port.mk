# wasitest: Kestrel's WASI layer checked from a standard C program (in-tree).
$(PROGS_OUT)/wasitest.wasm: ports/wasitest/wasitest.c $(WASI_DEPS) | $(WASI_READY)
	$(WASI_CC) $(WASI_CFLAGS) -Wall -Wextra -Werror ports/wasitest/wasitest.c $(WASI_LIBS) -lm -o $@

PORT_KXES += $(PROGS_OUT)/wasitest.kxe
