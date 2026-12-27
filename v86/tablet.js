/* A pointing device that knows positions, for the web version (KST-239);
 * loaded right after the emulator.
 *
 * The emulated PC has only a PS/2 mouse, which reports movements: whenever one
 * is lost, Kestrel's pointer is somewhere else than the visitor's. This plugs
 * in a virtio tablet as well (virtio 1.2, 5.8 "Input Device"; Linux:
 * virtio_input, Kestrel: runtime/platform/kms/kms.c, DEV_ABS). It says where
 * the pointer is, so the two are at the same place by definition.
 *
 * The emulator has a general virtio device, made for its own network card and
 * others; the names below are those of its packed file, which is pinned by its
 * SHA-256 (build-web.sh). Its never used virtio balloon lends slot and ports.
 *
 *   kestrel_tablet.report(x, y, buttons)   x, y: 0..1; buttons as MouseEvent's */
(() => {
    "use strict";
    if (new URLSearchParams(location.search).get("profile") !== "kestrel") return;
    /* global Wf, Hf, A, If, Jf, Pf, Qf, Rf, Of */
    const VMwareMouse = Wf, VirtIO = Hf, register_read = A;
    const has_request = If, pop_request = Jf, set_blob = Pf, push_reply = Qf, flush_replies = Rf, is_configured = Of;

    const EV_SYN = 0, EV_KEY = 1, EV_REL = 2, EV_ABS = 3, BTN_LEFT = 0x110;
    const MAX = 65535, CONFIG = 0xD600;

    /* ---- what the device says about itself ------------------------------- */
    const config = new Uint8Array(256), view = new DataView(config.buffer);
    function describe() { /* config[0], [1]: what the driver asks for; [2]: the answer's size; from 8: the answer */
        const what = config[0], sub = config[1];
        config.fill(0, 2);
        const bits = (...list) => { for (const b of list) config[8 + (b >> 3)] |= 1 << (b & 7), config[2] = Math.max(config[2], (b >> 3) + 1); };
        if (what === 0x01) { /* name */
            const name = new TextEncoder().encode("Kestrel web tablet");
            config.set(name, 8), config[2] = name.length;
        } else if (what === 0x03) { /* bus (virtual), vendor, product, version */
            [6, 0x0627, 1, 1].forEach((v, i) => view.setUint16(8 + 2 * i, v, true)), config[2] = 8;
        } else if (what === 0x11) { /* the events it has */
            if (sub === EV_KEY) bits(BTN_LEFT, BTN_LEFT + 1, BTN_LEFT + 2);
            if (sub === EV_ABS) bits(0, 1);
        } else if (what === 0x12 && sub < 2) { /* the range of x and y */
            view.setUint32(12, MAX, true), config[2] = 20;
        }
    }

    /* ---- reports ---------------------------------------------------------- */
    let dev = null;
    const ready = () => !!dev && (dev.j & 4) !== 0 && !!is_configured(dev.aa[0]); /* the driver says: running */
    let next = [];               /* reports to go out; a movement replaces the one before it */
    let events = [];             /* the rest of the report going out */
    let last = null, sent = 0, odd = 0, settle = 0;
    function encode(r) {
        /* Linux passes on only what changed: the last bit (1/64 of a pixel)
         * always does, so every report carries the whole position */
        odd ^= 1;
        events.push([EV_ABS, 0, r.x + odd], [EV_ABS, 1, r.y + odd]);
        for (let i = 0; i < 3; i++) if ((r.buttons ^ sent) >> i & 1) events.push([EV_KEY, BTN_LEFT + i, r.buttons >> i & 1]);
        events.push([EV_SYN, 0, 0]);
        sent = r.buttons;
    }
    function pump() {
        if (!ready()) return;
        const q = dev.aa[0];
        let any = false;
        while ((events.length || next.length) && has_request(q)) {
            if (!events.length) encode(next.shift());
            const [type, code, value] = events.shift(), buffer = pop_request(q), b = new Uint8Array(8), v = new DataView(b.buffer);
            v.setUint16(0, type, true), v.setUint16(2, code, true), v.setInt32(4, value, true);
            set_blob(buffer, b);
            push_reply(q, buffer);
            any = true;
        }
        if (any) flush_replies(q);
    }
    function add(r) {
        const before = next[next.length - 1];
        if (before && before.buttons === r.buttons) next.pop();
        next.push(last = r);
        if (!ready()) next = [{ x: r.x, y: r.y, buttons: 0 }]; /* Kestrel is still starting: only where it is */
        pump();
    }
    self.kestrel_tablet = {
        report(x, y, buttons) {
            const place = v => Math.max(0, Math.min(MAX, Math.ceil(v * MAX)));
            add({ x: place(x), y: place(y), buttons });
            /* once more at rest: a Kestrel too busy to read may have missed it */
            clearTimeout(settle);
            settle = setTimeout(() => add(last), 250);
        },
        get ready() { return ready(); }
    };

    /* ---- the device: made along with the emulator's own ------------------- */
    function plug(cpu) {
        const byte = i => ({ bytes: 1, name: "config" + i, read: () => config[i],
                             write: v => { if (i < 2) config[i] = v, describe(); } });
        dev = new VirtIO(cpu, {
            name: "virtio-input", vb: 0x0B << 3, Ae: 0x1052, kg: 18, zj: 9, Dj: 0x80, /* slot, id, subsystem, class */
            ye: { gb: 0xD800, aa: [{ ib: 64, pb: 0 }, { ib: 64, pb: 1 }], features: [32],
                  uh: () => {} },
            notification: { gb: 0xD900, Qg: false, Eg: [
                () => pump(), /* new buffers for events */
                () => {       /* events for the device (lights): none here */
                    const q = dev.aa[1];
                    while (has_request(q)) push_reply(q, pop_request(q));
                    flush_replies(q);
                }] },
            fc: { gb: 0xD700 },
            Tf: { gb: CONFIG, Nc: Array.from({ length: 136 }, (_, i) => byte(i)) }
        });
        /* the driver reads numbers of 2 and 4 bytes, too */
        for (let i = 8; i < 136; i += 2)
            register_read(cpu.G, CONFIG + i, dev, undefined, () => view.getUint16(i, true), i % 4 ? undefined : () => view.getInt32(i, true));
    }
    self.Wf = function (cpu, bus) {
        plug(cpu);
        return new VMwareMouse(cpu, bus);
    };
})();
