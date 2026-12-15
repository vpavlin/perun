import type { CatchupMsg } from "./catchup.js";
export interface PaceConfig {
    minMs?: number;
    activeMs?: number;
    emptyMs?: number;
    maxMs?: number;
}
export declare class Pacer {
    private rnd;
    readonly minMs: number;
    readonly activeMs: number;
    readonly emptyMs: number;
    readonly maxMs: number;
    private start;
    private len;
    private fireAt;
    private done;
    private heard;
    private seen;
    constructor(cfg?: PaceConfig, rnd?: () => number);
    private begin;
    private shrink;
    /** Joined, reconnected, or the user asked: rounds are frequent again. */
    reset(now: number): void;
    /** My log gained an event (mine or a peer's). */
    changed(now: number): void;
    /** A peer's root fingerprint matched my log: it spoke for me in this interval. */
    heardSame(): void;
    /** A peer's root fingerprint differs. A peer that can never agree (it lacks a key, say)
     *  repeats the same fingerprints, so each one only speeds us up once. */
    heardDifferent(msg: CatchupMsg, now: number): void;
    /** Call on every tick. True = publish buildInitial() now. */
    due(now: number, empty?: boolean): boolean;
}
/** Ids handled a moment ago: don't ask for, or serve, the same event twice because several
 *  peers answered one round. */
export declare class Recent {
    readonly ttlMs: number;
    private at;
    constructor(ttlMs?: number);
    /** The ids not seen within ttlMs; they count as seen from now on. */
    fresh(ids: string[], now: number): string[];
}
