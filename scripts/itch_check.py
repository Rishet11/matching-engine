#!/usr/bin/env python3
"""Independent pure-Python ITCH 5.0 book builder used to cross-check the C++ replay.

Deliberately shares NOTHING with the C++ code base: message layouts are written here as
field lists (sizes derived by summing them, not copied from the C++ table), the book is a
plain dict-of-dicts (price -> shares per stock/side) plus a dict of live orders, and
top-of-book is computed with max()/min() over the dict keys at checkpoints.

It reads a raw (uncompressed) length-prefixed ITCH file - normally a prefix cut by
itch_slice - or a .gz file, and writes
  * a snapshot TSV at every `--checkpoint-every` messages (and at the end), in the same
    column layout as `itch_replay --snapshot`:
      idx symbol bid_px bid_qty ask_px ask_qty orders bid_shares ask_shares bid_levels ask_levels
  * per-type message counts (`--counts`), type<TAB>count, ending with TOTAL
At every checkpoint it also recomputes all level totals from the order table and asserts
they equal the incrementally maintained ones (self-check of this script).

usage: itch_check.py INPUT --checkpoint-every N --snapshot OUT.tsv --counts OUT.tsv [--max-messages N]
"""
import argparse
import gzip
import struct
import sys
import time
from collections import defaultdict

# ---- ITCH 5.0 layouts, as (field, size-in-bytes) lists straight from the specification ----
HDR = [("type", 1), ("locate", 2), ("tracking", 2), ("timestamp", 6)]
LAYOUT = {
    "S": HDR + [("event_code", 1)],
    "R": HDR + [("stock", 8), ("market_category", 1), ("financial_status", 1), ("round_lot_size", 4),
                ("round_lots_only", 1), ("issue_classification", 1), ("issue_subtype", 2), ("authenticity", 1),
                ("short_sale_threshold", 1), ("ipo_flag", 1), ("luld_tier", 1), ("etp_flag", 1),
                ("etp_leverage", 4), ("inverse", 1)],
    "H": HDR + [("stock", 8), ("trading_state", 1), ("reserved", 1), ("reason", 4)],
    "Y": HDR + [("stock", 8), ("reg_sho_action", 1)],
    "L": HDR + [("mpid", 4), ("stock", 8), ("primary", 1), ("mode", 1), ("state", 1)],
    "V": HDR + [("level1", 8), ("level2", 8), ("level3", 8)],
    "W": HDR + [("level", 1)],
    "K": HDR + [("stock", 8), ("release_time", 4), ("qualifier", 1), ("price", 4)],
    "J": HDR + [("stock", 8), ("ref_price", 4), ("upper", 4), ("lower", 4), ("extension", 4)],
    "h": HDR + [("stock", 8), ("market_code", 1), ("halt_action", 1)],
    "A": HDR + [("ref", 8), ("side", 1), ("shares", 4), ("stock", 8), ("price", 4)],
    "F": HDR + [("ref", 8), ("side", 1), ("shares", 4), ("stock", 8), ("price", 4), ("attribution", 4)],
    "E": HDR + [("ref", 8), ("shares", 4), ("match", 8)],
    "C": HDR + [("ref", 8), ("shares", 4), ("match", 8), ("printable", 1), ("price", 4)],
    "X": HDR + [("ref", 8), ("shares", 4)],
    "D": HDR + [("ref", 8)],
    "U": HDR + [("old_ref", 8), ("new_ref", 8), ("shares", 4), ("price", 4)],
    "P": HDR + [("ref", 8), ("side", 1), ("shares", 4), ("stock", 8), ("price", 4), ("match", 8)],
    "Q": HDR + [("shares", 8), ("stock", 8), ("cross_price", 4), ("match", 8), ("cross_type", 1)],
    "B": HDR + [("match", 8)],
    "I": HDR + [("paired", 8), ("imbalance", 8), ("direction", 1), ("stock", 8), ("far", 4), ("near", 4),
                ("current_ref", 4), ("cross_type", 1), ("variation", 1)],
    "N": HDR + [("stock", 8), ("interest_flag", 1)],
    "O": HDR + [("stock", 8), ("open_eligibility", 1), ("min_price", 4), ("max_price", 4), ("near_price", 4),
                ("near_time", 8), ("lower_collar", 4), ("upper_collar", 4)],
}
EXPECTED_LEN = {ord(t): sum(sz for _, sz in f) for t, f in LAYOUT.items()}

# Decoders for the messages that matter (offsets skip the 1-byte type; all fields big-endian).
S_ADD = struct.Struct(">HH6xQcI8xI")   # locate tracking ts ref side shares stock price
S_EXEC = struct.Struct(">HH6xQI")      # locate tracking ts ref shares   (E and C share this prefix)
S_DEL = struct.Struct(">HH6xQ")        # locate tracking ts ref
S_REPL = struct.Struct(">HH6xQQII")    # locate tracking ts old new shares price
S_DIR = struct.Struct(">HH6x8s")       # locate tracking ts stock

T_A, T_F, T_E, T_C, T_X, T_D, T_U, T_R = (ord(c) for c in "AFECXDUR")
BUY, SELL = 0, 1


