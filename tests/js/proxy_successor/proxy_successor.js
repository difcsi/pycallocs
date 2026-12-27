// A proxy made while its object's previous proxy awaits finalization holds the
// object by itself: the dead proxy's finalizer must not drop the live one's
// hold. A collection's first weak pass takes a dead proxy out of the cache;
// its second pass, which detaches, runs only in a later task or at the next
// collection. gc() would run both at once, so allocation drives a collection
// here, and a proxy made right after it is a new one. This relies on a
// non-forced GC posting the second pass (V8 13.6): on a V8 that runs it inline,
// the test passes without testing anything.
const allocs = require(process.env.V8PROXY_MODULE);
const fixtures = process.env.PYCALLOCS_TEST_LIBS;

const s = allocs.load(fixtures + "/successor/successor.so");

const seen = new WeakSet();
function make() { seen.add(s.make_cell(42)); }
// a frame of its own, so that no stale register keeps the old proxy alive
function renewed() { return !seen.has(s.kept_cell()); }
function successor() {
    const ring = [];
    for (let i = 0; i < 100000; i++) {
        if (renewed()) return s.kept_cell();
        ring[i & 15] = new Array(8192);
    }
}

make();
(async () => {
    const cell = successor();
    console.log(cell !== undefined);
    await new Promise(setImmediate);
    gc();
    await new Promise(setImmediate);

    // C drops its reference; the live proxy still holds the object
    console.log(s.free_kept(), cell.value);
})();
