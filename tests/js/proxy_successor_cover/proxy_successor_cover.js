// A dead proxy whose successor was released before its second weak pass ran
// must not let go of an allocation that has since come to cover its address:
// liballocs detaches the policy from whatever allocation contains the address.
// Allocation drives a collection whose first pass takes the old proxy out of
// the cache and whose second pass is posted (V8 13.6); the JS right after it
// makes and releases the successor and makes the cover, and gc() runs the late
// pass. A canary C has freed dies with the old proxy (each holds the other
// under a symbol, which proxies store as plain properties, so one collection
// takes both); its free happens in its second pass, which runs in the same
// batch as the old proxy's. Marking that finished inside the window would run
// the batch early.
require("v8").setFlagsFromString("--no-incremental-marking");
const allocs = require(process.env.V8PROXY_MODULE);
const fixtures = process.env.PYCALLOCS_TEST_LIBS;

const s = allocs.load(fixtures + "/successor/successor.so");

const seen = new WeakSet();
const peer = Symbol();
function make() {
    const p = s.make_neighbours(), q = s.make_canary();
    p[peer] = q;
    q[peer] = p;
    seen.add(p);
    s.free_canary();
}
// a frame of its own, so that no stale register keeps the old proxy alive
function renewed() { return !seen.has(s.kept_big()); }
function successor() {
    const ring = [];
    for (let i = 0; i < 100000; i++) {
        if (renewed()) return s.kept_big();
        ring[i & 1] = new Array(8192);
    }
}

gc(); // no marking under way
make();
successor().release();
const n = s.cover();
n.value = 99;
const pending = !s.canary_freed();
gc();
console.log(pending, s.canary_freed());
console.log(s.covers());

// C frees the cover; JS's n still holds it
s.free_cover(); s.scribble();
console.log(n.value);
