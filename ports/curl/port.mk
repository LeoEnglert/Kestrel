# curl (curl license, MIT-like) with mbedTLS: HTTP(S), FTP(S), WebSockets.
# Certificates: the Mozilla CA bundle as curl.se publishes it, installed as
# /system/config/ca-certificates.crt.
CURL_VER   := 8.24.0
CURL_URL   := https://curl.se/download/curl-$(CURL_VER).tar.gz
CURL_HASH  := sha256:879678355aba249bff88332d297dae28c606dbd435720faa52d166c2abf15ef4
CACERT     := cacert-2026-12-03.pem
CACERT_URL := https://curl.se/ca/$(CACERT)
CACERT_HASH := sha256:e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12
CURL_DIR   := $(PORTS_OUT)/curl
CURL_SRC   := $(CURL_DIR)/curl-$(CURL_VER)
CURL_BUILD := $(CURL_DIR)/build
CURL_MBEDTLS := $(PORTS_OUT)/mbedtls/prefix
CURL_SYSLIBS := -L$(CURDIR)/$(dir $(WASI_KLIB)) -lkestrel-wasi -Wl,--allow-undefined-file=$(CURDIR)/$(WASI_SYMS) -lwasi-emulated-signal -lwasi-emulated-process-clocks -lwasi-emulated-getpid

$(CURL_SRC)/configure:
	tools/ports/fetch.sh $(CURL_URL) $(CURL_HASH) $(CURL_DIR)
	touch $@

$(PROGS_OUT)/config/ca-certificates.crt:
	tools/ports/fetch.sh $(CACERT_URL) $(CACERT_HASH) $(PORTS_OUT)/cacert
	@mkdir -p $(@D)
	cp $(PORTS_OUT)/cacert/dl/$(CACERT) $@

# configure once (a compiler wrapper: configure wants one command)
$(CURL_BUILD)/Makefile: $(CURL_SRC)/configure $(CURL_MBEDTLS)/lib/libmbedcrypto.a $(WASI_DEPS) ports/curl/port.mk
	rm -rf $(CURL_BUILD) && mkdir -p $(CURL_BUILD)
	printf '#!/bin/sh\nexec %s "$$@"\n' '$(subst build/,$(CURDIR)/build/,$(WASI_CC)) -isystem $(CURDIR)/sdk/wasi/include' > $(CURL_BUILD)/cc.sh
	chmod +x $(CURL_BUILD)/cc.sh
	cd $(CURL_BUILD) && $(CURDIR)/$(CURL_SRC)/configure --host=wasm32-unknown-wasi CC=$(CURDIR)/$(CURL_BUILD)/cc.sh \
	    AR=$(WASM_AR) CFLAGS="-O2 -g0" LDFLAGS="-Wl,-z,stack-size=1048576" LIBS="$(CURL_SYSLIBS)" \
	    CPPFLAGS="-D_WASI_EMULATED_SIGNAL -D_WASI_EMULATED_PROCESS_CLOCKS -D_WASI_EMULATED_GETPID $(MBEDTLS_DEFS)" \
	    --with-mbedtls=$(CURDIR)/$(CURL_MBEDTLS) --disable-shared --enable-static --disable-threaded-resolver \
	    --without-libpsl --without-zlib --without-brotli --without-zstd --without-libidn2 --without-nghttp2 \
	    --without-libssh2 --disable-ldap --disable-ldaps --disable-rtsp --disable-dict --disable-telnet \
	    --disable-tftp --disable-pop3 --disable-imap --disable-smtp --disable-gopher --disable-mqtt --disable-smb \
	    --disable-ntlm --disable-unix-sockets --disable-socketpair --disable-ipv6 --disable-manual --disable-docs \
	    --with-ca-bundle=/system/config/ca-certificates.crt --without-ca-path > configure.log 2>&1 \
	    || { tail -30 configure.log; exit 1; }

# the startup object only at the program's link (libtool refuses objects in LIBS)
$(PROGS_OUT)/curl.wasm: $(CURL_BUILD)/Makefile
	$(MAKE) -s -C $(CURL_BUILD)/lib
	$(MAKE) -s -C $(CURL_BUILD)/src LIBS="-Wl,$(CURDIR)/$(WASI_CRT) $(CURL_SYSLIBS)"
	cp $(CURL_BUILD)/src/curl $@

PORT_KXES  += $(PROGS_OUT)/curl.kxe
PORT_FILES += $(PROGS_OUT)/config/ca-certificates.crt
