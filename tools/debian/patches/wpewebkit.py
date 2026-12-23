"""Kestrel changes to WPE WebKit's source, applied by recipes/wpewebkit.sh in
the fresh source tree. Each change names what it is for; every one must
apply (assert), so a new WebKit version shows what moved."""
import re


def edit(path, old, new, count=1):
    s = open(path).read()
    assert s.count(old) >= 1, f"{path}: {old!r} not found"
    open(path, "w").write(s.replace(old, new, count))


# Kestrel's choices are private options of the port (no JIT: the C loop
# interpreter; Skia on the CPU; no GPU, media, WebGL or sandbox)
edit("Source/cmake/OptionsWPE.cmake",
     "WEBKIT_OPTION_DEFAULT_PORT_VALUE(ENABLE_WEBXR PRIVATE ${ENABLE_EXPERIMENTAL_FEATURES})\n",
     """WEBKIT_OPTION_DEFAULT_PORT_VALUE(ENABLE_WEBXR PRIVATE ${ENABLE_EXPERIMENTAL_FEATURES})

# Kestrel (wasm32: verified programs, no JIT, no GPU)
""" + "".join(f"WEBKIT_OPTION_DEFAULT_PORT_VALUE({o} PRIVATE {v})\n" for o, v in [
         ("ENABLE_JIT", "OFF"), ("ENABLE_DFG_JIT", "OFF"), ("ENABLE_FTL_JIT", "OFF"), ("ENABLE_C_LOOP", "ON"),
         ("ENABLE_WEBASSEMBLY", "OFF"), ("ENABLE_SAMPLING_PROFILER", "OFF"), ("USE_SYSTEM_MALLOC", "ON"),
         ("ENABLE_GPU_PROCESS", "OFF"), ("ENABLE_WEBGL", "OFF"), ("ENABLE_VIDEO", "OFF"), ("ENABLE_WEB_AUDIO", "OFF"),
         ("ENABLE_MEDIA_STREAM", "OFF"), ("ENABLE_MEDIA_RECORDER", "OFF"), ("ENABLE_MEDIA_SESSION", "OFF"),
         ("ENABLE_WEB_CODECS", "OFF"), ("ENABLE_BUBBLEWRAP_SANDBOX", "OFF"), ("ENABLE_REMOTE_INSPECTOR", "OFF"),
         ("ENABLE_RESOURCE_USAGE", "OFF"), ("ENABLE_PERIODIC_MEMORY_MONITOR", "OFF"), ("ENABLE_THUNDER", "OFF"),
         ("ENABLE_OFFSCREEN_CANVAS", "OFF"), ("ENABLE_OFFSCREEN_CANVAS_IN_WORKERS", "OFF")]))

# double-conversion: wasm32 has IEEE double arithmetic
edit("Source/WTF/wtf/dtoa/utils.h", "    defined(__EMSCRIPTEN__)\n", "    defined(__EMSCRIPTEN__) || defined(__wasm__) || defined(__kestrel_native__)\n")

# Skia: no [[clang::musttail]] (Kestrel's code has no tail calls)
edit("Source/ThirdParty/skia/src/core/SkRasterPipeline.h", "!defined(__EMSCRIPTEN__) &&", "!defined(__EMSCRIPTEN__) && !defined(__wasm__) &&")

# skcms: no [[clang::musttail]] either
edit("Source/ThirdParty/skia/modules/skcms/src/skcms_internals.h",
     "&& !defined(__EMSCRIPTEN__) \\\n", "&& !defined(__EMSCRIPTEN__) && !defined(__wasm__) \\\n")

# OS(KESTREL): a Unix (the build passes __unix__) with its own platform hooks
edit("Source/WTF/wtf/PlatformOS.h", "/* OS(LINUX) - Linux */\n",
     "/* OS(KESTREL) - Kestrel (wasm32 programs) */\n#if defined(__wasi__)\n#define WTF_OS_KESTREL 1\n#endif\n\n/* OS(LINUX) - Linux */\n")

# the memory pressure handler: Kestrel's memory use is the program's linear memory
edit("Source/WTF/wtf/MemoryPressureHandler.h", "#if OS(LINUX) || OS(FREEBSD) || OS(QNX)\n",
     "#if OS(LINUX) || OS(FREEBSD) || OS(QNX) || OS(KESTREL)\n")
