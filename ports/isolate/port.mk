# isolate: the isolator (isolator/, KST-23) as a program, so `cc` can turn
# WebAssembly into .kxe images inside Kestrel. Untrusted like every program:
# the loader verifies each image it produces before running it.
ISOLATE_SRCS := isolator/iso_emit.c isolator/iso_kxe.c isolator/iso_wasm.c isolator/wasm.c \
                isolator/wasm_validate.c isolator/tool/main.c

$(PROGS_OUT)/isolate.wasm: $(ISOLATE_SRCS) $(wildcard isolator/*.h) $(WASI_DEPS) | $(WASI_READY)
	$(WASI_CC) $(WASI_CFLAGS) -I. -DKESTREL_ISO_TOOL_NAME='"isolate"' $(ISOLATE_SRCS) $(WASI_LIBS) -o $@

PORT_KXES += $(PROGS_OUT)/isolate.kxe
