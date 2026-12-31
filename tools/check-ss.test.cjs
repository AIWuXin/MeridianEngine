'use strict';
// Run with node --test tools/check-ss.test.cjs. Mutate copies in memory.
const test=require('node:test');
const assert=require('node:assert/strict');
const path=require('node:path');
const {check,checkGroup,readGroup}=require('./check-ss.cjs');

function trial(group,name) {
  const entries=readGroup(path.join(__dirname,'../docs/benchmarks/SS/raw/'+group+'.sslog'));
  const entry=entries.find(e=>e.info.name===name);
  assert.ok(entry);
  check(entry);
  return entry;
}
function reject(entry,find,replacement) {
  const raw=entry.raw.replace(find,replacement);
  assert.notEqual(raw,entry.raw);
  assert.throws(()=>check({...entry,raw}),assert.AssertionError);
}
test('preserves all digest digits, detects changed phase and incomplete output',()=>{
  const entry=trial('original','full');
  assert.equal(check(entry).digest,'10000152939697370900');
  reject(entry,'10000152939697370900','10000152939697370901');
  reject(entry,'team_jobs=14400000','team_jobs=14399999');
  reject(entry,'result=PASS','result=FAIL');
  assert.throws(()=>check({...entry,info:{...entry.info,exit:1}}));
});
test('rejects changed denominators, percentiles, windows, budgets and worst ticks',()=>{
  const entry=trial('month6','day-f37-1');
  for (const [key,bad] of [
    ['advance_steps=180000','advance_steps=179999'],
    ['advance_steps_per_s=3518','advance_steps_per_s=3618'],
    ['budget_ms=0.500000','budget_ms=12.500000'],
    ['recovery_steps=1365','recovery_steps=1364'],
    ['worst_window_day=30','worst_window_day=29'],
    [/^ss_window_day=.*\n/m,''],
    [/p99_ms=[\d.]+/,'p99_ms=1234'],
    [/slow_tick=\d+/,'slow_tick=180000']
  ]) reject(entry,key,bad);
  const info={...entry.info,args:entry.info.args.replace('4 8 30','4 4 30')};
  assert.throws(()=>check({...entry,info}));
  const edited=entry.raw.replace(/arrival_digest=\d+/,'arrival_digest=123');
  assert.throws(()=>checkGroup([entry,{...entry,raw:edited}],'pair'));
});
test('requires every replay checkpoint, background capture, event and reload',()=>{
  const entry=trial('proof-globe','globe');
  reject(entry,/^checkpoint=101 .*\n/m,'');
  reject(entry,/^resume=3000 .*\n/m,'');
  reject(entry,'background_equal=2373743019','background_equal=2373743018');
  reject(entry,'admissions=87135767','admissions=87135766');
  reject(entry,'differences=0','differences=1');
});
test('rejects runtime labels without all five phases, joins and reattachments',()=>{
  const ref=trial('proof-globe','globe');
  const marker='runtime_steps=6000 runtime_boundary=6000 archive_schema=3844 reattached=2 primary=4 independent=4 '+
    'joins=6000 fallback_steps=0 system_10=6000 system_20=6000 system_30=6000 system_40=6000 system_50=6000';
  const entry={info:{...ref.info,args:ref.info.args+' --runtime'},raw:ref.raw.replace(/^steps=/m,marker+'\nsteps=')};
  assert.equal(check(entry).runtime,true);
  for (const word of ['system_30=6000','system_50=6000','runtime_boundary=6000','joins=6000',
    'reattached=2','independent=4','fallback_steps=0','archive_schema=3844'])
    reject(entry,word,word.split('=')[0]+'='+(word.startsWith('archive_schema')?0:7));
  reject(entry,marker,'');
  assert.throws(()=>check({...entry,info:ref.info}),assert.AssertionError);
  assert.throws(()=>check({...entry,info:{...entry.info,args:entry.info.args+'-ss'}}),assert.AssertionError);
});
test('compares all competition inputs and the four daily production variants',()=>{
  const order=trial('seats','order2');
  reject(order,'compared_choices=120000000','compared_choices=119999999');
  reject(order,'compared_offers=61677836','compared_offers=61677835');
  const work=trial('jobs-local','production');
  reject(work,'rate_changes=128758','rate_changes=127758');
  reject(work,'signature=327094287722072197','signature=327094287722072196');
});
test('accounts for repeated or missed frames, inputs and scheduled midnight work',()=>{
  const entry=trial('display','gpu-next');
  reject(entry,'pending=1','pending=0');
  reject(entry,'frame_slots=467','frame_slots=468');
  reject(entry,'commit_tick=6000','commit_tick=5999');
  reject(entry,'physical_bytes=491993529','physical_bytes=0');
  reject(entry,'actual_hz=771.523758','actual_hz=2000');
  reject(trial('display','gpu-matrix'),/^mode=restore\+flight .*\n/m,'');
  const frames=trial('graphics','gpu-flight');
  reject(frames,/fresh_frames=\d+/,'fresh_frames=0');
  reject(frames,/pending_ms=[\d.]+/,'pending_ms=1');
});
test('distinguishes end of horizon from completion of outstanding journeys',()=>{
  const town=trial('horizon-fast','local-96000');
  reject(town,'with_tail_digest=4991429797294899285','with_tail_digest=4991429797294899284');
  reject(town,'tail_pending=2 tail_on_road=19','tail_pending=3 tail_on_road=18');
  reject(trial('horizon-fast','regional-513'),'resumed_tick=3070500','resumed_tick=110');
});
test('keeps every audit pass and the private verification cost in the worker interval',()=>{
  const audit=trial('audit4','audit4');
  reject(audit,'audit_equal=1','audit_equal=0');
  reject(audit,/^audit_pair=3 .*\n/m,'');
  reject(audit,'audit_pair=2 parallel=1','audit_pair=2 parallel=0');
  reject(audit,/checked_digest=\d+/,'checked_digest=123');
  const run=trial('gpu-audit','gpu');
  reject(run,/worker_audit_ms=[\d.]+/,'worker_audit_ms=0');
  reject(run,/worker_ms=[\d.]+/,'worker_ms=1');
  reject(run,'audit_lanes=4','audit_lanes=0');
  reject(run,/^final_allocation_audit_ms=.*\n/m,'');
  reject(run,/^seats=.*\n/m,'');
  reject(trial('gpu-headroom','gpu'),'target_ticks_hz=2400','target_ticks_hz=2000');
});
test('rejects stale results or a missing regeneration day after reusing storage',()=>{
  const screen=trial('recycle4','recycle4');
  reject(screen,'regenerated=30000000','regenerated=29999999');
  reject(screen,'incomplete_rejected=1','incomplete_rejected=0');
  reject(screen,/^reuse_pair=4 .*\n/m,'');
  reject(screen,/prepare_ms=[\d.]+/,'prepare_ms=1');
  const run=trial('gpu-recycle','gpu');
  reject(run,'recycled=0','recycled=1');
  reject(run,'recycled=1','recycled=0');
  reject(run,/reserved_bytes=\d+/,'reserved_bytes=1234');
  reject(run,/release_ms=[\d.]+/,'release_ms=5');
});
test('requires all thirty days and includes time spent waiting for the next assignment',()=>{
  const month=trial('gpu-month','gpu');
  reject(month,/^paced_day=29 .*\n/m,'');
  reject(month,'day_boundary=12000 ','day_boundary=12001 ');
  reject(month,/day_wall_ms=[\d.]+/,'day_wall_ms=200');
  reject(month,/day_engine_ms=[\d.]+/,'day_engine_ms=60000');
  reject(month,/day_end_lag_ms=[\d.]+/,'day_end_lag_ms=60000');
  reject(month,/^assignment_mode=.*commit_tick=180000 .*\n/m,'');
});
test('checks that placement really uses separate cores and is requested explicitly',()=>{
  const entry=trial('gpu-month','gpu');
  const run={info:{...entry.info,args:entry.info.args+' 1'},
    raw:entry.raw.replace('observe rows=', 'observe placement=1 owner_mask=4 allocation_mask=16 drawing_mask=256 rows=')};
  check(run);
  reject(run,'allocation_mask=16','allocation_mask=4');
  reject(run,'drawing_mask=256','drawing_mask=0');
  assert.throws(()=>check({...run,info:entry.info}),/placement mismatch/);
});