edit("Source/WTF/wtf/MemoryPressureHandler.h", "#if OS(LINUX) || OS(FREEBSD) || OS(HAIKU) || OS(QNX)\n",
     "#if OS(LINUX) || OS(FREEBSD) || OS(HAIKU) || OS(QNX) || OS(KESTREL)\n")
edit("Source/WTF/wtf/MemoryPressureHandler.cpp", "#if OS(LINUX) || OS(FREEBSD) || OS(HAIKU) || OS(QNX)\n",
     "#if OS(LINUX) || OS(FREEBSD) || OS(HAIKU) || OS(QNX) || OS(KESTREL)\n")
edit("Source/WTF/wtf/unix/MemoryPressureHandlerUnix.cpp",
     "#else\n#error \"Missing a platform specific way of determining the memory usage\"",
     "#elif OS(KESTREL) && defined(__kestrel_native__)\n    return reinterpret_cast<size_t>(sbrk(0)); /* natively: the heap's top in the window */\n"
     "#elif OS(KESTREL)\n    return static_cast<size_t>(__builtin_wasm_memory_size(0)) * 65536;\n"
     "#else\n#error \"Missing a platform specific way of determining the memory usage\"")

# the program's own path: Kestrel programs are found by name, not by file
edit("Source/WTF/wtf/glib/FileSystemGlib.cpp", "#elif OS(HURD)\nCString currentExecutablePath()",
     "#elif OS(HURD) || OS(KESTREL)\nCString currentExecutablePath()")

# Linux-only sources (/proc, real-time threads over D-Bus) stay out
edit("Source/WTF/wtf/PlatformWPE.cmake", "    linux/CurrentProcessMemoryStatus.cpp\n    linux/RealTimeThreads.cpp\n", "")
edit("Source/WTF/wtf/PlatformWPE.cmake", "list(APPEND WTF_PUBLIC_HEADERS",
     "if (CMAKE_SYSTEM_NAME MATCHES \"Linux\")\n    list(APPEND WTF_SOURCES linux/CurrentProcessMemoryStatus.cpp linux/RealTimeThreads.cpp)\nendif ()\n\nlist(APPEND WTF_PUBLIC_HEADERS")

# everything static (Kestrel has no shared libraries) and without PIC
edit("Source/cmake/OptionsWPE.cmake", "set(WebCore_LIBRARY_TYPE OBJECT)\n",
     "set(WebCore_LIBRARY_TYPE OBJECT)\nset(WebKit_LIBRARY_TYPE STATIC)\nset(CMAKE_POSITION_INDEPENDENT_CODE False)\n")
edit("Source/WebKit/WPEPlatform/CMakeLists.txt", "add_library(WPEPlatform-${WPE_API_VERSION} SHARED", "add_library(WPEPlatform-${WPE_API_VERSION} STATIC")
edit("Source/WebKit/PlatformWPE.cmake", "add_library(WPEInjectedBundle MODULE", "add_library(WPEInjectedBundle STATIC")

# wasm32: size_t and uintptr_t are unsigned long, not unsigned int (as on
# 32-bit Linux), so the overloads for both are needed, as on 64-bit; natively
# (kestrel-cc, __kestrel_native__) the types are those of 32-bit Linux
edit("Source/WTF/wtf/RawHex.h", "#if CPU(ADDRESS64) || OS(DARWIN) || OS(HAIKU)\n", "#if CPU(ADDRESS64) || OS(DARWIN) || OS(HAIKU) || (OS(KESTREL) && !defined(__kestrel_native__))\n")
edit("Source/JavaScriptCore/API/glib/JSCOptions.cpp", "#if CPU(ADDRESS64)\nstatic bool valueFromGValue(const GValue* gValue, unsigned& value)",
     "#if CPU(ADDRESS64) || (OS(KESTREL) && !defined(__kestrel_native__))\nstatic bool valueFromGValue(const GValue* gValue, unsigned& value)")

