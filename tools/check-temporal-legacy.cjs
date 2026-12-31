#!/usr/bin/env node
'use strict';
// Replay the published pre-window suite checks against the *new* runs.
// Old files supply only the expected trial list, workload and identity.
// No historical time enters the performance assessment.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const ss=require('./check-ss.cjs');
const {checkRecord}=require('./check-temporal.cjs');
const legacy='base-matrix base-smoke base-globe base-year base-flight base-separate sdk-matrix ss-matrix sdk-globe ss-globe legacy030 legacy040 pairs ss-year sdk-year sdk-flight sdk-separate sdk-horizon sdk-extended cutoffs sdk-detached sdk-placed sdk-owners'.split(' ');
const modes={
  scale:/^stale_hits=0 checked=10000000 /m,
  churn:/^operations=600000 rounds=300 stale_hits=0 /m,
  billion:/^operations=1000000000 rounds=500 stale_hits=0 /m,
  relations:/^phase=unlink edits=200000 live=990000 /m,
  spatial:/^query=nearest10 matches=50000 /m,
  roads:/^probe=global nodes=1024 partitions=32 trips=99200 .*fallback=all_origins /m
};
const inventory=rows=>rows.map(({info})=>[info.name,info.program,info.args]);
function compare(name,rows,controls) {
  assert.deepEqual(inventory(rows),inventory(controls),'trial inventory for '+name);
  const results=ss.checkGroup(rows,name);
  const expected=controls.map(e=>ss.check(e).digest);
  for (const [i,entry] of rows.entries()) {
    assert.ok(Date.parse(entry.info.utc)>Date.parse(controls[i].info.utc),'old or undated trial '+name);
    // Reapply the stricter result/field checks to the fresh process, not
    // to the historical fixture. Retain ss.checkGroup for cross-run tests.
    checkRecord(entry);
    if (expected[i]!=null) assert.equal(results[i].digest,expected[i],name+' digest');
    if (entry.info.program==='combined')
      ss.equalRun(ss.parse(entry.raw),ss.parse(controls[i].raw));
  }
  return results;
}
function verify(folder) {
  const read=file=>fs.readFileSync(path.join(folder,file),'utf8').replace(/\r/g,'').trim();
  const controls=path.resolve(__dirname,'../docs/benchmarks/Runtime/raw');
  const times=new Set();
  const counts={};
  for (const key of legacy) {
    const group=ss.readGroup(path.join(folder,key+'.sslog'));
    const ref=ss.readGroup(path.join(controls,(key==='legacy040'?'legacy030':key)+'.sslog'));
    counts[key]=compare(key,group,ref).length;
    for (const {info} of group) {
      assert.ok(!times.has(info.utc),'process reused '+key);
      times.add(info.utc);
    }
  }
  const repeat=read('base-repeat.txt');
  assert.match(repeat,/steps=260 canonical_sha256=[A-F0-9]{64} copies=2 result=PASS$/);
  const sha=repeat.match(/canonical_sha256=(\w+)/)[1];
  assert.ok(read('cross-reference.txt').endsWith('sha256='+sha+' v030_equal=1 result=PASS'));
  for (const [version,file] of [['0.3.0','old-sdk-030.txt'],['0.4.0','old-sdk-040.txt']]) {
    const rejection=read(file);
    assert.ok(rejection.includes('Core Runtime API 2') && rejection.includes('0.5.0'));
    assert.ok(rejection.endsWith('prior='+version+' exact_rejection=1 api_rejection=1 expected_rejection=1 configured_with_original=1 result=PASS'));
  }
  for (const [mode,signature] of Object.entries(modes)) {
    const data=read('data-'+mode+'.txt');
    assert.match(data,signature,'data workload '+mode);
    const final=ss.parse(data).last;
    assert.equal(final.scenario,mode);
    assert.ok(+final.elapsed_ms>0);
    assert.equal(final.result,'PASS');
  }
  return {groups:Object.keys(counts).length,measurements:times.size,prior:['0.3.0','0.4.0'],data:Object.keys(modes).length,sha,result:'PASS'};
}
if (require.main===module)
  console.log(JSON.stringify(verify(process.argv[2]||path.resolve(__dirname,'../docs/benchmarks/Temporal/legacy'))));
module.exports={verify,compare,legacy};
