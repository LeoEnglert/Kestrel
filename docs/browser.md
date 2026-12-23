# Web browser concept

Goal: a full, modern web browser (HTML5, CSS, JavaScript, TLS, video) that
feels like a Windows 2000 application: minimalist Internet-Explorer-5-style
window, toolbar and status bar, and classic-looking controls inside pages.

## Engine choice

Writing a browser engine is out of scope; we port one.

| Engine | Web compatibility | Embeddability | Verdict |
|---|---|---|---|
| **WPE WebKit** | Very good (Safari-class engine) | Designed for embedding: renders into buffers, pluggable backends, no GTK required | **Recommended** |
| Chromium / CEF | Best | Heavy, build takes hours, many dependencies | Fallback |
| Firefox (Gecko) | Very good | Hard to embed | No |
| Ladybird | Growing, not yet complete | Clean, independent | Watch; option later |
| NetSurf | Basic, no modern JS | Tiny | Too limited |

## Architecture

```
┌────────────── Kestrel runtime ──────────────┐      ┌─── browser compartment ────┐
│ "Kestrel Explorer" window (Kestrel UI):     │ IPC  │ WPE WebKit (WebProcess,     │
│  menu, toolbar, address bar, tabs, status   │◄────►│ NetworkProcess) as normal   │
│  page area = shared-memory buffer           │ shm  │ Linux processes, seccomp +  │
└─────────────────────────────────────────────┘      │ namespaces, own JIT allowed │
                                                     └────────────────────────────┘
```

- The browser engine runs in a **compartment** (ADR-0008, temporary exception) (docs/security.md, layer 7): separate
  Linux processes with seccomp and namespaces. JIT compilers and Spectre
  exposure from JavaScript stay outside Kestrel's shared address space.
- Page pixels are rendered into shared memory and shown by a Kestrel window;
  input events go the other way.
- The browser gets only the `net:*` and `fs:Downloads` capabilities by default.

## Windows 2000 look, also inside websites

1. **Browser frame**: IE5-style menu bar, toolbar (Back, Forward, Stop,
   Refresh, Home), address bar, sunken page area, status bar with zone and progress.
2. **Classic form controls in pages**: WebKit draws buttons, text fields,
   checkboxes, selects and scrollbars through a theme layer; we provide a
   Win2000 theme, so every website's native controls look classic.
3. **Optional "Klassische Ansicht"**: a per-site toggle applying a user
   stylesheet (system fonts, no animations, simple colours) plus a reader
   mode. Websites keep their own design by default, because forcing it breaks many sites.
4. Win2000-style dialogs for downloads, certificate warnings, permissions.

## Prerequisites (dependencies on other epics)

Compartment support (E17), shared-memory window surfaces (E4), clipboard and
file dialogs (E5), audio/video output (later epic), TLS certificate store.