# the bytecode cache version: no ELF notes to read (the build id); the
# generic fallback applies
edit("Source/JavaScriptCore/runtime/JSCBytecodeCacheVersion.cpp", "#else\n#include <link.h>\n#endif", "#elif !OS(KESTREL)\n#include <link.h>\n#endif")
edit("Source/JavaScriptCore/runtime/JSCBytecodeCacheVersion.cpp", "#elif OS(UNIX) && !PLATFORM(PLAYSTATION)", "#elif OS(UNIX) && !PLATFORM(PLAYSTATION) && !OS(KESTREL)")
edit("Source/JavaScriptCore/API/glib/JSCOptions.cpp", "#if CPU(ADDRESS64)\nstatic JSCOptionType jscOptionsType(unsigned)",
     "#if CPU(ADDRESS64) || (OS(KESTREL) && !defined(__kestrel_native__))\nstatic JSCOptionType jscOptionsType(unsigned)")
for f in ["Source/JavaScriptCore/runtime/Options.cpp"]:
    edit(f, "#if CPU(ADDRESS64) || OS(DARWIN)\ntemplate<>\nstd::optional<OptionsStorage::Size>",
         "#if CPU(ADDRESS64) || OS(DARWIN) || (OS(KESTREL) && !defined(__kestrel_native__))\ntemplate<>\nstd::optional<OptionsStorage::Size>")

# libc++ does not bring <system_error> in on its own here
edit("Source/WebCore/contentextensions/ContentExtensionActions.h", "#include <wtf/JSONValues.h>\n",
     "#include <system_error>\n#include <wtf/JSONValues.h>\n")

# upstream nesting slip: the SVG font decoder's header sat inside sysprof's block
edit("Source/WebKit/WebProcess/wpe/WebProcessMainWPE.cpp",
     "#include <wtf/SystemTracing.h>\n#if USE(SKIA_OPENTYPE_SVG)\n#include <skia/modules/svg/SkSVGOpenTypeSVGDecoder.h>\n#endif\n#endif\n",
     "#include <wtf/SystemTracing.h>\n#endif\n#if USE(SKIA_OPENTYPE_SVG)\n#include <skia/modules/svg/SkSVGOpenTypeSVGDecoder.h>\n#endif\n")

# the internal libraries static too: CMake puts no OBJECT library into a
# static archive (they would be missing from the programs' links)
for lib in ["bmalloc", "WTF", "JavaScriptCore", "WebCore"]:
    edit("Source/cmake/OptionsWPE.cmake", f"set({lib}_LIBRARY_TYPE OBJECT)\n", f"set({lib}_LIBRARY_TYPE STATIC)\n")

# WebKit's xdgmime beside GIO's in one static program: two internal names
# that XDG_PREFIX leaves alone get WebKit's prefix
edit("Source/ThirdParty/xdgmime/CMakeLists.txt", "add_definitions(-DXDG_PREFIX=_wk_xdg)\n",
     "add_definitions(-DXDG_PREFIX=_wk_xdg -D_caches=_wk_xdg_caches -D_xdg_binary_or_text_fallback=_wk_xdg_binary_or_text_fallback)\n")

# randomness: Kestrel has no /dev/urandom; getentropy (WASI random_get)
edit("Source/WTF/wtf/RandomDevice.cpp", """RandomDevice::RandomDevice()
{
    int ret = 0;""", """RandomDevice::RandomDevice()
{
#if OS(KESTREL)
    m_fd = -1; // getentropy needs no descriptor
    return;
#endif
    int ret = 0;""")
edit("Source/WTF/wtf/RandomDevice.cpp", """RandomDevice::~RandomDevice()
{
    close(m_fd);""", """RandomDevice::~RandomDevice()
{
    if (m_fd >= 0)
        close(m_fd);""")
edit("Source/WTF/wtf/RandomDevice.cpp", """#elif OS(FUCHSIA)
    zx_cprng_draw(buffer.data(), buffer.size());
#elif OS(UNIX)""", """#elif OS(FUCHSIA)
    zx_cprng_draw(buffer.data(), buffer.size());
#elif OS(KESTREL)
    for (size_t done = 0; done < buffer.size();) {
        size_t n = std::min<size_t>(buffer.size() - done, 256); // getentropy's limit
        WTF_ALLOW_UNSAFE_BUFFER_USAGE_BEGIN
        RELEASE_ASSERT(!getentropy(buffer.data() + done, n));
        WTF_ALLOW_UNSAFE_BUFFER_USAGE_END
        done += n;
    }
#elif OS(UNIX)""")


