#!/usr/bin/env python3
"""Mutation check: prove the differential/shadow-model tests can actually fail.

For each mutation, copy include/ to a temp dir, inject one deliberate bug into the
optimized engine's headers, build tests/difftest_main.cpp against the mutated
copy and run a short differential run. Every mutant must be KILLED (non-zero
exit status). Usage: scripts/mutation_check.py [--orders 200000]
"""
import argparse, os, shutil, signal, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (description, file relative to include/, old text, new text)
MUTATIONS = [
    ("fill executes at taker limit price instead of maker price", "me/matcher.hpp",
     "sink.on_event(Event::fill(id, maker.id, side, px, f));", "sink.on_event(Event::fill(id, maker.id, side, limit == 0 || limit == ~Price{0} ? px : limit, f));"),
    ("crossing test off by one (px >= limit stops, i.e. equal prices do not trade)", "me/matcher.hpp",
     "if (buy ? px > limit : px < limit) break;", "if (buy ? px >= limit : px <= limit) break;"),
    ("LIFO instead of FIFO within a level (intrusive queue pushes at head)", "me/storage/order_queue.hpp",
     "      n->next = nullptr;\n      n->prev = tail_;\n      if (tail_) tail_->next = n;\n      else head_ = n;\n      tail_ = n;\n      return n;",
     "      n->prev = nullptr;\n      n->next = head_;\n      if (head_) head_->prev = n;\n      else tail_ = n;\n      head_ = n;\n      return n;"),
    ("cancel forgets to reduce level total", "me/matcher.hpp",
     "    lvl.total -= r.qty;\n    resting_[idx(r.side)] -= r.qty;", "    resting_[idx(r.side)] -= r.qty;"),
    ("partial maker fill forgets to reduce the maker's quantity", "me/matcher.hpp",
     "          maker.qty -= f;\n", "          // maker.qty -= f;\n"),
    ("array levels: best level not recomputed when it empties", "me/storage/levels.hpp",
     "    if (i == best_[si]) best_[si] = (s == Side::Buy) ? bm_[si].find_last() : bm_[si].find_first();", "    if (false) best_[si] = 0;"),
    ("flat hash map: backward-shift condition inverted (loses colliding keys)", "me/flat_hash_map.hpp",
     "const bool movable = (i <= j) ? (h <= i || h > j) : (h <= i && h > j);", "const bool movable = (i <= j) ? (h > i && h <= j) : (h > i || h <= j);"),
    ("modify keeps time priority when only the quantity changes (not re-queued)", "me/matcher.hpp",
     "    const Removed r = remove(*hp);\n    sink.on_event(Event::cancelled(c.id, r.side, r.price, r.qty, CancelReason::Replaced));\n    const Qty left",
     "    if (c.price == (**hp).price && c.qty < (**hp).qty) {\n      Node& n = **hp;\n      const Qty old = n.qty;\n      Level& l = levels_.get(n.side, n.price);\n      l.total -= old - c.qty;\n      resting_[idx(n.side)] -= old - c.qty;\n      n.qty = c.qty;\n      sink.on_event(Event::cancelled(c.id, n.side, n.price, old, CancelReason::Replaced));\n      sink.on_event(Event::rested(c.id, n.side, n.price, c.qty, ++seq_));\n      return;\n    }\n    const Removed r = remove(*hp);\n    sink.on_event(Event::cancelled(c.id, r.side, r.price, r.qty, CancelReason::Replaced));\n    const Qty left"),
    ("IOC remainder rests instead of being cancelled", "me/matcher.hpp",
     "      case CmdType::Ioc:\n        sink.on_event(Event::cancelled(c.id, c.side, c.price, left, CancelReason::IocRemainder));\n        break;",
     "      case CmdType::Ioc:\n        rest(c.side, c.price, c.id, left, sink);\n        break;"),
    ("market remainder reported with wrong quantity", "me/matcher.hpp",
     "sink.on_event(Event::cancelled(c.id, c.side, 0, left, CancelReason::MarketRemainder));", "sink.on_event(Event::cancelled(c.id, c.side, 0, c.qty, CancelReason::MarketRemainder));"),
    ("duplicate id check missing for market orders", "me/matcher.hpp",
     "    if (ids_.find(c.id)) return reject(sink, c, RejectReason::DuplicateId);", "    if (!market && ids_.find(c.id)) return reject(sink, c, RejectReason::DuplicateId);"),
    ("object pool: freed node is not unlinked from id map (stale handle)", "me/matcher.hpp",
     "          ids_.erase(maker.id);\n          lvl->q.pop_front(ctx_);", "          lvl->q.pop_front(ctx_);"),
]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--orders", type=int, default=200000)
    ap.add_argument("--cxx", default="g++")
    args = ap.parse_args()
    survivors = []
    with tempfile.TemporaryDirectory() as tmp:
        for n, (desc, rel, old, new) in enumerate(MUTATIONS, 1):
            inc = os.path.join(tmp, f"inc{n}")
            shutil.copytree(os.path.join(ROOT, "include"), inc)
            path = os.path.join(inc, rel)
            src = open(path).read()
            if old not in src:
                print(f"[{n:2}] BAD MUTATION (pattern not found): {desc}")
                survivors.append(desc)
                continue
            open(path, "w").write(src.replace(old, new, 1))
            exe = os.path.join(tmp, f"difftest{n}")
            cc = subprocess.run([args.cxx, "-std=c++20", "-O1", "-I", inc, "-I", os.path.join(ROOT, "tests"),
                                 os.path.join(ROOT, "tests", "difftest_main.cpp"), "-o", exe],
                                capture_output=True, text=True)
            if cc.returncode != 0:
                print(f"[{n:2}] COMPILE ERROR in mutant: {desc}\n{cc.stderr[:600]}")
                survivors.append(desc)
                continue
            run = subprocess.run([exe, "--orders", str(args.orders), "--seed", "1"], capture_output=True, text=True)
            killed = run.returncode != 0
            first = next((l for l in run.stdout.splitlines() if l.startswith("FAILED")), "")
            if run.returncode < 0:  # died from a signal (crash / abort): a kill, but not by a differential mismatch
                try:
                    how = f"killed by signal {-run.returncode} ({signal.Signals(-run.returncode).name})"
                except ValueError:
                    how = f"killed by signal {-run.returncode}"
            else:
                how = f"exit code {run.returncode}"
            if not first and killed:
                tail = (run.stderr.strip().splitlines() or run.stdout.strip().splitlines() or [""])[-1]
                first = f"no differential mismatch reported; process {how}" + (f"; last output: {tail}" if tail else "")
            print(f"[{n:2}] {'KILLED  ' if killed else 'SURVIVED'} ({how}) {desc}\n       {first[:200]}")
            if not killed:
                survivors.append(desc)
    print(f"\n{len(MUTATIONS) - len(survivors)}/{len(MUTATIONS)} mutants killed")
    sys.exit(1 if survivors else 0)

if __name__ == "__main__":
    main()
