'use strict';
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const test=require('node:test');
const {readBranch}=require('./check-runtime.cjs');
const {sources}=require('./check-boundaries.cjs');
const {readGroup,checkGroup}=require('./check-ss.cjs');
const root=path.join(__dirname,'..');
const proof=path.join(root,'docs/benchmarks/Runtime');
const branch=b=>fs.readFileSync(path.join(proof,'trace-'+b+'.txt'),'utf8').trimEnd().split(/\r?\n/).map(s=>JSON.parse(s));

test('the external app requires the installed Runtime capability',()=>{
  assert.throws(()=>sources(f=>fs.readFileSync(path.join(root,f),'utf8')
    .replace('get_target_property(runtime_api Meridian::Core MERIDIAN_RUNTIME_API)','set(runtime_api 1)')),
    /independent installed runtime/);
});
test('A and B account for each loaf, release and arrival',()=>{
  assert.throws(()=>readBranch(branch('A'),'A',4));
  const next=branch('A').map(r=>({...r,v:'0.5.0'}));
  assert.equal(readBranch(next,'A',4).completed,18);
  next.at(-1).v='0.4.0';
  assert.throws(()=>readBranch(next,'A',4));
  assert.equal(readBranch(branch('A'),'A',4,'0.4.0').completed,18);
  assert.equal(readBranch(branch('B'),'B',4,'0.4.0').completed,30);
  assert.throws(()=>readBranch(branch('B'),'A',4,'0.4.0'));
});
test('a correct terminal snapshot cannot hide an interrupted journey',()=>{
  for(const change of [
    rows=>rows.splice(rows.findIndex(r=>r.reason==='received' && r.object===5),1),
    rows=>rows.find(r=>r.reason==='admitted' && r.road===4).road=2,
    rows=>rows.find(r=>r.module==='world' && r.step===11).east_grain++,
    rows=>rows.find(r=>r.reason==='opened').step=9,
    rows=>rows.find(r=>r.module==='world' && r.step===3).seed=0,
    rows=>rows.find(r=>r.reason==='started' && r.object===5).at--,
    rows=>rows.splice(rows.findIndex(r=>r.module==='world' && r.step===24),1)
  ]) {
    const records=branch('B');
    change(records);
    assert.throws(()=>readBranch(records,'B',4,'0.4.0'));
  }
});
test('the registered full-day replay actually enters all five phases',()=>{
  const records=readGroup(path.join(proof,'raw/sdk-globe.sslog'));
  const rows=checkGroup(records,'sdk-globe');
  assert(rows.every(r=>r.runtime && !r.oracle));
  for(const text of ['joins=5999','system_50=5999','fallback_steps=1']) {
    const key=text.split('=')[0],entry=records[0];
    const altered=entry.raw.replace(new RegExp(key+'=\\d+'),text);
    assert.notEqual(altered,entry.raw);
    assert.throws(()=>checkGroup([{info:entry.info,raw:altered}],'tampered'));
  }
});
test('only the SS comparator uses the retained SS oracle',()=>{
  const records=readGroup(path.join(proof,'raw/ss-matrix.sslog'));
  const rows=checkGroup(records,'ss-matrix');
  assert(rows.length>=3 && rows.every(r=>r.runtime && r.oracle));
});
