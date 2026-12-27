# Kestrel OS build. See docs/process.md for conventions.
#   make            build the runtime (build/kestrel)
#   make test       build + run all unit tests
#   make test-asan  same, with AddressSanitizer + UBSan
#   make run        start the hosted desktop
CC      ?= gcc
SAN     ?= 0
BUILD   ?= build

CFLAGS  := -std=gnu17 -Wall -Wextra -Werror -Wshadow -Wstrict-prototypes \
           -Wno-unused-parameter -g -D_GNU_SOURCE -Iruntime -I. -MMD -MP
LDLIBS  := -ldl -lpthread -lm

ifeq ($(SAN),1)
  BUILD  := build-asan
  CFLAGS += -O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined
  LDFLAGS += -fsanitize=address,undefined
else
  CFLAGS += -O2
endif

# Every .c/.S under these dirs is library code, except files named main.c.
LIB_DIRS := runtime verifier isolator
LIB_SRCS := $(shell find $(LIB_DIRS) \( -name '*.c' -o -name '*.S' \) ! -name main.c 2>/dev/null | sort)
LIB_OBJS := $(patsubst %,$(BUILD)/obj/%.o,$(LIB_SRCS))
LIB      := $(BUILD)/libkestrel.a

TEST_SRCS := $(shell find tests -name 'test_*.c' 2>/dev/null | sort)
TEST_BINS := $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_SRCS))

all: $(BUILD)/kestrel programs

# ---- Kestrel programs (C -> wasm32 -> isolator -> .kxe; docs/spec/sdk.md) ----
# Every folder programs/NAME/ is one program; it is built to
# build/programs/NAME.kxe and installed into /system/programs.
WASM_CC    ?= clang
WASM_AR    ?= $(shell command -v llvm-ar || command -v llvm-ar-21 || echo llvm-ar)
PROGS_OUT  := build/programs
SDK_CFLAGS := --target=wasm32 -mcpu=mvp -O2 -g0 -nostdlib -ffreestanding -Isdk/include \
              -Wall -Wextra -Werror -Wno-unused-parameter -MMD -MP
