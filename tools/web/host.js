/* What the visitor's browser does for Kestrel's windows (KST-239), loaded
 * before the emulator like kestrel.js:
 *
 *   3D       programs draw with OpenGL ES 3 (docs/spec/gpu.md). In the web
 *            version kgpu (tools/web/kgpu.c) leaves their commands in the
 *            emulated PC's memory; here they run with WebGL 2, on the real
 *            graphics card.
 *   browser  the Web Browser's window (tools/web/browser.c) sends "nav TAB
 *            URL" the same way: its pages are frames of the visitor's browser.
 *
 * Either is an element over Kestrel's screen, cut to where the window shows:
 * kgpu fills the window with a pattern (its mark, x / 8, y / 8), and whatever
 * covers the pattern on the screen covers the element. */
(() => {
    "use strict";
    if (new URLSearchParams(location.search).get("profile") !== "kestrel") return;

    /* ---- the emulated PC's memory ---------------------------------------- */
    let wasm = null, ram = 0, ram_size = 0;
    function hook(result) {
        const inst = result.instance || result, ex = inst.exports;
        if (!ex.allocate_memory || !ex.memory) return result;
        wasm = ex.memory;
        const exports = Object.assign({}, ex, {
            allocate_memory(n) { ram_size = n >>> 0; return ram = ex.allocate_memory(n) >>> 0; },
        });
        return result.instance ? { module: result.module, instance: { exports } } : { exports };
    }
    for (const f of ["instantiate", "instantiateStreaming"]) {
        const orig = WebAssembly[f];
        WebAssembly[f] = (...a) => orig.apply(WebAssembly, a).then(hook);
    }

    /* kgpu.c's layout */
    const HUGE = 2 << 20, RING = 0x10000, RING_SIZE = 1 << 20, REPLY = RING + RING_SIZE, REPLY_SIZE = HUGE - REPLY;
    const MAGIC0 = 0x5047504B, MAGIC1 = 0x21424557;
    const H = { magic0: 0, magic1: 1, id: 2, mark: 3, w: 4, h: 5, head: 6, tail: 7, reply_len: 8, reply_seq: 9, shown: 10, closed: 11 };
    const OP = self.KGL_OPS, NAME = [];
    for (const k in OP) NAME[OP[k]] = k;

    const all = new Map(); /* address -> context */
    let layer = null, scale = 1; /* the visitor's pixels for one of Kestrel's */

    class Context {
        constructor(at, hdr) {
            this.at = at, this.id = hdr[H.id], this.mark = hdr[H.mark];
            this.w = hdr[H.w], this.h = hdr[H.h];
            this.data = new Uint8Array(1 << 16), this.len = 0; /* commands not run yet */
            this.x = this.y = 0, this.clip = null;
            this.frames = 0;
            this.browser = null, this.gl = null;
        }
        hdr() { return new Uint32Array(wasm.buffer, this.at, 12); }

        /* takes what kgpu wrote; runs it up to the last frame or question, so
         * that a half-drawn frame is never seen */
        pump() {
            const hdr = this.hdr();
            let n = (hdr[H.head] - hdr[H.tail]) >>> 0;
            if (n) {
                if (this.len + n > this.data.length) {
                    const d = new Uint8Array(Math.max(this.data.length * 2, this.len + n));
                    d.set(this.data.subarray(0, this.len));
                    this.data = d;
                }
                while (n) {
                    const from = hdr[H.tail] % RING_SIZE, k = Math.min(n, RING_SIZE - from);
                    this.data.set(new Uint8Array(wasm.buffer, this.at + RING + from, k), this.len);
                    this.len += k, n -= k;
                    hdr[H.tail] = hdr[H.tail] + k;
                }
                this.run();
            }
            return n;
        }
        run() {
            const w = new Uint32Array(this.data.buffer, 0, this.len >> 2);
            let end = 0;
            for (let i = 0; i + 2 <= w.length && i + w[i + 1] * 2 <= w.length; i += w[i + 1] * 2)
                if (w[i] >= OP.PRESENT || ANSWERS.has(w[i])) end = i + w[i + 1] * 2;
            if (!end) return;
            for (let i = 0; i < end; i += w[i + 1] * 2) this.command(w[i], new Args(this.data.buffer, i + 2));
            this.data.copyWithin(0, end * 4, this.len);
            this.len -= end * 4;
        }
        command(op, a) {
            if (op === OP.PRESENT) {
                this.frames++;
                return;
            }
            if (op === OP.RESIZE) {
                this.w = a.int(), this.h = a.int();
                if (this.gl) this.gl.canvas.width = this.w, this.gl.canvas.height = this.h;
                this.clip = null;
                return;
            }
            /* the Web Browser: its words are a "shader" of a number no shader has */
            if (op === OP.ShaderSource && a.w[a.i] === 0xFFFFFFFF) {
                a.int();
                this.browser = this.browser || new Browser(this);
                this.browser.command(a.string());
                return;
            }
            if (op === OP.GetString && this.browser) return this.reply(1, bytes(this.browser.status()));
            /* the runtime's first question, before anybody knows what the window is for */
            if (op === OP.GetString && !this.gl) return this.reply(...renderer(a.int()));
            const f = GL[op];
            if (!f) {
                if (!this.unknown) this.unknown = new Set();
                if (!this.unknown.has(op)) this.unknown.add(op), console.warn("Kestrel 3D: not supported here: gl" + NAME[op]);
                return;
            }
            if (!this.gl) this.start();
            const r = f(this.gl, a, this);
            if (ANSWERS.has(op)) this.reply(...(Array.isArray(r) ? r : [r || 0]));
        }
        /* the answer: its length, the result, then each output as length and data */
        reply(result, ...outs) {
            const size = 8 + outs.reduce((n, o) => n + 8 + (o.byteLength + 7 >> 3) * 8, 0);
            if (size > REPLY_SIZE) return this.reply(0);
            const at = this.at + REPLY, d = new DataView(wasm.buffer);
            d.setBigInt64(at, BigInt(result), true);
            let p = at + 8;
            for (const o of outs) {
                d.setBigUint64(p, BigInt(o.byteLength), true);
                new Uint8Array(wasm.buffer, p + 8, o.byteLength).set(new Uint8Array(o.buffer, o.byteOffset, o.byteLength));
                p += 8 + (o.byteLength + 7 >> 3) * 8;
            }
            const hdr = this.hdr();
            hdr[H.reply_len] = size;
            hdr[H.reply_seq]++;
        }
        start() {
            const c = document.createElement("canvas");
            c.width = this.w, c.height = this.h;
            c.style.pointerEvents = "none"; /* Kestrel's own pointer and clicks */
            const gl = c.getContext("webgl2", { alpha: false, antialias: true, powerPreference: "high-performance" });
            this.gl = gl || new Proxy({ canvas: c }, { get: (t, k) => k in t ? t[k] : () => 0 }); /* does nothing */
            this.names = { next: 1, of: new Map([[0, null]]) };
            this.uniforms = [null];
            this.vao = 0, this.ebo = new Map();
            if (gl) return this.element(c);
            const no = document.createElement("div");
            no.textContent = "3D needs WebGL 2, which this browser does not have (or has turned off).";
            no.style.cssText = "background:#000;color:#fff;font:13px Tahoma,Verdana,sans-serif;pointer-events:none";
            this.element(no);
        }
        element(e) {
            this.el = e;
            e.style.position = "absolute";
            e.style.visibility = "hidden";
            layer.appendChild(e);
        }
        name(o) { const n = this.names.next++; this.names.of.set(n, o); return n; }
        obj(n) { return this.names.of.get(n) || null; }
        close() {
            if (this.el) this.el.remove();
            if (this.gl && this.gl.getExtension) { const x = this.gl.getExtension("WEBGL_lose_context"); if (x) x.loseContext(); }
        }

        /* ---- where the window shows its pattern ---- */
        look(px, W, H_) { /* the screen's pixels, 0xFFBBGGRR */
            const { mark, w, h } = this, want = (x, y) => (0xFF000000 | (y >> 3 & 255) << 16 | (x >> 3 & 255) << 8 | mark) >>> 0;
            if (!this.at_origin(px, W, H_, want) && !this.find(px, W, H_, want)) return this.show([]);
            const rects = [], open = []; /* runs of a row that go on in the next */
            let last = "", first = 0;
            const flush = y => { for (const [a, b] of open) rects.push([a, first, b, y]); };
            for (let y = 0; y <= h; y++) {
                const sy = y + this.y, runs = [];
                if (y < h && sy >= 0 && sy < H_) {
                    const hi = (0xFF000000 | (y >> 3 & 255) << 16 | mark) >>> 0;
                    let from = -1;
                    const x0 = Math.max(0, -this.x), x1 = Math.min(w, W - this.x), row = sy * W + this.x;
                    for (let x = x0; x < x1; x++) {
                        const ok = px[row + x] === hi + ((x >> 3 & 255) << 8);
                        if (ok) { if (from < 0) from = x; }
                        else if (from >= 0) runs.push([from, x]), from = -1;
                    }
                    if (from >= 0) runs.push([from, x1]);
                }
                const key = runs.join(";");
                if (key !== last || y === h) {
                    flush(y);
                    open.length = 0, open.push(...runs);
                    last = key, first = y;
                }
            }
            this.show(rects);
        }
        at_origin(px, W, H_, want) {
            let hits = 0;
            for (let i = 0; i < 25; i++) {
                const x = (i % 5 * 2 + 1) * this.w / 10 | 0, y = ((i / 5 | 0) * 2 + 1) * this.h / 10 | 0;
                const sx = x + this.x, sy = y + this.y;
                if (sx >= 0 && sy >= 0 && sx < W && sy < H_ && px[sy * W + sx] === want(x, y)) hits++;
            }
            return hits >= 3;
        }
        find(px, W, H_, want) {
            const { mark } = this;
            for (let y = 2; y < H_ - 9; y += 5)
                for (let x = 2; x < W - 9; x += 5) {
                    const p = px[y * W + x];
                    if ((p & 255) !== mark) continue;
                    let i = 1, j = 1; /* to the next step of the pattern: there x and y are known */
                    while (i <= 8 && px[y * W + x + i] === p) i++;
                    while (j <= 8 && px[(y + j) * W + x] === p) j++;
                    const gx = ((p >>> 8 & 255) + 1) * 8, gy = ((p >>> 16 & 255) + 1) * 8;
                    if (i > 8 || j > 8 || px[y * W + x + i] !== want(gx, gy - 1) || px[(y + j) * W + x] !== want(gx - 1, gy)) continue;
                    this.x = x + i - gx, this.y = y + j - gy;
                    return true;
                }
            return false;
        }
        show(rects) {
            if (!this.el) return;
            this.spot = rects.length ? [rects[0][0] + rects[0][2] >> 1, rects[0][1] + rects[0][3] >> 1] : null;
            /* a scaled screen is smoothed: the pattern shines a pixel into what is beside it */
            const e = Number.isInteger(scale) ? 0 : 1 / scale;
            const clip = rects.map(([a, b, c, d]) => `M${a - e} ${b - e}H${c + e}V${d + e}H${a - e}Z`).join("");
            const key = [this.x, this.y, this.w, this.h, clip].join();
            if (key === this.clip) return;
            this.clip = key;
            Object.assign(this.el.style, {
                left: this.x + "px", top: this.y + "px", width: this.w + "px", height: this.h + "px",
                visibility: clip ? "visible" : "hidden", clipPath: clip ? `path("${clip}")` : "none",
            });
        }
    }

    /* a record's words */
    class Args {
        constructor(buf, i) { this.buf = buf, this.w = new Uint32Array(buf), this.s = new Int32Array(buf), this.f = new Float32Array(buf), this.i = i; }
        int() { const v = this.s[this.i]; this.i += 2; return v; }
        float() { const v = this.f[this.i]; this.i += 2; return v; }
        /* data: null, bytes, or { offset } into a bound buffer */
        data() {
            const n = this.w[this.i], kind = this.w[this.i + 1];
            this.i += 2;
            if (kind === 0) return null;
            if (kind === 2) return { offset: this.int() };
            const d = new Uint8Array(this.buf, this.i * 4, n);
            this.i += (n + 7 >> 3) * 2;
            return d;
        }
        floats() { const d = this.data(); return d ? new Float32Array(d.buffer, d.byteOffset, d.length >> 2) : new Float32Array(0); }
        string() { const d = this.data(); return d ? new TextDecoder().decode(d.slice(0, d.indexOf(0) < 0 ? d.length : d.indexOf(0))) : ""; }
    }
    const bytes = s => new TextEncoder().encode(s);

    /* ---- OpenGL ES 3 -> WebGL 2 -------------------------------------------- */
    const GL = [], ANSWERS = new Set();
    const def = (names, f) => { for (const n of names.split(" ")) GL[OP[n]] = f(n[0].toLowerCase() + n.slice(1)); };
    const ask = (name, f) => { GL[OP[name]] = f; ANSWERS.add(OP[name]); };
    /* only numbers, in the same order */
    const plain = (n, names) => def(names, m => {
        const f = [(g, a) => g[m](), (g, a) => g[m](a.int()), (g, a) => g[m](a.int(), a.int()), (g, a) => g[m](a.int(), a.int(), a.int()),
            (g, a) => g[m](a.int(), a.int(), a.int(), a.int())][n];
        return f || ((g, a) => g[m](...Array.from({ length: n }, () => a.int())));
    });
    plain(0, "Flush");
    plain(1, "ActiveTexture BlendEquation Clear ClearStencil CullFace DepthFunc DepthMask Disable DisableVertexAttribArray Enable EnableVertexAttribArray FrontFace GenerateMipmap StencilMask");
    plain(2, "BlendEquationSeparate BlendFunc Hint PixelStorei VertexAttribDivisor");
    plain(3, "DrawArrays StencilFunc StencilOp TexParameteri");
    plain(4, "BlendFuncSeparate ColorMask DrawArraysInstanced RenderbufferStorage Scissor Viewport");
    plain(5, "TexStorage2D RenderbufferStorageMultisample");
    def("ClearDepthf", () => (g, a) => g.clearDepth(a.float()));
    def("DepthRangef", () => (g, a) => g.depthRange(a.float(), a.float()));
    def("LineWidth", () => (g, a) => g.lineWidth(a.float()));
    def("PolygonOffset", () => (g, a) => g.polygonOffset(a.float(), a.float()));
    def("BlendColor ClearColor", m => (g, a) => g[m](a.float(), a.float(), a.float(), a.float()));
    def("TexParameterf", m => (g, a) => g[m](a.int(), a.int(), a.float()));

    ask("GetError", g => g.getError());
    ask("Finish", g => (g.finish(), 0));
    ask("CheckFramebufferStatus", (g, a) => g.checkFramebufferStatus(a.int()));
    const get_string = (g, n) => {
        const info = g.getExtension("WEBGL_debug_renderer_info");
        let s = g.getParameter(n === 0x1F01 && info ? info.UNMASKED_RENDERER_WEBGL : n);
        if (typeof s !== "string") return [0, bytes("")];
        if (n === 0x1F01) { /* ANGLE (Apple, ANGLE Metal Renderer: Apple M1, ...) -> Apple M1 */
            const m = /ANGLE \([^,]*, (?:ANGLE Metal Renderer: )?([^,(]+)/.exec(s);
            s = (m ? m[1].trim() : s) + " (WebGL)";
        }
        return [1, bytes(s)];
    };
    ask("GetString", (g, a) => get_string(g, a.int()));
    let probe;
    function renderer(n) {
        if (probe === undefined) probe = document.createElement("canvas").getContext("webgl2");
        return probe ? get_string(probe, n) : [1, bytes("no WebGL 2")];
    }

    /* objects: Kestrel's programs know numbers */
    for (const [n, make] of [["GenBuffers", "createBuffer"], ["GenTextures", "createTexture"], ["GenVertexArrays", "createVertexArray"],
        ["GenFramebuffers", "createFramebuffer"], ["GenRenderbuffers", "createRenderbuffer"], ["GenSamplers", "createSampler"]])
        ask(n, (g, a, c) => [0, Uint32Array.from({ length: a.int() }, () => c.name(g[make]()))]);
    for (const n of ["Buffer", "Texture", "VertexArray", "Framebuffer", "Renderbuffer", "Sampler"])
        def("Delete" + n + "s", () => (g, a, c) => {
            a.int();
            const d = a.data();
            if (d) for (const k of new Uint32Array(d.buffer, d.byteOffset, d.length >> 2)) g["delete" + n](c.obj(k)), k && c.names.of.delete(k);
        });
    ask("CreateShader", (g, a, c) => c.name(g.createShader(a.int())));
    ask("CreateProgram", (g, a, c) => c.name(g.createProgram()));
    def("BindTexture BindFramebuffer BindRenderbuffer", m => (g, a, c) => g[m](a.int(), c.obj(a.int())));
    def("BindBuffer", () => (g, a, c) => {
        const t = a.int(), n = a.int();
        if (t === 0x8893) c.ebo.set(c.vao, n);
        g.bindBuffer(t, c.obj(n));
    });
    def("BindBufferBase", () => (g, a, c) => g.bindBufferBase(a.int(), a.int(), c.obj(a.int())));
    def("BindVertexArray", () => (g, a, c) => { c.vao = a.int(); g.bindVertexArray(c.obj(c.vao)); });
    def("FramebufferTexture2D", () => (g, a, c) => g.framebufferTexture2D(a.int(), a.int(), a.int(), c.obj(a.int()), a.int()));
    def("FramebufferRenderbuffer", () => (g, a, c) => g.framebufferRenderbuffer(a.int(), a.int(), a.int(), c.obj(a.int())));

    /* shaders and programs */
    def("ShaderSource", () => (g, a, c) => g.shaderSource(c.obj(a.int()), a.string()));
    def("CompileShader LinkProgram UseProgram DeleteShader DeleteProgram", m => (g, a, c) => g[m](c.obj(a.int())));
    def("AttachShader DetachShader", m => (g, a, c) => g[m](c.obj(a.int()), c.obj(a.int())));
    def("BindAttribLocation", () => (g, a, c) => g.bindAttribLocation(c.obj(a.int()), a.int(), a.string()));
    const parameter = (get, log) => (g, a, c) => {
        const o = c.obj(a.int()), p = a.int();
        const v = p === 0x8B84 ? (g[log](o) || "").length + 1 : g[get](o, p); /* GL_INFO_LOG_LENGTH: not in WebGL */
        return [0, Int32Array.of(Number(v))];
    };
    ask("GetShaderiv", parameter("getShaderParameter", "getShaderInfoLog"));
    ask("GetProgramiv", parameter("getProgramParameter", "getProgramInfoLog"));
    for (const n of ["Shader", "Program"])
        ask("Get" + n + "InfoLog", (g, a, c) => {
            const o = c.obj(a.int()), max = a.int(), length = a.int();
            const s = bytes((g["get" + n + "InfoLog"](o) || "").slice(0, Math.max(0, max - 1)) + "\0");
            return [0, length ? Int32Array.of(s.length - 1) : new Int32Array(0), s];
        });
    ask("GetAttribLocation", (g, a, c) => g.getAttribLocation(c.obj(a.int()), a.string()));
    ask("GetUniformLocation", (g, a, c) => {
        const l = g.getUniformLocation(c.obj(a.int()), a.string());
        return l ? c.uniforms.push(l) - 1 : -1;
    });
    for (let n = 1; n <= 4; n++) {
        def(`Uniform${n}f`, m => (g, a, c) => { const l = c.uniforms[a.int()]; g[m](l, ...Array.from({ length: n }, () => a.float())); });
        def(`Uniform${n}i`, m => (g, a, c) => { const l = c.uniforms[a.int()]; g[m](l, ...Array.from({ length: n }, () => a.int())); });
        def(`Uniform${n}fv`, m => (g, a, c) => { const l = c.uniforms[a.int()]; a.int(); const d = a.floats(); if (l) g[m](l, d); });
    }
    def("UniformMatrix2fv UniformMatrix3fv UniformMatrix4fv", m => (g, a, c) => {
        const l = c.uniforms[a.int()];
        a.int();
        const t = !!a.int(), d = a.floats();
        if (l) g[m](l, t, d);
    });

    /* data */
    def("BufferData", () => (g, a) => {
        const t = a.int(), n = a.int(), d = a.data(), use = a.int();
        if (d) g.bufferData(t, d, use); else g.bufferData(t, n, use);
    });
    def("BufferSubData", () => (g, a) => { const t = a.int(), o = a.int(); a.int(); const d = a.data(); if (d) g.bufferSubData(t, o, d); });
    def("VertexAttribPointer", () => (g, a) => g.vertexAttribPointer(a.int(), a.int(), a.int(), !!a.int(), a.int(), a.int()));
    const pixels = (type, d) => { /* WebGL wants the array type that fits */
        if (!d || d.offset !== undefined) return d ? d.offset : null;
        const T = { 0x1400: Int8Array, 0x1402: Int16Array, 0x1403: Uint16Array, 0x1404: Int32Array, 0x1405: Uint32Array, 0x1406: Float32Array,
            0x140B: Uint16Array, 0x8033: Uint16Array, 0x8034: Uint16Array, 0x8363: Uint16Array }[type];
        return T ? new T(d.buffer, d.byteOffset, d.length / T.BYTES_PER_ELEMENT | 0) : d;
    };
    def("TexImage2D TexSubImage2D", m => (g, a) => {
        const v = Array.from({ length: 8 }, () => a.int());
        g[m](...v, pixels(v[7], a.data()));
    });
    /* indices from the program's memory: WebGL has them only in buffers */
    function indices(g, a, c, draw) {
        const d = a.data();
        if (d && d.offset !== undefined) return draw(d.offset);
        if (!d) return;
        c.scratch = c.scratch || g.createBuffer();
        g.bindBuffer(g.ELEMENT_ARRAY_BUFFER, c.scratch);
        g.bufferData(g.ELEMENT_ARRAY_BUFFER, d, g.STREAM_DRAW);
        draw(0);
        g.bindBuffer(g.ELEMENT_ARRAY_BUFFER, c.obj(c.ebo.get(c.vao) || 0));
    }
    def("DrawElements", () => (g, a, c) => { const m = a.int(), n = a.int(), t = a.int(); indices(g, a, c, o => g.drawElements(m, n, t, o)); });
    def("DrawElementsInstanced", () => (g, a, c) => {
        const m = a.int(), n = a.int(), t = a.int();
        indices(g, a, c, o => g.drawElementsInstanced(m, n, t, o, a.int()));
    });

    /* ---- the Web Browser's pages --------------------------------------------- */
    /* well-known sites that do not let themselves be shown in another page */
    const REFUSE = /(^|\.)(google\.[a-z.]+|youtube\.com|github\.com|duckduckgo\.com|facebook\.com|instagram\.com|x\.com|twitter\.com|reddit\.com|amazon\.[a-z.]+|linkedin\.com|netflix\.com|stackoverflow\.com|developer\.mozilla\.org|kernel\.org|gnu\.org|apple\.com|microsoft\.com|openai\.com|claude\.ai|paypal\.com|brave\.com|mojeek\.com)$/;
    const local = (page, q) => new URL("browser/" + page + (q ? "?" + new URLSearchParams(q) : ""), location.href).href;
    /* the address of the frame for an address of the Web Browser, or null */
    function frame_url(url) {
        let u;
        try { u = new URL(url); } catch (e) { return null; }
        if (u.protocol === "kestrel:") return local("home.html");
        if (!/^https?:$/.test(u.protocol)) return null;
        const wiki = /^(?:([a-z-]+)\.)?(?:m\.)?wikipedia\.org$/.exec(u.hostname);
        if (wiki) {
            let page = u.pathname.replace(/^\/wiki\/|^\/w\/index\.php$|^\//, "");
            try { page = decodeURIComponent(page); } catch (e) { /* as it is */ }
            return local("wiki.html", { lang: wiki[1] || "en", page, q: u.searchParams.get("search") || "" });
        }
        const video = /(^|\.)youtube\.com$/.test(u.hostname) && u.searchParams.get("v");
        if (video) return "https://www.youtube-nocookie.com/embed/" + encodeURIComponent(video);
        if (REFUSE.test(u.hostname)) return local("refused.html", { url });
        if (u.protocol === "http:" && location.protocol === "https:") u.protocol = "https:"; /* a page over https shows no http */
        return u.href;
    }
    /* one tab: its frame, and the addresses it was sent to. Links inside a
     * site move the frame unseen (another site's page tells nobody where it
     * is); Back then returns to the address known last. */
    class Tab {
        constructor(box) { this.box = box, this.list = [], this.pos = -1, this.wandered = false, this.loading = false, this.title = "", this.frame = null; }
        url() { return this.list[this.pos] || ""; }
        nav(url) {
            if (!frame_url(url)) return;
            this.list.length = this.pos + 1;
            this.list.push(url), this.pos++;
            this.load();
        }
        load() {
            const src = frame_url(this.url()), hidden = this.frame && this.frame.hidden;
            const keys = this.frame && document.activeElement === this.frame;
            if (this.frame) this.frame.remove(); /* a new frame: nothing piles up in the visitor's own history */
            const f = this.frame = document.createElement("iframe");
            f.hidden = !!hidden;
            /* a page of this very site must not reach out of its frame */
            f.setAttribute("sandbox", "allow-scripts allow-forms allow-popups allow-popups-to-escape-sandbox allow-downloads" +
                (new URL(src).origin === location.origin ? "" : " allow-same-origin"));
            f.referrerPolicy = src.includes("youtube-nocookie") ? "strict-origin-when-cross-origin" : "no-referrer";
            f.allow = "fullscreen";
            this.loading = true, this.wandered = false, this.title = "";
            let first = true;
            f.addEventListener("load", () => { if (first) first = this.loading = false; else this.wandered = true; });
            f.src = src;
            this.box.appendChild(f);
            if (keys) f.focus();
        }
        back() { if (this.wandered) this.load(); else if (this.pos > 0) this.pos--, this.load(); }
        forward() { if (this.pos + 1 < this.list.length) this.pos++, this.load(); }
        refresh() { if (this.pos >= 0) this.load(); }
        close() { if (this.frame) this.frame.remove(); }
    }
    class Browser {
        constructor(ctx) {
            this.tabs = new Map(), this.cur = 0;
            ctx.element(this.box = document.createElement("div"));
        }
        command(s) {
            const [, verb, rest] = /^(\w+) ?([^]*)$/.exec(s) || [];
            if (verb === "outside") { if (/^https?:/.test(rest)) window.open(rest, "_blank", "noopener"); return; }
            const [, num, arg] = /^(\d+) ?([^]*)$/.exec(rest || "") || [], id = +num;
            if (!id) return;
            if (verb === "nav" && !this.tabs.has(id)) this.tabs.set(id, new Tab(this.box));
            const t = this.tabs.get(id);
            if (!t) return;
            if (verb === "close") t.close(), this.tabs.delete(id);
            else if (["nav", "back", "forward", "refresh"].includes(verb)) t[verb](arg);
            if (verb === "nav" || verb === "show") {
                this.cur = id;
                for (const [i, x] of this.tabs) if (x.frame) x.frame.hidden = i !== id;
            }
        }
        status() {
            const t = this.tabs.get(this.cur);
            if (!t) return "0 0 0 0 0\n\n";
            const host = /^https?:\/\/(?:www\.)?([^/?#]+)/.exec(t.url()), title = t.title || (host ? host[1] : "");
            const line = s => s.replace(/[\0-\x1f]/g, " ");
            return `${this.cur} ${+t.loading} ${+(t.wandered || t.pos > 0)} ${+(t.pos + 1 < t.list.length)} ${+!frame_url(t.url()).startsWith(local(""))} ${t.pos}.${t.list.length}.${t.title.length}\n` +
                line(t.url()) + "\n" + line(title).slice(0, 100);
        }
    }
    /* Kestrel's own pages (browser/page.js) say where to go, and their titles */
    window.addEventListener("message", e => {
        const m = e.data;
        if (!m || typeof m !== "object" || !m.kestrel) return;
        for (const c of all.values())
            for (const t of c.browser ? c.browser.tabs.values() : [])
                if (t.frame && t.frame.contentWindow === e.source && !t.wandered && frame_url(t.url()).startsWith(local(""))) {
                    if (m.kestrel === "nav" && /^(https?|kestrel):/.test(m.url) && m.url.length < 2000) t.nav(m.url);
                    else if (m.kestrel === "title") t.title = String(m.title);
                }
    });

    /* ---- the screen ------------------------------------------------------------ */
    let screen = null, fresh = false; /* what the emulator painted last */
    const put = CanvasRenderingContext2D.prototype.putImageData;
    CanvasRenderingContext2D.prototype.putImageData = function (img, dx, dy, ...rest) {
        if (all.size && this.canvas.id === "vga") screen = { img, w: img.width, dx, dy, W: this.canvas.width, H: this.canvas.height }, fresh = true;
        return put.call(this, img, dx, dy, ...rest);
    };
    function fit() { /* the elements are in Kestrel's pixels, the layer scales them */
        const r = document.getElementById("vga").getBoundingClientRect();
        const t = `translate(${r.left}px,${r.top}px) scale(${r.width / (screen ? screen.W : 1024)})`;
        if (layer.style.transform === t) return;
        layer.style.transform = t;
        scale = r.width / (screen ? screen.W : 1024) * devicePixelRatio;
        fresh = true;
    }
    function draw() {
        if (!all.size) return;
        requestAnimationFrame(draw);
        fit();
        if (fresh && screen && screen.w === screen.W && !screen.dx && !screen.dy) {
            fresh = false;
            /* the emulator paints from its own memory, whose old views end
             * when it grows: then what is on the canvas */
            const d = screen.img.data.length ? screen.img.data
                : document.getElementById("vga").getContext("2d").getImageData(0, 0, screen.W, screen.H).data;
            const px = new Uint32Array(d.buffer, d.byteOffset, d.length >> 2);
            for (const c of all.values()) c.look(px, screen.W, Math.min(screen.H, px.length / screen.W | 0));
        }
        /* one frame for each of the screen's: a program that draws as fast as
         * it can would only take the emulated CPU from the others */
        for (const c of all.values()) {
            const hdr = c.hdr();
            if ((c.frames - hdr[H.shown]) >>> 0) hdr[H.shown]++;
        }
    }
    /* the commands, between the emulator's own steps */
    const chan = new MessageChannel();
    let busy = 0;
    function pump() {
        for (const [at, c] of all) {
            const hdr = c.hdr();
            if (hdr[H.magic0] !== MAGIC0 || hdr[H.id] !== c.id || hdr[H.closed]) {
                if (hdr[H.id] === c.id) hdr[H.magic0] = 0;
                all.delete(at);
                c.close();
                continue;
            }
            if (hdr[H.head] !== hdr[H.tail]) busy = performance.now();
            c.pump();
        }
        if (!all.size) return;
        if (performance.now() - busy < 50) chan.port2.postMessage(0);
        else setTimeout(pump, 4);
    }
    chan.port1.onmessage = pump;

    setInterval(() => { /* new ones: a look at the start of every huge page */
        if (!wasm || !ram) return;
        const mem = new Uint32Array(wasm.buffer), had = all.size;
        for (let p = ram; p < ram + ram_size; p += HUGE)
            if (mem[p >> 2] === MAGIC0 && mem[(p >> 2) + 1] === MAGIC1 && !all.has(p) && !mem[(p >> 2) + H.closed]) {
                if (!layer) {
                    layer = document.createElement("div");
                    layer.id = "kestrel_layer";
                    layer.style.cssText = "position:fixed;left:0;top:0;width:0;height:0;transform-origin:0 0;z-index:5";
                    document.body.appendChild(layer);
                }
                all.set(p, new Context(p, mem.subarray(p >> 2, (p >> 2) + 12)));
            }
        if (!had && all.size) pump(), draw();
    }, 100);

    /* a click into a page raises its window, as a click into any window */
    window.addEventListener("blur", () => setTimeout(() => {
        for (const c of all.values())
            if (c.browser && c.spot && c.browser.box.contains(document.activeElement)) self.kestrel_click(c.x + c.spot[0], c.y + c.spot[1]);
    }));
    /* for a look from the developer tools: kestrel_host() */
    self.kestrel_host = () => [...all.values()].map(c => ({ x: c.x, y: c.y, w: c.w, h: c.h, frames: c.frames, clip: c.clip,
        pages: c.browser && [...c.browser.tabs.values()].map(t => ({ url: t.url(), src: t.frame && t.frame.src, title: t.title })) }));
})();
