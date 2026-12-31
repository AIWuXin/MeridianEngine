'use strict';
const assert=require('node:assert/strict');
const path=require('node:path');
const {readGroup}=require('./check-ss.cjs');
const {check}=require('./check-temporal.cjs');
const dir=path.join(__dirname,'..','docs','benchmarks','Temporal','raw');
function fixture(file) {
  const [entry]=readGroup(path.join(dir,file+'.sslog'));
  check(entry);
  return entry;
}
let bad=0;
function reject(entry,pattern,replacement) {
  const raw=entry.raw.replace(pattern,replacement);
  assert.notEqual(raw,entry.raw,'fixture lacks '+pattern);
  assert.throws(()=>check({...entry,raw}),undefined,'accepted corruption '+pattern);
  ++bad;
}
const base=fixture('v040-year');
reject(base,/^ss_window_day=120 .*\n/m,'');
reject(base,/ss_window_day=60 /,'ss_window_day=30 ');
reject(base,/rows=30000000/,'rows=29999000');
reject(base,/advance_steps_per_s=\S+/,'advance_steps_per_s=99999');
reject(base,/agents=11840000/,'agents=11839999');
reject(base,/system_50=2160000/,'system_50=2159999');
reject(base,/digest=10000152939697370900/,'digest=10000152939697370901');
reject(base,/result=PASS/,'result=FAIL');
const owners=fixture('v040-owners');
reject(owners,/worker_audit_ms=\S+/,'worker_audit_ms=0');
reject(owners,/^final_allocation_audit_ms=.*\n/m,'');
reject(owners,/proposals=61677836/,'proposals=61677835');
reject(owners,/commit_tick=6000 /,'commit_tick=6001 ');
reject(owners,/fresh_frames=\d+/,'fresh_frames=0');
reject(owners,/^paced_day=1 .*\n/m,'');
console.log('invalid_measurements_rejected='+bad);