def edit_all(path, old, new):
    s = open(path).read()
    assert old in s, f"{path}: {old!r} not found"
    open(path, "w").write(s.replace(old, new))


# ---- software drawing for WPE (Kestrel has no GL) ----
# Accelerated compositing needs GL (even its shared-memory output renders
# with GL first). Without it WebKit paints pages with Skia on the CPU into
# shared bitmaps (as WebKitGTK does with acceleration off); the UI process
# keeps them in a BackingStore and hands the whole image to the WPEView as a
# WPEBufferSHM, which Kestrel's platform copies into the window.
edit("Source/WebKit/UIProcess/wpe/WebPreferencesWPE.cpp", """    setAcceleratedCompositingEnabled(true);
    setForceCompositingMode(true);
    setThreadedScrollingEnabled(true);""", """#if OS(KESTREL)
    setAcceleratedCompositingEnabled(false);
    setForceCompositingMode(false);
    setThreadedScrollingEnabled(false);
#else
    setAcceleratedCompositingEnabled(true);
    setForceCompositingMode(true);
    setThreadedScrollingEnabled(true);
#endif""")
for f in ["Source/WebKit/UIProcess/BackingStore.h",
          "Source/WebKit/UIProcess/CoordinatedGraphics/DrawingAreaProxyCoordinatedGraphics.h",
          "Source/WebKit/UIProcess/CoordinatedGraphics/DrawingAreaProxyCoordinatedGraphics.cpp"]:
    edit_all(f, "#if !PLATFORM(WPE)\n", "#if !PLATFORM(WPE) || OS(KESTREL)\n")
edit("Source/WebKit/SourcesWPE.txt", "UIProcess/wpe/AcceleratedBackingStoreDMABuf.cpp",
     "UIProcess/wpe/AcceleratedBackingStoreDMABuf.cpp\nUIProcess/skia/BackingStoreSkia.cpp")
edit("Source/WebKit/UIProcess/BackingStore.h", "    void incorporateUpdate(UpdateInfo&&);\n",
     "    void incorporateUpdate(UpdateInfo&&);\n#if PLATFORM(WPE) && OS(KESTREL)\n"
     "    // the whole image to the view (WPEBufferSHM), the damage as rectangles\n"
     "    void present(struct _WPEView*, const WebCore::Region&);\n#endif\n")
edit("Source/WebKit/UIProcess/BackingStore.h", "namespace WebCore {\nclass IntRect;\n}",
     "namespace WebCore {\nclass IntRect;\nclass Region;\n}")
edit("Source/WebKit/UIProcess/skia/BackingStoreSkia.cpp", "#include <skia/core/SkCanvas.h>\n",
     "#include <skia/core/SkCanvas.h>\n#if PLATFORM(WPE) && OS(KESTREL)\n#include <WebCore/Region.h>\n#include <wpe/wpe-platform.h>\n#endif\n")
edit("Source/WebKit/UIProcess/skia/BackingStoreSkia.cpp", "void BackingStore::scroll(", """#if PLATFORM(WPE) && OS(KESTREL)
void BackingStore::present(WPEView* view, const WebCore::Region& damage)
{
    SkPixmap pixmap;
    if (!m_surface->peekPixels(&pixmap))
        return;
    // N32 premultiplied on little endian: B, G, R, A bytes = ARGB8888 words
    GBytes* bytes = g_bytes_new(pixmap.addr(), pixmap.computeByteSize());
    WPEBufferSHM* buffer = wpe_buffer_shm_new(view, pixmap.width(), pixmap.height(), WPE_PIXEL_FORMAT_ARGB8888, bytes, pixmap.rowBytes());
    g_bytes_unref(bytes);
    Vector<WPERectangle> rects;
    for (const auto& r : damage.rects()) {
        WebCore::IntRect s = r;
        s.scale(m_deviceScaleFactor);
        rects.append({ s.x(), s.y(), s.width(), s.height() });
    }
    GError* error = nullptr;
    if (!wpe_view_render_buffer(view, WPE_BUFFER(buffer), rects.data(), rects.size(), &error)) {
        g_warning("Kestrel: the view did not take the frame: %s", error ? error->message : "?");
        g_clear_error(&error);
    }
    g_object_unref(buffer);
}
#endif

void BackingStore::scroll(""")
edit("Source/WebKit/UIProcess/CoordinatedGraphics/DrawingAreaProxyCoordinatedGraphics.cpp",
     "    m_backingStore->incorporateUpdate(WTFMove(updateInfo));\n    page->setViewNeedsDisplay(damageRegion);\n",
     "    m_backingStore->incorporateUpdate(WTFMove(updateInfo));\n    page->setViewNeedsDisplay(damageRegion);\n"
     "#if PLATFORM(WPE) && OS(KESTREL)\n    if (auto* view = page->wpeView())\n        m_backingStore->present(view, damageRegion);\n#endif\n")