def open_input(path):
    return gzip.open(path, "rb") if path.endswith(".gz") else open(path, "rb", buffering=0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("--checkpoint-every", type=int, default=0)
    ap.add_argument("--snapshot", required=True)
    ap.add_argument("--counts", required=True)
    ap.add_argument("--max-messages", type=int, default=0)
    args = ap.parse_args()

    counts = [0] * 256
    size_mismatch = 0
    anomalies = defaultdict(int)
    names = {}                          # locate -> symbol (from 'R')
    orders = {}                         # ref -> [locate, side, price, shares]
    levels = {}                         # (locate*2 + side) -> {price: shares}

    def snapshot(out, idx):
        # Recompute level totals from the order table and compare with the incremental ones.
        recomputed = defaultdict(lambda: defaultdict(int))
        n_orders = defaultdict(int)
        for loc, side, px, sh in orders.values():
            recomputed[loc * 2 + side][px] += sh
            n_orders[loc] += 1
        for key, lv in levels.items():
            if lv != recomputed.get(key, {}):
                raise SystemExit(f"internal inconsistency in level table for key {key} at message {idx}")
        for key, lv in recomputed.items():
            if lv != levels.get(key, {}):
                raise SystemExit(f"internal inconsistency (missing level table) for key {key} at message {idx}")
        for loc in sorted(names, key=lambda l: (names[l], l)):
            if n_orders.get(loc, 0) == 0:
                continue
            bids = levels.get(loc * 2 + BUY) or {}
            asks = levels.get(loc * 2 + SELL) or {}
            bp = max(bids) if bids else 0
            ap_ = min(asks) if asks else 0
            out.write("%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\n" % (
                idx, names[loc], bp, bids[bp] if bids else 0, ap_, asks[ap_] if asks else 0,
                n_orders[loc], sum(bids.values()), sum(asks.values()), len(bids), len(asks)))

    snap = open(args.snapshot, "w")
    idx = 0
    t0 = time.time()
    every = args.checkpoint_every
    CH = 1 << 26
    leftover = b""
    f = open_input(args.input)
    done = False
    while not done:
        chunk = f.read(CH)
        if not chunk and not leftover:
            break
        buf = leftover + chunk if leftover else chunk
        n = len(buf)
        pos = 0
        while pos + 2 <= n:
            ln = (buf[pos] << 8) | buf[pos + 1]
            end = pos + 2 + ln
            if end > n:
                break
            p = pos + 3                  # first byte after the type byte
            t = buf[pos + 2]
            pos = end
            idx += 1
            counts[t] += 1
            if ln != EXPECTED_LEN.get(t):
                size_mismatch += 1
                continue
            if t == T_A or t == T_F:
                loc, _trk, ref, side, shares, price = S_ADD.unpack_from(buf, p)
                if side != b"B" and side != b"S":
                    anomalies["bad_side"] += 1
                elif shares == 0:
                    anomalies["zero_shares_add"] += 1
                elif ref in orders:
                    anomalies["duplicate_ref"] += 1
                else:
                    s = BUY if side == b"B" else SELL
                    orders[ref] = [loc, s, price, shares]
                    key = loc * 2 + s
                    lv = levels.get(key)
                    if lv is None:
                        lv = levels[key] = {}
                    lv[price] = lv.get(price, 0) + shares
            elif t == T_D:
                ref = S_DEL.unpack_from(buf, p)[2]
                o = orders.pop(ref, None)
                if o is None:
                    anomalies["unknown_ref"] += 1
                else:
                    lv = levels[o[0] * 2 + o[1]]
                    left = lv[o[2]] - o[3]
                    if left:
                        lv[o[2]] = left
                    else:
                        del lv[o[2]]
            elif t == T_E or t == T_C or t == T_X:
                _loc, _trk, ref, shares = S_EXEC.unpack_from(buf, p)
                o = orders.get(ref)
                if o is None:
                    anomalies["unknown_ref"] += 1
                else:
                    lv = levels[o[0] * 2 + o[1]]
                    if shares >= o[3]:
                        if shares > o[3]:
                            anomalies["over_reduce"] += 1
                        del orders[ref]
                        left = lv[o[2]] - o[3]
                    else:
                        o[3] -= shares
                        left = lv[o[2]] - shares
                    if left:
                        lv[o[2]] = left
                    else:
                        del lv[o[2]]
            elif t == T_U:
                _loc, _trk, old, new, shares, price = S_REPL.unpack_from(buf, p)
                o = orders.pop(old, None)
                if o is None:
                    anomalies["unknown_ref"] += 1
                else:
                    lv = levels[o[0] * 2 + o[1]]
                    left = lv[o[2]] - o[3]
                    if left:
                        lv[o[2]] = left
                    else:
                        del lv[o[2]]
                    if shares == 0:
                        anomalies["zero_shares_add"] += 1
                    elif new in orders:
                        anomalies["duplicate_ref"] += 1
                    else:
                        orders[new] = [o[0], o[1], price, shares]
                        lv = levels.get(o[0] * 2 + o[1])
                        if lv is None:
                            lv = levels[o[0] * 2 + o[1]] = {}
                        lv[price] = lv.get(price, 0) + shares
            elif t == T_R:
                loc, _trk, stock = S_DIR.unpack_from(buf, p)
                names[loc] = stock.decode("ascii").rstrip(" ")
            if every and idx % every == 0:
                snapshot(snap, idx)
                print(f"  [{time.time() - t0:7.1f}s] {idx:,} messages, {len(orders):,} live orders", file=sys.stderr, flush=True)
            if args.max_messages and idx >= args.max_messages:
                done = True
                break
        leftover = buf[pos:]
        if not chunk:
            break
    snapshot(snap, idx)          # final snapshot, same convention as the C++ tool
    snap.close()

    with open(args.counts, "w") as out:
        for t in range(256):
            if counts[t]:
                out.write("%s\t%d\n" % (chr(t), counts[t]))
        out.write("TOTAL\t%d\n" % idx)
    dt = time.time() - t0
    print(f"messages={idx:,} size_mismatches={size_mismatch} anomalies={dict(anomalies)} "
          f"live_orders_final={len(orders):,} leftover_bytes={len(leftover)} elapsed={dt:.1f}s ({idx / dt / 1e6:.2f} Mmsg/s)",
          file=sys.stderr)


if __name__ == "__main__":
    main()
