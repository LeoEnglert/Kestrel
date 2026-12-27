/* Kestrel's part of the web page (KST-239), loaded before the emulator
 * (tools/web/build-web.sh puts it into v86/index.html). The emulator itself
 * stays as pinned; this only stands between the page's events and it:
 *
 *   pointer   the emulated PS/2 mouse reports movements, never a position, and
 *             writes each into one byte: a fast one (more than 255 pixels)
 *             wraps around and Kestrel's pointer ends up somewhere else. Here
 *             the pointer's position in Kestrel is kept, movements go out in
 *             small steps, and entering the screen first pushes the pointer
 *             into the corner, so both pointers are always at the same place.
 *   keyboard  Kestrel's keyboard is German. The character a key makes on the
 *             visitor's keyboard is typed with the German key that makes it.
 *   sign key  programs are signed with an RSA-3072 key; to make one in the
 *             emulator takes about a minute. The visitor's browser makes it
 *             in a moment, new on every visit, and it is put on the disk
 *             before Kestrel reads it (build-web.sh leaves room for it). It
 *             never leaves this tab. */
(() => {
    "use strict";
    if (new URLSearchParams(location.search).get("profile") !== "kestrel") return;
    document.documentElement.classList.add("kestrel");

    /* ---- pointer -------------------------------------------------------- */
    const STEP = 100;            /* pixels in one report: fits its byte */
    const own = new WeakSet();   /* the events made here */
    let canvas = null, inside = false;
    let at = null;               /* Kestrel's pointer; null: unknown */

    function send(type, init, which) {
        const e = new MouseEvent(type, Object.assign({ bubbles: true, cancelable: true }, init));
        if (which) Object.defineProperty(e, "which", { value: which });
        own.add(e);
        canvas.dispatchEvent(e);
    }
    function push(dx, dy) {
        while (dx || dy) {
            const x = Math.max(-STEP, Math.min(STEP, dx)), y = Math.max(-STEP, Math.min(STEP, dy));
            send("mousemove", { movementX: x, movementY: y });
            dx -= x, dy -= y;
        }
    }
    function point(e) {
        const r = canvas.getBoundingClientRect();
        if (!r.width || !r.height) return;
        const clamp = (v, n) => Math.max(0, Math.min(n - 1, Math.round(v)));
        const x = clamp((e.clientX - r.left) * canvas.width / r.width, canvas.width);
        const y = clamp((e.clientY - r.top) * canvas.height / r.height, canvas.height);
        if (!at) {
            push(-canvas.width - STEP, -canvas.height - STEP); /* the corner, from anywhere */
            at = { x: 0, y: 0 };
        }
        push(x - at.x, y - at.y);
        at = { x, y };
    }
    function on_mouse(e) {
        if (own.has(e)) return;
        canvas = canvas || document.getElementById("vga");
        if (!canvas) return;
        const over = e.target === canvas || canvas.parentNode.contains(e.target);
        if (over && !inside) at = null;
        inside = over;
        if (!over && !(e.buttons && at)) return; /* a drag goes on outside */
        if (e.type === "mousemove") {
            e.stopImmediatePropagation();
            point(e);
        } else if (e.type === "mousedown") {
            point(e); /* the click itself goes on to the emulator */
        }
    }
    window.addEventListener("mousemove", on_mouse, true);
    window.addEventListener("mousedown", on_mouse, true);
    /* the emulator captures the pointer on every click; then nobody knows where
     * it is, and there is no need to: the two pointers are at the same place */
    Element.prototype.requestPointerLock = () => Promise.resolve();

    /* ---- keyboard ------------------------------------------------------- */
    /* character -> [key, level]: runtime/platform/keymap.c, LAYOUT_DE */
    const S = 1, G = 2, DE = new Map([[" ", ["Space", 0]]]);
    const row = (codes, levels) => levels.forEach((chars, level) =>
        [...chars].forEach((c, i) => { if (c !== "\0") DE.set(c, [codes[i], level]); }));
    row([1, 2, 3, 4, 5, 6, 7, 8, 9, 0].map(n => "Digit" + n), ["1234567890", "!\"§$%&/()=", "\0²³\0\0\0{[]}"]);
    row(["Minus", "BracketRight", "Backslash", "IntlBackslash", "Comma", "Period", "Slash"],
        ["ß+#<,.-", "?*'>;:_", "\\~\0|\0\0\0"]);
    row(["BracketLeft", "Semicolon", "Quote", "Backquote"], ["üöä\0", "ÜÖÄ°"]);
    for (const c of "abcdefghijklmnopqrstuvwxyz") {
        const code = "Key" + (c === "y" ? "Z" : c === "z" ? "Y" : c.toUpperCase());
        DE.set(c, [code, 0]), DE.set(c.toUpperCase(), [code, S]);
    }
    DE.set("@", ["KeyQ", G]), DE.set("€", ["KeyE", G]), DE.set("µ", ["KeyM", G]);
    /* dead keys: with a space after them they are the character itself */
    const DEAD = new Map([["^", ["Backquote", 0]], ["`", ["Equal", S]], ["´", ["Equal", 0]]]);
    /* accented letters: the dead key, then the letter */
    const ACCENT = { "\u0302": "^", "\u0300": "`", "\u0301": "´" };

    const MODS = new Set(["ShiftLeft", "ShiftRight", "AltRight"]);
    const held = new Map();      /* the visitor's keys: code -> the key pressed in Kestrel */
    const down = new Set();      /* Shift and AltGr as Kestrel sees them */

    function key(code, press, repeat) {
        const e = new KeyboardEvent(press ? "keydown" : "keyup", { code, key: "x", repeat: !!repeat, bubbles: true, cancelable: true });
        own.add(e);
        document.body.dispatchEvent(e);
    }
    function mod(code, want) {
        if (down.has(code) === want) return;
        if (want) down.add(code); else down.delete(code);
        key(code, want);
    }
    function level(l) {
        mod("ShiftRight", false);
        mod("ShiftLeft", !!(l & S));
        mod("AltRight", !!(l & G));
    }
    function user_mods() { /* back to what the visitor holds */
        mod("ShiftLeft", held.has("ShiftLeft"));
        mod("ShiftRight", held.has("ShiftRight"));
        mod("AltRight", held.has("AltRight"));
    }
    function tap([code, l]) {
        level(l), key(code, true), key(code, false);
    }
    function on_key(e) {
        if (own.has(e)) return;
        const t = e.target;
        if (t && t.classList && !t.classList.contains("phone_keyboard") && /^(INPUT|TEXTAREA|SELECT)$/.test(t.nodeName)) return;
        if (e.key === "Process" || e.key === "Unidentified" || !e.code) return; /* phones: the emulator's own way */
        if (e.type === "keyup") {
            const k = held.get(e.code);
            if (k === undefined) return;
            e.preventDefault(), e.stopImmediatePropagation();
            held.delete(e.code);
            if (MODS.has(e.code)) user_mods();
            else if (k) key(k, false);
            /* macOS sends no keyup for keys released while Cmd is held */
            if (e.key === "Meta") for (const [c, g] of [...held]) if (!MODS.has(c)) held.delete(c), g && key(g, false);
            return;
        }
        if (e.ctrlKey && e.shiftKey && /^Key[IJK]$/.test(e.code)) return; /* the browser's developer tools */
        e.preventDefault(), e.stopImmediatePropagation();
        if (MODS.has(e.code)) {
            held.set(e.code, null);
            user_mods();
            return;
        }
        const c = e.key, altgr = e.getModifierState("AltGraph");
        if (c.length === 1 && !e.code.startsWith("Numpad")) {
            /* a character to type, or a key pressed with Ctrl, Alt or Cmd? Option
             * on a Mac makes characters too (Option+L is @ on a German one) */
            const text = altgr || !(e.ctrlKey || e.metaKey || e.altKey) ||
                         (e.altKey && !e.ctrlKey && !e.metaKey && DE.has(c) && !/[a-z0-9 ]/i.test(c));
            if (!text) {
                const code = DE.has(c) ? DE.get(c)[0] : e.code;
                held.set(e.code, code);
                key(code, true, e.repeat);
                return;
            }
            for (const k of ["AltLeft", "ControlLeft"]) /* they made the character: Kestrel sees it alone */
                if ((e.altKey || altgr) && held.get(k)) key(k, false), held.set(k, null);
            const base = [...c.normalize("NFD")];
            if (DE.has(c)) {
                const [code, l] = DE.get(c);
                level(l);
                held.set(e.code, code);
                key(code, true, e.repeat);
            } else {
                held.set(e.code, null);
                if (DEAD.has(c)) tap(DEAD.get(c)), tap(DE.get(" "));
                else if (base.length === 2 && ACCENT[base[1]] && DE.has(base[0])) tap(DEAD.get(ACCENT[base[1]])), tap(DE.get(base[0]));
            }
            user_mods();
            return;
        }
        if (c === "Dead") { held.set(e.code, null); return; } /* the finished character comes next */
        held.set(e.code, e.code);
        key(e.code, true, e.repeat);
    }
    window.addEventListener("keydown", on_key, true);
    window.addEventListener("keyup", on_key, true);
    window.addEventListener("blur", () => { held.clear(), down.clear(); }); /* the emulator releases all keys itself */

    /* ---- the signing key -------------------------------------------------- */
    /* build-web.sh writes a file of SLOT bytes that starts with MARK where
     * `sign` keeps its key, and stores its disk part uncompressed (zstd raw
     * blocks); it names that part in kestrel-key.json. */
    const MARK = "KESTREL-WEB-SIGN-KEY", SLOT = 4096;
    async function make_key() {
        const info = await (await fetch("images/kestrel-key.json")).json();
        const [part, pair] = await Promise.all([
            fetch("images/" + info.part).then(r => r.arrayBuffer()),
            crypto.subtle.generateKey({ name: "RSASSA-PKCS1-v1_5", modulusLength: 3072,
                                        publicExponent: new Uint8Array([1, 0, 1]), hash: "SHA-256" }, true, ["sign"]),
        ]);
        const der = new Uint8Array(await crypto.subtle.exportKey("pkcs8", pair.privateKey));
        const b64 = btoa(String.fromCharCode(...der)).replace(/.{64}/g, "$&\n").trimEnd();
        const pem = new TextEncoder().encode(`-----BEGIN PRIVATE KEY-----\n${b64}\n-----END PRIVATE KEY-----\n`);
        const disk = new Uint8Array(part), mark = new TextEncoder().encode(MARK);
        const pos = disk.findIndex((_, i) => mark.every((m, j) => disk[i + j] === m));
        if (pos < 0 || pem.length > SLOT) throw new Error("no room for the key");
        disk.fill(10, pos, pos + SLOT); /* newlines after the key */
        disk.set(pem, pos);
        return { part: info.part, url: URL.createObjectURL(new Blob([disk])) };
    }
    const key_ready = make_key().catch(e => (console.warn("Kestrel: no signing key made here:", e), null));
    const { open, send: xhr_send } = XMLHttpRequest.prototype;
    XMLHttpRequest.prototype.open = function (method, url, ...rest) {
        this.kestrel = { method, url: String(url), rest, headers: [] };
        return open.call(this, method, url, ...rest);
    };
    XMLHttpRequest.prototype.send = function (body) {
        const k = this.kestrel;
        if (!k || !/kestrel-web-\d+-\d+\.img\.zst/.test(k.url)) return xhr_send.call(this, body);
        key_ready.then(made => {
            if (made && k.url.split("?")[0].endsWith(made.part)) {
                const type = this.responseType;
                open.call(this, k.method, made.url, true);
                this.responseType = type;
            }
            xhr_send.call(this, body);
        });
    };
})();