# helper programs (WPEWebProcess, WPENetworkProcess) are installed Kestrel
# programs: started by name, Kestrel finds and verifies them
edit("Source/WebKit/Shared/glib/ProcessExecutablePathGLib.cpp", """static String findWebKitProcess(const char* processName)
{
""", """static String findWebKitProcess(const char* processName)
{
#if OS(KESTREL)
    return String::fromLatin1(processName);
#endif
""")

# no EGL on Kestrel: the web process draws with Skia on the CPU and never
# needs a GL display (WebGL and GPU canvas stay off)
edit("Source/WebKit/WebProcess/glib/WebProcessGLib.cpp", """void WebProcess::initializePlatformDisplayIfNeeded() const
{
""", """void WebProcess::initializePlatformDisplayIfNeeded() const
{
#if OS(KESTREL)
    return;
#endif
""")

# StringImpl's constructors from a MallocSpan pass {nullptr, length} only for
# the length (the pointer is set right after): a span libc++'s hardening
# rejects. Pass the real one.
for ch in ("LChar", "UChar"):
    edit("Source/WTF/wtf/text/StringImpl.h",
         "{ static_cast<const %s*>(nullptr), characters.span().size() }" % ch, "characters.span()")

# TLS for the network process: GIO's OpenSSL backend is linked in (a static
# module, no dlopen on Kestrel) and has to be registered by hand
edit("Source/WebKit/NetworkProcess/soup/NetworkProcessMainSoup.cpp", """#if USE(GCRYPT)
#include <pal/crypto/gcrypt/Initialization.h>
#endif
""", """#if USE(GCRYPT)
#include <pal/crypto/gcrypt/Initialization.h>
#endif
#if OS(KESTREL)
#include <gio/gio.h>
extern "C" void g_io_openssl_load(GIOModule*);
#endif
""")
edit("Source/WebKit/NetworkProcess/soup/NetworkProcessMainSoup.cpp", """        PAL::GCrypt::initialize();
#endif
        return true;""", """        PAL::GCrypt::initialize();
#endif
#if OS(KESTREL)
        g_io_openssl_load(nullptr);
#endif
        return true;""")

# no accelerated compositing (WebPreferencesWPE turns it off on Kestrel): its
# compositor needs a GL display, which Kestrel does not have, and pages with
# layers (Wikipedia) crashed the web process in PlatformDisplay::sharedDisplay.
# The web process would switch it back on for every port but GTK; Kestrel
# draws like GTK without GL (BackingStore::present in the UI process)
edit("Source/WebKit/WebProcess/WebPage/WebPage.cpp", "#if !PLATFORM(GTK) && !PLATFORM(WIN) && !PLATFORM(PLAYSTATION)\n    if (!settings.acceleratedCompositingEnabled()) {",
     "#if !PLATFORM(GTK) && !PLATFORM(WIN) && !PLATFORM(PLAYSTATION) && !OS(KESTREL)\n    if (!settings.acceleratedCompositingEnabled()) {")

# PlatformMediaSessionManager is built without VIDEO and WEB_AUDIO and calls
# PlatformMediaSession's virtual functions; wasm-ld let the unused references
# be, ld.lld (the native build) needs the definitions: build the session too
edit("Source/WebCore/platform/audio/PlatformMediaSession.cpp",
     "#if ENABLE(VIDEO) || ENABLE(WEB_AUDIO)\n", "#if 1 // Kestrel: the manager needs it (ENABLE(VIDEO) || ENABLE(WEB_AUDIO))\n#include <wtf/NeverDestroyed.h>\n")
