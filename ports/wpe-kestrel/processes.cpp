// WebKit's helper processes inside the browser program (KST-199, KST-201).
// The web and network processes are WebKit's own code; one program holds
// all three so the stick carries WebKit once. It is installed under three
// names (hard links) and each name has its own permissions (the web
// process: no network, no writing); the name it was started under picks
// the part that runs.
namespace WebKit {
int WebProcessMain(int argc, char** argv);
int NetworkProcessMain(int argc, char** argv);
}

extern "C" int wpe_kestrel_process_main(const char* name, int argc, char** argv, int* handled)
{
    auto is = [&](const char* s) {
        const char *a = name, *b = s;
        while (*a && *a == *b) a++, b++;
        return !*a && !*b;
    };
    *handled = 1;
    if (is("WPEWebProcess"))
        return WebKit::WebProcessMain(argc, argv);
    if (is("WPENetworkProcess"))
        return WebKit::NetworkProcessMain(argc, argv);
    *handled = 0;
    return 0;
}

// A failed RELEASE_ASSERT says where on Kestrel: WebKit's own version is
// an out-of-line inline function (weak), so this definition replaces it.
// Kestrel's fault report finds no callers behind it, so without the file
// and line a crash in WebKit could not be traced.
#include <cstdio>
#include <cstdlib>
void WTFCrashWithInfo(int line, const char* file, const char* function, int)
{
    std::fprintf(stderr, "WebKit: assertion failed at %s:%d (%s)\n", file ? file : "?", line, function ? function : "?");
    std::fflush(stderr);
    std::abort();
}
