export class Pacer {
    rnd;
    minMs;
    activeMs;
    emptyMs;
    maxMs;
    start = 0;
    len = 0; // 0 = not started
    fireAt = 0;
    done = false;
    heard = false;
    seen = []; // disagreeing rounds we already reacted to
    constructor(cfg = {}, rnd = Math.random) {
        this.rnd = rnd;
        this.minMs = cfg.minMs ?? 15_000;
        this.activeMs = cfg.activeMs ?? 60_000;
        this.emptyMs = cfg.emptyMs ?? 60_000;
        this.maxMs = cfg.maxMs ?? 600_000;
    }
    begin(now, len) {
        this.start = now;
        this.len = len;
        this.fireAt = now + len / 2 + Math.floor((this.rnd() * len) / 2);
        this.done = false;
        this.heard = false;
    }
    shrink(now, to) {
        if (this.len === 0 || this.len > to)
            this.begin(now, to);
    }
    /** Joined, reconnected, or the user asked: rounds are frequent again. */
    reset(now) {
        this.seen = [];
        this.begin(now, this.minMs);
    }
    /** My log gained an event (mine or a peer's). */
    changed(now) {
        this.shrink(now, this.activeMs);
    }
    /** A peer's root fingerprint matched my log: it spoke for me in this interval. */
    heardSame() {
        this.heard = true;
    }
    /** A peer's root fingerprint differs. A peer that can never agree (it lacks a key, say)
     *  repeats the same fingerprints, so each one only speeds us up once. */
    heardDifferent(msg, now) {
        const key = msg.from + "|" + (msg.t === "fp" ? msg.fps.join() : "");
        if (this.seen.includes(key))
            return;
        this.seen.push(key);
        if (this.seen.length > 32)
            this.seen.shift();
        this.shrink(now, this.minMs);
    }
    /** Call on every tick. True = publish buildInitial() now. */
    due(now, empty = false) {
        if (this.len === 0 || now < this.start)
            this.begin(now, this.minMs);
        let fire = false;
        if (!this.done && now >= this.fireAt) {
            this.done = true;
            fire = !this.heard;
        }
        if (now >= this.start + this.len)
            this.begin(now, Math.min(this.len * 2, empty ? this.emptyMs : this.maxMs));
        return fire;
    }
}
/** Ids handled a moment ago: don't ask for, or serve, the same event twice because several
 *  peers answered one round. */
export class Recent {
    ttlMs;
    at = new Map();
    constructor(ttlMs = 10_000) {
        this.ttlMs = ttlMs;
    }
    /** The ids not seen within ttlMs; they count as seen from now on. */
    fresh(ids, now) {
        for (const [id, t] of this.at)
            if (now - t >= this.ttlMs || now < t)
                this.at.delete(id);
        const out = [];
        for (const id of ids)
            if (!this.at.has(id)) {
                this.at.set(id, now);
                out.push(id);
            }
        return out;
    }
}