SDK_LDFLAGS := -Wl,--no-entry -Wl,--export=main -Wl,-z,stack-size=262144 -Wl,--gc-sections
LIBC_SRCS  := $(wildcard sdk/libc/*.c)
LIBC_OBJS  := $(patsubst sdk/libc/%.c,$(PROGS_OUT)/obj/libc/%.o,$(LIBC_SRCS))
LIBC       := $(PROGS_OUT)/libc.a
# programs/NAME/native: built by kestrel-cc (verified machine code, its C
# library, the GPU's libkgl), once its toolchain is there (tools/kcc/build-libc.sh)
NATIVE_NAMES := $(notdir $(patsubst %/native,%,$(wildcard programs/*/native)))
KCC_READY  := $(wildcard build/kcc/sysroot/lib/wasm32-wasip1-threads/libc.a)
PROG_NAMES := $(filter-out $(NATIVE_NAMES),$(notdir $(wildcard programs/*)))
PROG_KXES  := $(patsubst %,$(PROGS_OUT)/%.kxe,$(PROG_NAMES)) \
              $(if $(KCC_READY),$(patsubst %,$(PROGS_OUT)/%.kxe,$(NATIVE_NAMES)))
K3D_SRCS   := sdk/k3d/k3d.c sdk/k3d/k3d.h sdk/k3d/k3d_font.h ports/stb/stb_image.h
KGL_SRCS   := sdk/gl/kgl.c sdk/gl/kgl_gen.inc sdk/gl/kgl_ops.h sdk/gl/kgl_count.h sdk/gl/include/kestrel_gl.h

define NATIVE_RULE
# programs/NAME/native may name libraries: k3d (sdk/k3d, the 3D library)
$(PROGS_OUT)/$(1).kxe: $(wildcard programs/$(1)/*.c) programs/$(1)/native $(KGL_SRCS) tools/kcc/kcc.py tools/kcc/krewrite.py \
		$(if $(findstring k3d,$(shell cat programs/$(1)/native)),$(K3D_SRCS))
	@mkdir -p $$(@D)
	tools/kcc/kcc -O2 -Isdk/gl/include -Isdk/gl -idirafter sdk/include $(wildcard programs/$(1)/*.c) sdk/gl/kgl.c \
		$(if $(findstring k3d,$(shell cat programs/$(1)/native)),-Isdk/k3d sdk/k3d/k3d.c -lm) -o $$@
endef
$(foreach p,$(NATIVE_NAMES),$(eval $(call NATIVE_RULE,$(p))))
ISO        := build/kestrel-iso

$(PROGS_OUT)/obj/libc/%.o: sdk/libc/%.c
	@mkdir -p $(@D)
	$(WASM_CC) $(SDK_CFLAGS) -fno-builtin -c $< -o $@

$(LIBC): $(LIBC_OBJS)
	rm -f $@ && $(WASM_AR) rcs $@ $^

$(PROGS_OUT)/obj/%.o: programs/%.c
	@mkdir -p $(@D)
	$(WASM_CC) $(SDK_CFLAGS) -c $< -o $@

# selftest exercises the wasm 2.0 instructions the isolator supports
$(PROGS_OUT)/obj/selftest/%.o: SDK_CFLAGS += -mbulk-memory -msign-ext -mnontrapping-fptoint

define PROGRAM_RULE
$(PROGS_OUT)/$(1).wasm: $(patsubst programs/%.c,$(PROGS_OUT)/obj/%.o,$(wildcard programs/$(1)/*.c)) $(LIBC)
	$$(WASM_CC) $$(SDK_CFLAGS) $$(SDK_LDFLAGS) $$^ -o $$@
endef
$(foreach p,$(PROG_NAMES),$(eval $(call PROGRAM_RULE,$(p))))

$(PROGS_OUT)/%.kxe: $(PROGS_OUT)/%.wasm $(ISO)
	$(ISO) -n $* -o $@ $<

build/kestrel-iso: build/obj/isolator/tool/main.c.o build/libkestrel.a
	$(CC) $^ -o $@ $(LDLIBS)

# ---- ports: third-party C programs on wasi-libc (docs/spec/ports.md) --------
# Every folder ports/NAME/ has a port.mk that fetches pinned sources, builds
# them against wasi-libc and adds the result to PORT_KXES. The toolchain comes
# from the Ubuntu packages wasi-libc + libclang-rt-NN-dev-wasm32 (installed
# or, without root, downloaded by tools/wasi/setup.sh). `make PORTS=0` skips.
PORTS      ?= 1
PORTS_OUT  := build/ports
WASI_DIR   := build/wasi
WASI_READY := $(WASI_DIR)/.ready
WASI_CC     = $(WASM_CC) --target=wasm32-wasi --sysroot=$(WASI_DIR)/sysroot -resource-dir $(WASI_DIR)/res \
              -isystem sdk/wasi/include -mllvm -enable-emscripten-sjlj
WASI_CFLAGS := -O2 -g0 -Wl,-z,stack-size=1048576
# the SDK's additions to wasi-libc: startup code (an object: always linked;
# as -Wl,FILE it passes libtool) and sockets/names (an archive: as needed).
# A port links $(WASI_LIBS) and depends on $(WASI_DEPS).
WASI_CRT   := $(PROGS_OUT)/obj/wasi/kestrel_crt.o
WASI_KLIB  := $(PROGS_OUT)/wasi/libkestrel-wasi.a
# setjmp/longjmp: the runtime serves every env.invoke_<sig> (WASI_SYMS).
WASI_SYMS  := $(PROGS_OUT)/wasi/invoke.syms
WASI_LIBS  := -Wl,$(WASI_CRT) $(WASI_KLIB) -lwasi-emulated-signal -Wl,--allow-undefined-file=$(WASI_SYMS)
WASI_DEPS  := $(WASI_CRT) $(WASI_KLIB) $(WASI_SYMS)
WASI_KSRCS := sdk/wasi/kestrel_net.c sdk/wasi/kestrel_sjlj.c sdk/wasi/kestrel_stdlib.c sdk/wasi/kestrel_proc.c sdk/wasi/kestrel_signal.c sdk/wasi/kestrel_users.c sdk/wasi/kestrel_ipc.c sdk/wasi/kestrel_intl.c sdk/wasi/kestrel_posix.c sdk/wasi/kestrel_wrap.c
# POSIX threads (KST-194): wasi-libc's threads variant; images get a shared
# memory, and every thread is a task of the program. A port that uses
# pthreads compiles with $(WASI_CC_T) and links $(WASI_LIBS_T).
WASI_T_DIR   := $(WASI_DIR)/threads
WASI_T_READY := $(WASI_T_DIR)/.ready
WASI_CC_T     = $(WASM_CC) --target=wasm32-wasip1-threads -pthread --sysroot=$(WASI_T_DIR)/sysroot -resource-dir $(WASI_DIR)/res \
                -isystem sdk/wasi/include -mllvm -enable-emscripten-sjlj
WASI_T_CRT   := $(PROGS_OUT)/obj/wasi-t/kestrel_crt.o
WASI_T_KLIB  := $(PROGS_OUT)/wasi/libkestrel-wasi-threads.a
WASI_LIBS_T  := -Wl,$(WASI_T_CRT) $(WASI_T_KLIB) -lwasi-emulated-signal -Wl,--allow-undefined-file=$(WASI_SYMS) -Wl,--max-memory=1073741824
WASI_DEPS_T  := $(WASI_T_CRT) $(WASI_T_KLIB) $(WASI_SYMS)
PORT_KXES  :=
PORT_FILES :=

$(WASI_READY): tools/wasi/setup.sh
	rm -f $@ && tools/wasi/setup.sh $(WASI_DIR)


$(PROGS_OUT)/obj/wasi/%.o: sdk/wasi/%.c $(wildcard sdk/wasi/include/*.h sdk/wasi/include/*/*.h) | $(WASI_READY)
	@mkdir -p $(@D)
	$(WASI_CC) -O2 -Wall -Wextra -Werror -c $< -o $@

$(WASI_T_READY): tools/wasi/threads.sh | $(WASI_READY)
	rm -f $@ && tools/wasi/threads.sh $(WASI_T_DIR)

$(PROGS_OUT)/obj/wasi-t/%.o: sdk/wasi/%.c $(wildcard sdk/wasi/include/*.h sdk/wasi/include/*/*.h) | $(WASI_T_READY)
	@mkdir -p $(@D)
	$(WASI_CC_T) -O2 -Wall -Wextra -Werror -c $< -o $@

$(WASI_T_KLIB): $(patsubst sdk/wasi/%.c,$(PROGS_OUT)/obj/wasi-t/%.o,$(WASI_KSRCS))
	@mkdir -p $(@D)
	rm -f $@ && $(WASM_AR) rcs $@ $^

$(WASI_SYMS): tools/wasi/invoke-syms.py
	@mkdir -p $(dir $@)
	python3 $< > $@

$(WASI_KLIB): $(patsubst sdk/wasi/%.c,$(PROGS_OUT)/obj/wasi/%.o,$(WASI_KSRCS))
	@mkdir -p $(@D)
	rm -f $@ && $(WASM_AR) rcs $@ $^

ifeq ($(PORTS),1)
include $(wildcard ports/*/port.mk)
endif

# /system/config defaults: Start menu, startup programs (KST-161)
CONFIG_FILES := $(patsubst config/%,$(PROGS_OUT)/config/%,$(wildcard config/*))
$(PROGS_OUT)/config/%: config/%
	@mkdir -p $(@D)
	cp $< $@

# /system/lang: string tables, "English\tOther" lines (KST-56)
LANG_FILES := $(patsubst lang/%,$(PROGS_OUT)/lang/%,$(wildcard lang/*.txt))
$(PROGS_OUT)/lang/%: lang/%
	@mkdir -p $(@D)
	cp $< $@

programs: $(PROG_KXES) $(PORT_KXES) $(PORT_FILES) $(CONFIG_FILES) $(LANG_FILES)

$(BUILD)/obj/%.c.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/obj/%.S.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(LIB): $(LIB_OBJS)
	@mkdir -p $(dir $@)
	rm -f $@ && ar rcs $@ $^

$(BUILD)/kestrel: $(BUILD)/obj/runtime/main.c.o $(LIB)
	$(CC) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/tests/%: tests/%.c $(LIB) tests/ktest.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Itests $(LDFLAGS) $< $(LIB) -o $@ $(LDLIBS)

# a Kestrel program the shell tests start (see tests/shell/test_shell.c)
$(BUILD)/tests/shell/spawnmany.kxe: tests/shell/spawnmany.c $(LIBC) $(ISO)
	@mkdir -p $(dir $@)
	$(WASM_CC) $(SDK_CFLAGS) $(SDK_LDFLAGS) $< $(LIBC) -o $(BUILD)/tests/shell/spawnmany.wasm
	$(ISO) -n spawnmany -o $@ $(BUILD)/tests/shell/spawnmany.wasm
$(BUILD)/tests/shell/test_shell: $(BUILD)/tests/shell/spawnmany.kxe

# make bench (KST-60/61): micro benchmarks in Kestrel and on Linux, appended to bench/results.csv
$(BUILD)/kbench.kxe: tools/bench/kbench.c tools/kcc/kcc.py tools/kcc/krewrite.py
	tools/kcc/kcc -O2 -idirafter sdk/include $< -o $@
$(BUILD)/hog.kxe: tools/bench/hog.c tools/kcc/kcc.py tools/kcc/krewrite.py
	tools/kcc/kcc -O2 -idirafter sdk/include $< -o $@
$(BUILD)/linux-bench: tools/bench/linux.c
	$(CC) -O2 -pthread $< -o $@
.PHONY: bench
bench: $(BUILD)/kestrel $(BUILD)/kbench.kxe $(BUILD)/linux-bench $(BUILD)/tests/sched/test_sched_bench $(BUILD)/hog.kxe programs
	python3 tools/bench/run.py $(BUILD)/kestrel $(BUILD)/kbench.kxe $(BUILD)/linux-bench $(BUILD)/tests/sched/test_sched_bench $(BUILD)/hog.kxe
	python3 tools/bench/dashboard.py --check  # bench/dashboard.html; a Kestrel benchmark >5% slower fails (KST-66)

test: $(TEST_BINS) programs
	@rm -rf /tmp/kestrel-*test*-* # roots of earlier runs (each test makes /tmp/kestrel-NAME-PID)
	@fail=0; for t in $(TEST_BINS); do \
	  if $$t >/dev/null 2>$$t.log; then echo "PASS $$t"; else echo "FAIL $$t"; cat $$t.log; fail=1; fi; \
	done; exit $$fail

test-asan:
	$(MAKE) SAN=1 test

run: $(BUILD)/kestrel programs
	$(BUILD)/kestrel

# ---- Kestrel as its own OS (QEMU/KVM) -------------------------------------
# The runtime is linked statically: the VM disk has no Linux userland.
$(BUILD)/vm/kestrel: $(BUILD)/obj/runtime/main.c.o $(LIB)
	@mkdir -p $(@D)
	$(CC) -static $^ -o $@ $(LDLIBS) 2>&1 | grep -v -e load_api -e "statically linked applications" || true
	@test -x $@

$(BUILD)/vm/bzImage: tools/vm/kernel.config tools/vm/build-kernel.sh
	tools/vm/build-kernel.sh

kernel: $(BUILD)/vm/bzImage

# the GPU helper (E24), once Mesa is built (sh ports/gpu/build.sh build/gpu)
KGPU := $(if $(wildcard $(BUILD)/gpu/prefix/lib/libEGL.so),$(BUILD)/gpu/bin/kgpu)
$(BUILD)/gpu/bin/kgpu: ports/gpu/kgpu.c ports/gpu/kgpu_gen.inc ports/gpu/kgpu.sh sdk/gl/kgl_ops.h sdk/gl/kgl_count.h
	sh ports/gpu/kgpu.sh $(BUILD)/gpu

image: $(BUILD)/vm/kestrel programs $(KGPU)
	tools/vm/build-image.sh $(BUILD)/vm/kestrel

vm: kernel image
	tools/vm/run.sh

# ---- Kestrel in the web browser (KST-239): build/web/site for GitHub Pages ----
# make web; tools/web/serve.sh opens it here, tools/web/deploy.sh puts it on gh-pages
web: kernel image web-cc
	tools/web/build-web.sh

# ---- live USB (KST-176): tools/usb/build-usb.sh; sudo tools/usb/write.sh writes it ----
usb:
	tools/usb/build-usb.sh

board:
	python3 tools/board/render.py

clean:
	rm -rf build build-asan

.PHONY: programs all test test-asan run board clean kernel image vm usb web
-include $(shell find $(BUILD) $(PROGS_OUT) -path $(PORTS_OUT) -prune -o -path $(WASI_DIR) -prune -o -path $(BUILD)/debian -prune -o -path $(BUILD)/debian-native -prune -o -path $(BUILD)/kcc -prune -o -path $(BUILD)/tmp -prune -o -name '*.d' -type f -print 2>/dev/null)

# Feedback reports (KST-52): collect them from the hosted root and a plugged-in
# Kestrel stick into feedback/inbox/ and list them (tools/feedback/triage.py)
.PHONY: feedback
feedback:
	python3 tools/feedback/triage.py collect
	python3 tools/feedback/triage.py list
