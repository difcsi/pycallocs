// A proxy of an element keeps its object alive after C frees it, and does not
// let go of an object another proxy still holds.
const allocs = require(process.env.V8PROXY_MODULE);
const fixtures = process.env.PYCALLOCS_TEST_LIBS;

const m = allocs.load(fixtures + "/inner_hold/inner_hold.so");
const alaska = m.has_collector();

// each in a frame of its own, so that no stale register keeps a proxy alive
let a;
function element() {
    const p = m.make_pair();
    a = m.pair_addr(p);
    const e = p[0];
    m.free_pair(p);
    return e;
}
function touch(p) { p[0]; }
function freed() {
    if (alaska) return m.freed(a);
    try { allocs.proxy_from_address(a); return false; } catch (e) { return true; }
}
function collect(done) {
    gc(); gc();
    if (!alaska) return;         // Alaska frees in its barrier, not at once
    m.collect();
    const stop = Date.now() + 5000;
    while (done && !done() && Date.now() < stop) m.collect();
}

let e = element();               // C let go: JS has only the element's proxy
collect();
console.log(freed(), e.a, e.b);
e = null;
collect(freed);
console.log(freed());

let p = m.make_pair();
a = m.pair_addr(p);
touch(p);
collect();
m.free_pair(p);
collect();
console.log(freed(), p.a, p.b);
p = null;
collect(freed);
console.log(freed());
