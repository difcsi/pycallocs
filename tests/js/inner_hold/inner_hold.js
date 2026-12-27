// A proxy of an interior address, read through a pointer cell, must not let go
// of the object its base proxy holds.
const allocs = require(process.env.V8PROXY_MODULE);
const fixtures = process.env.PYCALLOCS_TEST_LIBS;

const m = allocs.load(fixtures + "/inner_hold/inner_hold.so");

const p = m.make_pair();
const a = m.pair_addr(p);
(function () { m.pair_cell(p); })();
m.free_pair(p);              // C lets go; JS's p still holds it
gc(); gc();
console.log(m.freed(a), p.a, p.b);

const c = m.cell_chain();    // the middle cell's proxy holds the middle cell
m.free_middle(); gc(); gc();
console.log(m.through_cell(c));

const u = m.untyped_cell();  // untyped: the interior proxy holds the block itself
m.free_block(); gc(); gc();
console.log(m.through(u));
