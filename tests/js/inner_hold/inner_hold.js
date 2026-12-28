// A proxy of an interior address, read through a pointer cell, must not let go
// of the object its base proxy holds.
const allocs = require(process.env.V8PROXY_MODULE);
const fixtures = process.env.PYCALLOCS_TEST_LIBS;

const m = allocs.load(fixtures + "/inner_hold/inner_hold.so");

// each in a frame of its own, so that no stale register keeps a proxy alive
function inner(p) { m.pair_cell(p)[0]; }
function untyped() { return m.untyped_cell()[0]; }
function held(a) {
    try { allocs.proxy_from_address(a); return true; } catch (e) { return false; }
}

let p = m.make_pair();
const a = m.pair_addr(p);
inner(p);
m.free_pair(p);              // C lets go; JS's p still holds it
gc(); gc();
console.log(p.a, p.b);       // freed memory reads as anything else
m.pair_cell(m.make_pair());  // C's cell lets go of p too
p = null;
gc(); gc();
console.log(held(a) ? "held" : "freed");

let c = untyped();           // anchors the untyped block's base proxy, which holds it
m.free_block();
gc(); gc();
console.log(m.through(c));

const p2 = m.make_pair();
c = m.pair_cell(p2);         // a pointer-typed block: its own proxy
console.log(c[0][0], m.pair_cell(p2) === c);
const n = m.null_cell();     // pointer-typed block holding NULL
console.log(n[0], m.null_cell() === n);
const v = m.untyped_void();  // void * into the untyped block, offset 4
console.log(m.addr_of(v) === m.block_addr() + 4);
const v0 = m.untyped_void_base();  // at offset 0: a void *, not the block's base proxy
console.log(v0.constructor.name, m.addr_of(v0) === m.block_addr());
console.log(held(m.block_addr()) ? "no error" : "error");
