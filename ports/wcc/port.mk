# wcc: xcc's C compiler for WebAssembly (MIT, github.com/tyfkda/xcc), the C
# compiler inside Kestrel (KST-29). Three parts:
#   - a host wcc (a build tool) compiles xcc's C library for programs,
#   - wcc.wasm, built by the WASI toolchain, is the compiler as a program,
#   - /system/sdk/c holds the headers, libraries and Kestrel's headers.
XCC_COMMIT := 465449dbfa2be73b8d9bd867f7c8b9af76d27438
XCC_URL    := https://github.com/tyfkda/xcc/archive/$(XCC_COMMIT).tar.gz
XCC_HASH   := sha256:2080feaf809c0203da90bc986b8a69ada86d66f6c4a65234555dd1fa890362b5
XCC_DIR    := $(PORTS_OUT)/xcc
XCC_SRC    := $(XCC_DIR)/xcc-$(XCC_COMMIT)
CC_SDK     := $(PROGS_OUT)/sdk/c

$(XCC_SRC)/.fetched:
	tools/ports/fetch.sh $(XCC_URL) $(XCC_HASH) $(XCC_DIR)
	sed -i 's|const char \*root = "/usr";|const char *root = "/system/sdk/c";|; s|char template\[\] = "/tmp/xcc-XXXXXX.o";|char template[512]; kestrel_tmpname(template, sizeof template);|' \
	    $(XCC_SRC)/src/wcc/wcc.c
	grep -q '"/system/sdk/c"' $(XCC_SRC)/src/wcc/wcc.c && grep -q kestrel_tmpname $(XCC_SRC)/src/wcc/wcc.c
	touch $@

# host wcc and the C library it builds (its libs step calls "llvm-ar")
$(XCC_SRC)/lib/wlibc.a: $(XCC_SRC)/.fetched
	mkdir -p $(XCC_DIR)/bin && ln -sf $(WASM_AR) $(XCC_DIR)/bin/llvm-ar
	PATH=$(CURDIR)/$(XCC_DIR)/bin:$$PATH $(MAKE) -s -C $(XCC_SRC) wcc CC="cc -include $(CURDIR)/ports/wcc/kestrel_wcc.h" -j8 >/dev/null

