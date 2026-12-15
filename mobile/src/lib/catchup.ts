// loam-sync RBSR catch-up for Perun's annotation log (mirrors perun_core's C++;
// docs/adr/0001). The annotation WIRE is unchanged — we add only a SYNC_REQ control
// frame carrying catchup fp/ids/need messages, so a cold / rejoined / restarted peer
// reconciles the whole annotation log by set-difference instead of relying on live push.
//
// perun/mobile is the first TS consumer of loam-sync's catchup — it imports the
// vendored dist (src/lib/loam-sync) directly; buildInitial/respond are byte-parity
// with the C++ header the hub/desktop run.
import AsyncStorage from "@react-native-async-storage/async-storage";
import { AppState } from "react-native";
import { buildInitial, respond, isRoot } from "./loam-sync/catchup.js";
import { Pacer, Recent } from "./loam-sync/pace.js";
import type { CatchupMsg } from "./loam-sync/catchup";
import type { Event } from "./loam-sync/event";
import { sendEnvelope, getDeviceId } from "./delivery";

// The RAW annotation event log across ALL runs (every kind incl edit/delete), each
// wrapped as a loam-sync Event keyed by a.id, ordered by createdAt. RBSR diffs this
// set; the app's fold (applyTombstones) derives the displayed state from it.
async function annEvents(): Promise<Event[]> {
  let keys: readonly string[];
  try {
    keys = await AsyncStorage.getAllKeys();
  } catch {
    return [];
  }
  const out: Event[] = [];
  for (const k of keys) {
    if (!k.startsWith("perun:ann:")) continue;
    let raw: string | null;
    try {
      raw = await AsyncStorage.getItem(k);
    } catch {
      continue;
    }
    if (!raw) continue;
    let list: unknown;
    try {
      list = JSON.parse(raw);
    } catch {
      continue;
    }
    if (!Array.isArray(list)) continue;
    for (const a of list as Array<Record<string, unknown>>) {
      if (!a || typeof a.id !== "string") continue;
      const wall =
        typeof a.createdAt === "number" ? a.createdAt : typeof a.t === "number" ? a.t : 0;
      const dev = typeof a.author === "string" ? a.author : "";
      // payload = the WIRE shape: drop the local-only `synced` flag, or a catch-up serve
      // would emit different bytes than the original send of the same annotation.
      const { synced: _local, ...wire } = a;
      out.push({ v: 1, id: a.id, type: "ANNOTATION", hlc: { wall, ctr: 0, dev }, dev, payload: wire });
    }
  }
  return out;
}

// Paced rounds (loam-sync ADR 0021): under RLN every publish comes out of one per-device budget
// shared by every app, so the log opens a round when its Pacer (Trickle) says so — every
// 7.5–15 s after a start/sync/foreground/change, backing off to one per 10 min (1 min while the
// log is empty), skipped when a peer already said the same — instead of a fixed 0/3/10/25 s
// ladder per start/sync. Recent dedupes the ids we ask for / serve when several peers answer.
const pace = new Pacer();
const asked = new Recent();
const served = new Recent();
let nonEmpty = false; // the log never shrinks back to empty; reading it parses every run

/** Publish our annotation-log fingerprint; peers (esp. the hub) serve what we lack. */
export async function sendSyncReq(): Promise<void> {
  const from = await getDeviceId();
  const evs = await annEvents();
  if (evs.length) nonEmpty = true;
  await sendEnvelope({ v: 1, type: "SYNC_REQ", msg: buildInitial(evs, from) });
}

// Round-opening requests (a root fp — what buildInitial sends) answered per peer at most once
// per OPEN_THROTTLE_MS, or a few devices fill the mesh with duplicate serves. Sub-range
// fp/ids/need messages (the rest of a round already under way) are never throttled.
const OPEN_THROTTLE_MS = 10000;
const lastOpenAnswer = new Map<string, number>();
function throttledOpener(m: CatchupMsg): boolean {
  if (!isRoot(m)) return false;
  const now = Date.now();
  const last = lastOpenAnswer.get(m.from) ?? 0;
  if (now - last < OPEN_THROTTLE_MS) return true;
  lastOpenAnswer.set(m.from, now);
  return false;
}

/** Respond to an incoming fp/ids/need: serve annotations the peer lacks + range replies.
 *  Replies are addressed to the asker; a frame addressed to somebody else is ignored. */
export async function onSyncReq(msg: unknown): Promise<void> {
  if (!msg || typeof msg !== "object") return;
  if (throttledOpener(msg as CatchupMsg)) return;
  const me = await getDeviceId();
  const now = Date.now();
  const step = respond(await annEvents(), msg as CatchupMsg, me);
  if (isRoot(msg)) {
    // A peer's round that matches our log speaks for us this interval; one that differs
    // means somebody is behind, so rounds get frequent again.
    if (step.replies.length || step.serve.length) pace.heardDifferent(msg as CatchupMsg, now);
    else pace.heardSame();
  }
  const serveIds = new Set(served.fresh(step.serve.map((e) => e.id), now));
  for (const e of step.serve) {
    if (!serveIds.has(e.id)) continue;
    // serve over the normal ANNOTATION wire (deterministic seal → dedups on the receiver)
    await sendEnvelope({ v: 1, type: "ANNOTATION", a: (e as Event).payload });
  }
  for (const r of step.replies) {
    if (r.t === "need") {
      r.ids = asked.fresh(r.ids, now); // another peer's answer is already on its way
      if (!r.ids.length) continue;
    }
    await sendEnvelope({ v: 1, type: "SYNC_REQ", msg: r });
  }
}

/** The annotation log gained an event (ours or a peer's): rounds get more frequent. */
export function catchupChanged(): void {
  pace.changed(Date.now());
}

// A 5 s tick asks the Pacer; foreground only (no battery/data in the background).
const PACE_TICK_MS = 5000;
let tick: ReturnType<typeof setInterval> | null = null;
let tickBusy = false;

/**
 * Open a round now and keep rounds frequent until converged (node start, run sync,
 * foreground). Starts the paced tick on first use; a lost first request is covered by
 * the Pacer's early rounds.
 */
export function catchupNow(): void {
  pace.reset(Date.now());
  void sendSyncReq().catch(() => {});
  if (tick) return;
  tick = setInterval(() => {
    if (tickBusy || AppState.currentState !== "active") return;
    tickBusy = true;
    (async () => {
      const now = Date.now();
      if (!nonEmpty && (await annEvents()).length) nonEmpty = true;
      if (pace.due(now, !nonEmpty)) await sendSyncReq();
    })().catch(() => {}).finally(() => { tickBusy = false; });
  }, PACE_TICK_MS);
}

/** Stop the paced tick (annotation receive stopped). */
export function stopCatchup(): void {
  if (tick) clearInterval(tick);
  tick = null;
}