XCC_WCC_SRCS = $(wildcard $(XCC_SRC)/src/wcc/*.c) $(wildcard $(XCC_SRC)/src/cc/frontend/*.c) \
               $(XCC_SRC)/src/util/archive.c $(XCC_SRC)/src/util/util.c $(XCC_SRC)/src/util/table.c \
               $(XCC_SRC)/src/cpp/preprocessor.c $(XCC_SRC)/src/cpp/pp_parser.c $(XCC_SRC)/src/cpp/macro.c

$(PROGS_OUT)/wcc.wasm: $(XCC_SRC)/.fetched ports/wcc/kestrel_wcc.c ports/wcc/kestrel_wcc.h $(WASI_DEPS) | $(WASI_READY)
	$(WASI_CC) $(WASI_CFLAGS) -w -std=c11 -D_DEFAULT_SOURCE -DXCC_TARGET_ARCH=XCC_ARCH_WASM -DNDEBUG \
	    -I$(XCC_SRC)/src/util -I$(XCC_SRC)/src/cpp -I$(XCC_SRC)/src/cc/frontend \
	    -include ports/wcc/kestrel_wcc.h $(XCC_WCC_SRCS) ports/wcc/kestrel_wcc.c $(WASI_LIBS) -o $@

$(PROGS_OUT)/cc.wasm: ports/wcc/cc.c $(WASI_DEPS) | $(WASI_READY)
	$(WASI_CC) $(WASI_CFLAGS) -Wall -Wextra -Werror ports/wcc/cc.c $(WASI_LIBS) -o $@

# the SDK tree: xcc's headers and libraries, Kestrel's headers, examples
$(CC_SDK)/.done: $(XCC_SRC)/lib/wlibc.a sdk/include/ui.h sdk/include/kestrel_ui.h $(wildcard sdk/c/examples/*) sdk/c/doc/libc.txt
	rm -rf $(CC_SDK) $(PROGS_OUT)/sdk/examples && mkdir -p $(CC_SDK)/lib $(PROGS_OUT)/sdk/examples
	cp -r $(XCC_SRC)/include $(CC_SDK)/include
	cp $(XCC_SRC)/lib/wcrt0.a $(XCC_SRC)/lib/wlibc.a $(CC_SDK)/lib/
	cp sdk/include/ui.h sdk/include/kestrel_ui.h $(CC_SDK)/include/
	mkdir -p $(CC_SDK)/doc && cp sdk/c/doc/libc.txt $(CC_SDK)/doc/  # the IDE's descriptions (KST-234)
	cp sdk/c/examples/* $(PROGS_OUT)/sdk/examples/
	touch $@

# wcc is retired once GCC runs inside Kestrel (KST-173, ports/kcc): cc is then
# kestrel-cc; the SDK's library descriptions and examples stay (the IDE's)
PORT_KXES  += $(PROGS_OUT)/cc.kxe $(if $(KCC_NATIVE),,$(PROGS_OUT)/wcc.kxe)
PORT_FILES += $(CC_SDK)/.done

# The web version's cc (make web, KST-239): GCC is too big and too slow in the
# emulated PC, so its disk gets this cc and wcc, whatever cc the system itself
# has. (On a Mac, without this toolchain: tools/web/web-cc.sh.)
WEB_CC := build/web/cc
$(WEB_CC)/%.kxe: $(PROGS_OUT)/%.wasm $(ISO)
	@mkdir -p $(@D)
	$(ISO) -n $* -o $@ $<
# its own programs: the Web Browser, the 3D demos (KGL_WEB: their frames stay
# in the page) and kgpu, their graphics card
WEB_GL := -Isdk/gl/include -Isdk/gl -Isdk/k3d -Iports/stb -idirafter sdk/include -DKGL_WEB -w
WEB_WASM = $(ISO) -n $(basename $(@F)) -o $@ $(WEB_CC)/$(basename $(@F)).wasm && rm -f $(WEB_CC)/$(basename $(@F)).wasm
$(WEB_CC)/browser.kxe: tools/web/browser.c sdk/gl/kgl_ops.h $(WASI_DEPS) $(ISO) | $(WASI_READY)
	@mkdir -p $(@D)
	$(WASI_CC) $(WASI_CFLAGS) -idirafter sdk/include -Wall -Wextra -Werror $< $(WASI_LIBS) -o $(WEB_CC)/browser.wasm
	$(WEB_WASM)
$(WEB_CC)/cube.kxe: programs/cube/cube.c $(KGL_SRCS) $(WASI_DEPS) $(ISO) | $(WASI_READY)
	@mkdir -p $(@D)
	$(WASI_CC) $(WASI_CFLAGS) $(WEB_GL) $< sdk/gl/kgl.c $(WASI_LIBS) -o $(WEB_CC)/cube.wasm
	$(WEB_WASM)
$(WEB_CC)/k3d-demo.kxe: programs/k3d-demo/main.c $(K3D_SRCS) $(KGL_SRCS) $(WASI_DEPS) $(ISO) | $(WASI_READY)
	@mkdir -p $(@D)
	$(WASI_CC) $(WASI_CFLAGS) $(WEB_GL) $< sdk/k3d/k3d.c sdk/gl/kgl.c $(WASI_LIBS) -o $(WEB_CC)/k3d-demo.wasm
	$(WEB_WASM)
$(WEB_CC)/kgpu: tools/web/kgpu.c sdk/gl/kgl_ops.h
	@mkdir -p $(@D)
	$(CC) -static -O2 -s -Wall -Wextra -I. $< -o $@
web-cc: $(foreach p,cc wcc browser cube k3d-demo,$(WEB_CC)/$(p).kxe) $(WEB_CC)/kgpu $(CC_SDK)/.done
	rm -rf $(WEB_CC)/sdk && mkdir -p $(WEB_CC)/sdk
	cp -r $(CC_SDK) $(WEB_CC)/sdk/c && rm -f $(WEB_CC)/sdk/c/.done
	cp -r $(PROGS_OUT)/sdk/examples $(WEB_CC)/sdk/examples
.PHONY: web-cc
