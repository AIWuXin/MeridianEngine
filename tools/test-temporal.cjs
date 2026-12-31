'use strict';
const assert=require('node:assert/strict');
const path=require('node:path');
const fs=require('node:fs');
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
const report=require('./temporal-report.cjs');
const measurements=(name)=>readGroup(path.join(dir,name+'.sslog'));
const expectFailure=fn=>{assert.throws(fn);++bad;};
const run={hz:11100,windows:Array(12).fill(10300)};
const slow={...run,windows:[...run.windows.slice(0,11),9999.999999]};
assert.deepEqual(report.judge([run,run]).tiers.map(x=>x.sustained),[true,true,false]);
assert.deepEqual(report.judge([run,slow]).tiers.map(x=>x.sustained),[true,false,false]);
assert.deepEqual(report.judge([run,{...run,hz:9999}]).tiers.map(x=>x.sustained),[true,false,false]);
expectFailure(()=>report.judge([run]));
expectFailure(()=>report.judge([run,{...run,windows:run.windows.slice(1)}]));
const sample=fixture('screen-index-360');
reject(sample,/^temporal_day=360 .*\n/m,'');
reject(sample,/commits=\d+/,'commits=0');
reject(sample,/^commit_latency .*\n/m,'');
const clean={...sample,info:{...sample.info,dirty:false}};
expectFailure(()=>report.executions([clean,clean]));
const later={...clean.info,utc:'2032-01-01T00:00:00.0000000Z',name:'year-2'};
expectFailure(()=>report.executions([clean,{info:{...later,binary:'A'.repeat(64)}}]));
expectFailure(()=>report.executions([clean,{info:{...later,revision:'1'.repeat(40)}}]));
expectFailure(()=>report.repeated([clean,{...clean,info:{...later,args:later.args.replace(' 18 360 ',' 19 360 ')}}],base));
const [limited,uncapped]=measurements('screen-serve');
reject(uncapped,/limiter=none/,'limiter=deadline');
reject(uncapped,/wait_calls=0/,'wait_calls=1');
reject(uncapped,/compared_boundaries=30000/,'compared_boundaries=29999');
reject(uncapped,/^input_to_committed_frame .*\n/m,'');
expectFailure(()=>check({...limited,info:{...limited.info,args:uncapped.info.args}}));
expectFailure(()=>check({...uncapped,info:{...uncapped.info,args:limited.info.args}}));
const offer=fixture('decisions-leaders');
reject(offer,/^rejection_pair=2 .*\n/m,'');
reject(offer,/verified_slices=471/,'verified_slices=470');
reject(offer,/verified_evictions=20827595/,'verified_evictions=20827594');
reject(offer,/compared_choices=120000000/,'compared_choices=30000000');
expectFailure(()=>report.decisions([{...offer,raw:offer.raw.replace(/^rejection_pair=.*\n/gm,'')}]));
const proof=fixture('proof-stream-guard');
reject(proof,/differences=0 result=PASS/,'differences=1 result=PASS');
reject(proof,/compared_event_steps=6000/,'compared_event_steps=1');
reject(proof,/fast_ranges=\d+/,'fast_ranges=0');
reject(proof,/^resume=100 .*\n/m,'');
expectFailure(()=>report.proofs(measurements('proof-stream-guard'),{lanes:18,side:12,mask:57063,width:256}));
const fixed=fixture('candidate-fixed');
const yearly=measurements('candidate-years');
const measured=report.repeated(yearly,base);
assert.deepEqual(measured.tiers.map(r=>r.sustained),[true,false,false]);
assert.deepEqual(measured.tiers[1].misses.map(m=>[m.run,m.day]),[[1,330],[1,360]]);
assert.ok(report.year(fixed,base).work.range_ticks>2100000);
const corrupt=(entry,pattern,value)=>{
  const raw=entry.raw.replace(pattern,value);
  assert.notEqual(entry.raw,raw,'missing input '+pattern);
  return {...entry,raw};
};
const attempt=(pattern,value)=>expectFailure(()=>report.repeated([yearly[0],corrupt(yearly[1],pattern,value)],base));
attempt(/^temporal_day=270 .*\n/m,'');
attempt(/temporal_day=180 /,'temporal_day=150 ');
attempt(/primary_mask=1365 /,'primary_mask=1 ');
attempt(/town_mask=1047210 /,'town_mask=1047208 ');
attempt(/flags=37 /,'flags=36 ');
attempt(/consumed_arrivals=57600000/,'consumed_arrivals=57599999');
attempt(/busy_incl_save_ms=\S+/,'busy_incl_save_ms=0');
attempt(/releases=30926964040/,'releases=30926964041');
attempt(/checkpoint_cpu_ms=\S+/,'checkpoint_cpu_ms=0');
attempt(/checkpoint_excluded_ms=\S+/,'checkpoint_excluded_ms=0');
attempt(/batched_directions=\d+/,'batched_directions=0');
attempt(/ordered_releases=\d+/,'ordered_releases=0');
attempt(/indexed_transfers=\d+/,'indexed_transfers=0');
expectFailure(()=>report.repeated([yearly[0],{...yearly[1],raw:yearly[0].raw}],base));
expectFailure(()=>report.repeated([yearly[0],{...yearly[1],info:{...yearly[1].info,dirty:true}}],base));
expectFailure(()=>report.repeated([yearly[0],{...yearly[1],info:{...yearly[1].info,
  utc:new Date(Date.parse(yearly[0].info.utc)+1000).toISOString()}}],base));
const paired=measurements('candidate-pairs');
assert.equal(report.shortPairs(paired,fixed).investigate,false);
expectFailure(()=>report.shortPairs(paired.slice(3),fixed));
expectFailure(()=>report.shortPairs([paired[0],...paired.slice(0,-1)],fixed));
const confirm=measurements('candidate-confirm');
const verifyOff=entries=>report.confirmation(entries,paired,fixed,report.shortPairs(paired,fixed));
assert.equal(verifyOff(confirm).off.count,10);
expectFailure(()=>verifyOff(confirm.slice(0,-2)));
expectFailure(()=>verifyOff([confirm[0],...confirm.slice(0,-1)]));
expectFailure(()=>verifyOff(confirm.map(e=>e.info.name==='off-3'?{...e,info:{...e.info,binary:'0'.repeat(64)}}:e)));
const toggles=measurements('candidate-features');
const verifyToggles=entries=>report.features(entries,measured.years[0]);
assert.equal(verifyToggles(toggles).length,15);
expectFailure(()=>verifyToggles(toggles.slice(1)));
expectFailure(()=>verifyToggles([toggles[1],...toggles.slice(1)]));
expectFailure(()=>verifyToggles([corrupt(toggles[0],/digest=5474814384866897885/,'digest=5474814384866897884'),...toggles.slice(1)]));
expectFailure(()=>report.features(toggles,report.year(fixed,base)));
const replay20=measurements('candidate-proof');
const replay18=measurements('candidate-reserve-proof');
const config20={lanes:20,side:14,mask:515815,width:256};
const config18={...config20,lanes:18,side:12};
assert.equal(report.proofs(replay20,config20).length,4);
assert.equal(report.proofs(replay18,config18).length,4);
expectFailure(()=>report.proofs(replay18,config20));
expectFailure(()=>report.proofs([...replay20.slice(1),replay20[1]],config20));
for (const [test,value] of [[/crc=\d+/,'crc=1'],[/freight=\d+/,'freight=1'],[/villages=\d+/,'']])
  expectFailure(()=>report.proofs([corrupt(replay20[0],test,value),...replay20.slice(1)],config20));
const choices=measurements('candidate-decisions');
assert.deepEqual(report.decisions(choices).map(r=>r.order).sort(),[5,7,8]);
expectFailure(()=>report.decisions(choices.slice(1)));
expectFailure(()=>report.decisions([choices[0],choices[0],choices[2]]));
const flights=measurements('candidate-flight');
const flight=report.displays(flights,false,515815);
assert.equal(flight.limited.width,48);
assert.equal(flight.uncapped.times.wait_calls,0);
assert.equal(flight.uncapped.times.render_waits,flight.uncapped.frames);
expectFailure(()=>report.displays([flights[0],flights[0]],false,515815));
expectFailure(()=>report.displays(flights,true,515815));
expectFailure(()=>report.displays(flights,false,32));
for (const [test,value] of [[/finish_seen_ms=\S+/,'finish_seen_ms=999999'],[/capture_submit_ms=\S+/,'capture_submit_ms=0.001'],
    [/offline_ms=\S+/,'offline_ms=999999'],[/render_waits=\d+/,'render_waits=0'],[/recovery_ms=\S+/,'recovery_ms=0']])
  expectFailure(()=>report.displays([corrupt(flights[0],test,value),flights[1]],false,515815));
expectFailure(()=>report.interactive({flight:flights},'flight',flight,515815));
expectFailure(()=>report.interactive({flight:flights,flightShort:flights},'flight',flight,515815));
const quickFlight=measurements('candidate-flightShort');
const inspectFlight=flightShort=>report.interactive({flight:flights,flightShort},'flight',flight,515815);
const shortFlight=inspectFlight(quickFlight);
for (const mode of ['limited','uncapped']) {
  assert.equal(shortFlight[mode].width,8);
  assert.equal(shortFlight[mode].commits,7580);
  assert.equal(shortFlight[mode].frames,shortFlight[mode].refreshed+shortFlight[mode].reused);
  assert.equal(shortFlight[mode].times.compared_boundaries,60000);
}
expectFailure(()=>inspectFlight([quickFlight[0],flights[1]]));
expectFailure(()=>inspectFlight([quickFlight[1],quickFlight[1]]));
for (const [test,value] of [[/repeat_frames=8 /,'repeat_frames=0 '],
    [/fresh_frames=1492 /,'fresh_frames=1500 '],[/display_commits=7580 /,'display_commits=1350 '],
    [/issued=229 /,'issued=228 '],[/batched_ticks=\d+/,'batched_ticks=60000'],
    [/consumed_arrivals=1600000/,'consumed_arrivals=1599999'],
    [/^recovery_ms=.*\n/m,''],[/^paced_day=8 .*\n/m,'']])
  expectFailure(()=>inspectFlight([corrupt(quickFlight[0],test,value),quickFlight[1]]));
const allocation=measurements('candidate-owners');
const results=report.displays(allocation,true,515815);
assert.equal(results.limited.stable2000,false);
assert.deepEqual(results.limited.misses,[1]);
assert.equal(results.uncapped.stable2000,true);
assert.equal(results.uncapped.committed.n+results.uncapped.pending,results.uncapped.times.confirmed);
const open=allocation.find(e=>e.info.name==='owners-uncapped');
for (const [test,value] of [[/next_pending_max_ms=\S+/,'next_pending_max_ms=0'],[/next_pending=\d+/,'next_pending=0'],
    [/input_to_committed_frame n=\d+/,'input_to_committed_frame n=0'],
    [/(input_to_committed_frame .*p50_ms=)\S+/,'$1999999'],
    [/concurrent_allocation n=\d+/,'concurrent_allocation n=1'],[/proposed=61677836/,'proposed=61500000']])
  expectFailure(()=>report.displays([allocation.find(e=>e!==open),corrupt(open,test,value)],true,515815));
const quickOwners=measurements('candidate-ownersShort');
const inspectOwners=ownersShort=>report.interactive({owners:allocation,ownersShort},'owners',results,515815);
const small=inspectOwners(quickOwners);
for (const mode of ['limited','uncapped']) {
  assert.equal(small[mode].width,8);
  assert.equal(small[mode].commits,22740);
  assert.equal(small[mode].committed.n+small[mode].pending,small[mode].times.confirmed);
  assert.equal(small[mode].times.compared_boundaries,180000);
}
assert.deepEqual(small.limited.misses,[1]);
assert.deepEqual(small.uncapped.misses,[1]);
expectFailure(()=>inspectOwners([quickOwners[0],allocation[1]]));
expectFailure(()=>inspectOwners(quickFlight));
for (const [test,value] of [[/worker_audit_ms=\S+/,'worker_audit_ms=0'],
    [/held_rendered=\d+/,'held_rendered=0'],[/^selection_views=.*\n/m,''],
    [/commit_tick=12000 /,'commit_tick=12001 '],[/^final_allocation_audit_ms=.*\n/m,''],
    [/^assignment_mode=13 .*\n/m,''],[/^input_to_committed_frame .*\n/m,''],
    [/next_pending=2 /,'next_pending=0 '],[/wait_calls=22740/,'wait_calls=0']])
  expectFailure(()=>inspectOwners([corrupt(quickOwners[0],test,value),quickOwners[1]]));
const {verifyLaneMasks}=require('./check-temporal.cjs');
const {parse}=require('./check-ss.cjs');
const layout='layout=lanes primary_mask=21 town_mask=234 efficient_mask=192 owner_mask=1 lane_masks=1,4,16,64,128,2';
assert.equal(verifyLaneMasks(parse(layout),6,3).efficient_mask,'192');
for (const [key,value] of [['primary_mask=21','primary_mask=20'],['town_mask=234','town_mask=235'],
    ['owner_mask=1','owner_mask=2'],['64,128,2','2,64,128'],['16,64','16,16'],['128,2','128']])
  expectFailure(()=>verifyLaneMasks(parse(layout.replace(key,value)),6,3));
const grouped='layout=classes primary_mask=21 town_mask=234 efficient_mask=192 owner_mask=21 lane_masks=21,21,21,192,192,42';
assert.equal(verifyLaneMasks(parse(grouped),6,3,true).owner_mask,'21');
expectFailure(()=>verifyLaneMasks(parse(grouped),6,3));
expectFailure(()=>verifyLaneMasks(parse(layout),6,3,true));
for (const [key,value] of [['owner_mask=21','owner_mask=1'],['21,21,21','21,21,4'],
    ['192,192,42','192,42,192'],['192,192,42','192,192,234'],['192,192,42','192,192']])
  expectFailure(()=>verifyLaneMasks(parse(grouped.replace(key,value)),6,3,true));
const boundYears=measurements('candidate-pinned');
const bound=report.repeated(boundYears,base);
assert.equal(bound.tiers[1].misses.length,13);
assert.ok(bound.years.every(v=>v.pinned));
expectFailure(()=>report.repeated([boundYears[0],yearly[1]],base));
for (const [pattern,replacement] of [[/lane_masks=1,4,/,'lane_masks=1,1,'],
     [/owner_mask=1 /,'owner_mask=4 '],[/efficient_mask=1044480 /,'efficient_mask=1044481 '],
     [/lane_masks=1,4,16/,'lane_masks=1,16,4'],[/^layout=lanes .*\n/m,'']])
  expectFailure(()=>report.repeated([boundYears[0],corrupt(boundYears[1],pattern,replacement)],base));
const boundProof=measurements('candidate-pinnedProof');
assert.equal(report.proofs(boundProof,bound.years[0]).length,4);
expectFailure(()=>report.proofs(replay20,bound.years[0]));
expectFailure(()=>report.proofs(boundProof,config20));
expectFailure(()=>report.proofs([corrupt(boundProof[0],/lane_masks=1,4,/,'lane_masks=1,2,'),...boundProof.slice(1)],bound.years[0]));
const classYears=measurements('candidate-classes');
const classes=report.repeated(classYears,base);
assert.ok(classes.years.every(v=>v.classes && !v.pinned));
assert.equal(classes.years.length,2);
assert.deepEqual(classes.tiers.map(v=>v.sustained),[true,true,false]);
assert.equal(classes.tiers[2].misses.length,24);
assert.ok(classes.years.every(v=>v.joins===11880 && v.work.skipped_city_ticks===6702813));
expectFailure(()=>report.repeated([classYears[0],boundYears[1]],base));
for (const [pattern,replacement] of [[/lane_masks=1365,1365,/,'lane_masks=1365,4,'],
     [/owner_mask=1365 /,'owner_mask=1 '],[/efficient_mask=1044480 /,'efficient_mask=1044481 '],
     [/1044480,2730/,'1044480,1044480'],[/^layout=classes .*\n/m,'']])
  expectFailure(()=>report.repeated([classYears[0],corrupt(classYears[1],pattern,replacement)],base));
const classProof=measurements('candidate-classesProof');
assert.equal(report.proofs(classProof,classes.years[0]).length,4);
expectFailure(()=>report.proofs(replay20,classes.years[0]));
expectFailure(()=>report.proofs(classProof,bound.years[0]));
expectFailure(()=>report.proofs(boundProof,classes.years[0]));
expectFailure(()=>report.proofs([corrupt(classProof[0],/lane_masks=1365,/,'lane_masks=4,'),...classProof.slice(1)],classes.years[0]));
const diagnostic=require('./temporal-tail.cjs');
const [tail,pinned]=readGroup(path.resolve(dir,'../experiments/tail.txt'));
assert.equal(diagnostic.analyze(tail).days.length,12);
assert.ok(diagnostic.analyze(pinned).days.every(v=>!v.migrated));
expectFailure(()=>report.repeated([tail,pinned],base));
expectFailure(()=>diagnostic.analyze(corrupt(tail,/^tail_core=.*\n/m,'')));
expectFailure(()=>diagnostic.analyze(corrupt(tail,/issuing_ms=\S+/,'issuing_ms=0')));
const screens=readGroup(path.resolve(dir,'../experiments/cluster.txt'));
assert.equal(diagnostic.screen(screens).length,14);
expectFailure(()=>diagnostic.screen(screens.slice(1)));
expectFailure(()=>diagnostic.screen([screens[1],screens[0],...screens.slice(2)]));
const badScreen=(i,pattern,value)=>{
  const entries=screens.slice();
  entries[i]=corrupt(entries[i],pattern,value);
  expectFailure(()=>diagnostic.screen(entries));
};
badScreen(0,/temporal_day=15 /,'temporal_day=14 ');
badScreen(1,/masks=1,4,/,'masks=0,4,');
badScreen(3,/ideal=1,4,/,'ideal=1,1,');
badScreen(5,/digest=\d+/g,'digest=1');
const heritage=require('./check-temporal-legacy.cjs');
const prior=readGroup(path.resolve(dir,'../../Runtime/raw/base-matrix.sslog'));
const rerun=readGroup(path.resolve(dir,'../legacy/base-matrix.sslog'));
assert.equal(heritage.compare('base-matrix',rerun,prior).length,5);
expectFailure(()=>heritage.compare('base-matrix',prior,prior));
expectFailure(()=>heritage.compare('base-matrix',rerun.slice(0,-1),prior));
expectFailure(()=>heritage.compare('base-matrix',[...rerun.slice(0,4),rerun[1]],prior));
for (const value of ['result=FAIL result=PASS','result=PASS\nresult=PASS','result=PASS\ndifferences=0 result=PASS']) {
  const damaged=corrupt(rerun[0],/result=PASS/,value);
  expectFailure(()=>heritage.compare('base-matrix',[damaged,...rerun.slice(1)],prior));
}
// Both forms of the baseline (standalone and a freshly run All suite) must
// have the original year. Additional short controls are paired, never ignored.
const cleanControls=['v040','head'].flatMap(version=>measurements(version+'-short').map((e,i)=>
  ({...e,info:{...e.info,name:version+'-'+(i+1)}})));
assert.equal(report.controlYear([base]),base);
assert.equal(report.controlYear([...cleanControls,base]),base);
report.chronology([...cleanControls,base]);
expectFailure(()=>report.controlYear([base,base]));
expectFailure(()=>report.controlYear([...cleanControls.slice(1),base]));
expectFailure(()=>report.controlYear([base,...cleanControls,base]));
expectFailure(()=>report.controlYear([base,...cleanControls,paired[0],paired[1]]));
expectFailure(()=>report.chronology([base,{...base,info:{...base.info,utc:new Date(Date.parse(base.info.utc)+500).toISOString()}}]));
expectFailure(()=>report.chronology([...paired,paired[2]]));
expectFailure(()=>report.chronology([{info:{utc:'unknown',wall:8}}]));
reject(base,/rows=30000000/,'rows=1 rows=30000000');
reject(base,/result=PASS/,'result=FAIL result=PASS');
reject(base,/result=PASS/,'result=PASS\nresult=PASS');
reject(base,/result=PASS/,'result=PASS\nmore_records=1');
const sources=Object.fromEntries(report.groups.map(k=>[k,k+'.sslog']));
const manifest={schema:1,groups:sources};
assert.deepEqual(report.evidencePaths(manifest),report.groups);
assert.deepEqual(report.evidencePaths({...manifest,environments:'env.json'}),report.groups);
for (const source of ['','/outside','D:/dir','file:other','a/../year','..\\outside','./a','logs//x',sources.pairs])
  expectFailure(()=>report.evidencePaths({...manifest,groups:{...sources,years:source}}));
expectFailure(()=>report.evidencePaths({...manifest,environments:sources.flight}));
expectFailure(()=>report.evidencePaths({...manifest,verdict:'PASS'}));
expectFailure(()=>report.evidencePaths({...manifest,groups:{...sources,unexpected:'extra'}}));
expectFailure(()=>report.evidencePaths({...manifest,groups:{...sources,proof:undefined}}));
expectFailure(()=>report.evidencePaths({...manifest,schema:2}));
// Historical totals have no segment receipts or continuity proof.
const historicalFile=k=>readGroup(path.resolve(dir,'../../Runtime/raw/'+k+'.sslog'));
const runHistory=(extended,horizon)=>report.longRun(measurements('candidate-long'),extended,horizon,measured.years[0]);
expectFailure(()=>runHistory(historicalFile('sdk-extended'),historicalFile('sdk-horizon')));
expectFailure(()=>runHistory(historicalFile('sdk-extended'),historicalFile('sdk-horizon').slice(0,1)));
// Recreate the printed verdict from the process logs before touching the
// saved summary. The 20/14 masks have different outcomes on this machine.
const bundle=path.resolve(dir,'..');
const loadJson=file=>JSON.parse(fs.readFileSync(path.join(bundle,file),'utf8'));
const receiptFile=path.join(bundle,'manifest.json');
const collected=report.report(receiptFile);
const brief=report.brief(collected);
// A single fast 8/6 control or one fast year in a group cannot grant a
// sustained tier. The offline tables also need all measured daily waits.
const tour=require('./runtime-tour.cjs').scaleEvidence(collected);
assert.deepEqual(tour.benchmark.map(table=>table.length),[10,5]);
assert.deepEqual(tour.layouts.map(g=>g.windows),[24,24,24,24]);
assert.deepEqual(tour.layouts.filter(g=>g.tiers[1].sustained).map(g=>g.name),['核类型 20/14']);
assert.deepEqual([0,1,2].map(i=>tour.layouts.filter(g=>g.tiers[i].sustained).length),[4,1,0]);
assert.equal(tour.layouts.at(-1).min,Math.min(...tour.benchmark[0].slice(-2).flatMap(r=>r.rates)));
for (const [row,group] of tour.benchmark[1].entries()) {
  assert.equal(group.rates.length,30);
  assert.equal(group.waits.length,30);
  assert.ok(group.waits.every(v=>Number.isFinite(v) && v>=0));
  if (row===2) assert.ok(group.rates.every(rate=>rate>=2000));
}
assert.match(brief,/10000 22\/24 仅均值/);
assert.match(brief,/10000 24\/24 通过/);
assert.match(brief,/20000 至少需提高 67\.91%/);
assert.match(brief,/逐事件复核 16 次，差异 0/);
assert.match(brief,/合成分配 48 步不限速 .* 30\/30 日/);
assert.match(brief,/合成分配 8 步不限速 .* 29\/30 日/);
assert.deepEqual(JSON.parse(JSON.stringify(collected)),loadJson('summary.json'));
const pausedYears=require('./runtime-tour.cjs').checkpointEvidence(collected);
assert.equal(pausedYears.year.length,tour.benchmark[0].length);
for (const [i,row] of pausedYears.year.entries()) {
  const first=tour.benchmark[0][i];
  assert.ok(row.mean<first.mean && row.rates[0]<first.rates[0]);
  assert.deepEqual(first.rates.slice(1),row.rates.slice(1));
}
assert.deepEqual(pausedYears.year.slice(-2).map(y=>y.rates[0].toFixed(2)),['9011.79','9176.01']);
assert.deepEqual(pausedYears.year.slice(-2).map(y=>y.mean.toFixed(2)),['12445.73','12167.92']);
assert.ok(pausedYears.layouts.every(g=>g.tiers[0].sustained && !g.tiers[1].sustained));
assert.equal(pausedYears.layouts.at(-1).min,pausedYears.year.at(-2).rates[0]);
assert.deepEqual(require('./runtime-tour.cjs').scaleEvidence(collected),tour);
assert.match(brief,/含同步存读的年均 12445\.73 \/ 12167\.92 .*首窗 9011\.79 \/ 9176\.01/);
assert.match(brief,/首窗 9011\.79 \/ 9176\.01 .*\n  计入同步存读 +5000 24\/24 通过 +10000 22\/24 仅均值 +20000 0\/24 未通过/);
const firstYear=collected.classes.years[0];
for (const checkpoint_excluded_ms of [-1,1,1e7])
  expectFailure(()=>report.withCheckpoint({...firstYear,time:{...firstYear.time,checkpoint_excluded_ms}}));
const delivery=loadJson('manifest.json');
const published=Object.fromEntries(Object.entries(delivery.groups).map(([k,v])=>[k,readGroup(path.join(bundle,v))]));
const env=loadJson(delivery.environments);
const rejectEnv=fields=>expectFailure(()=>report.summarize(published,{...env,pairs:{...env.pairs,...fields}}));
rejectEnv({utc:env.years.utc});
rejectEnv({utc:published.pairs[0].info.utc});
rejectEnv({freeKiB:env.pairs.ramKiB+1});
rejectEnv({power:''});
rejectEnv({logical:env.pairs.cores-1});
rejectEnv({flags:env.pairs.flags.join(' ')});
rejectEnv({compiler:'different compiler'});
rejectEnv({dirty:true});
const {extended,horizon}=published;
assert.equal(collected.history.segments,18);
assert.equal(collected.history.townBoundaries,32);
assert.equal(collected.history.restart.compared_steps,'64');
for (const [key,value] of [
  [/^history_end=180000 .*\n/m,''],
  [/^history_first_load_ms=.*\n/m,''],
  [/^history_restart=.*\n/m,''],
  [/^history_end=360000 (.*)history_crc=\d+/m,'history_end=360000 $1history_crc=7'],
  [/^history_end=180000 (.*)future=\d+/m,'history_end=180000 $1future=25'],
  [/^history_end=540000 (.*)villages=\d+/m,'history_end=540000 $1villages=12'],
  [/^history_restart=(.*)post_bytes=\d+/m,'history_restart=$1post_bytes=256'],
  [/^history_restart=(.*)post_crc=\d+/m,'history_restart=$1post_crc=3737'],
  [/^history_restart=(.*)admissions=\d+/m,'history_restart=$1admissions=811661'],
  [/^history_restart=(.*)compared_steps=64/m,'history_restart=$1compared_steps=63'],
  [/^history_restart=(.*)differences=0/m,'history_restart=$1differences=1']]) {
  const damaged=corrupt(extended[0],key,value);
  expectFailure(()=>runHistory([damaged],horizon));
}
const alterTown=(key,value)=>horizon.map(entry=>entry.info.program==='settlements'?corrupt(entry,key,value):entry);
for (const [key,value] of [
  [/^local_boundary=18000000 .*\n/m,''],
  [/^local_boundary=36000000 (.*)receipt=\d+/m,'local_boundary=36000000 $1receipt=42'],
  [/^local_boundary=54000000 (.*)history=\d+/m,'local_boundary=54000000 $1history=42']]) {
  const damaged=alterTown(key,value);
  expectFailure(()=>runHistory(extended,damaged));
}
assert.equal(collected.history.regionalSegments,18);
assert.equal(collected.history.regionalRestart.compared_steps,'64');
for (const [pattern,value] of [
  [/^history_end=180000 .*\n/m,''],
  [/^history_end=540000 (.*)cities=\d+/m,'history_end=540000 $1cities=11'],
  [/^history_end=720000 (.*)freight=\d+/m,'history_end=720000 $1freight=53'],
  [/^history_end=3060000 (.*)future=\d+/m,'history_end=3060000 $1future=0'],
  [/^history_end=3078000 (.*)jobs=\d+/m,'history_end=3078000 $1jobs=42'],
  [/^history_end=3078000 (.*)villages=\d+/m,'history_end=3078000 $1villages=12'],
  [/^history_restart=(.*)compared_steps=64/m,'history_restart=$1compared_steps=32'],
  [/^history_restart=(.*)differences=0/m,'history_restart=$1differences=1']]) {
  const damaged=horizon.map(entry=>entry.info.program==='combined'?corrupt(entry,pattern,value):entry);
  expectFailure(()=>runHistory(extended,damaged));
}
// A passing final digest does not establish that every intermediate
// checkpoint was read, or that all three byte comparisons were performed.
const priorArchives=readGroup(path.resolve(dir,'../../Runtime/raw/legacy030.sslog'));
for (const version of ['030','040']) {
  const name='legacy'+version;
  const cuts=readGroup(path.resolve(dir,'../legacy/'+name+'.sslog'));
  const compare=rows=>heritage.compare(name,rows,priorArchives);
  assert.equal(compare(cuts).length,3);
  for (const [index,pattern,replacement] of [
    [0,/bytes=30585645/,'bytes=30585644'],
    [1,/crc32c=1547753586/,'crc32c=1547753585'],
    [1,/byte_equal=110472735 /,''],
    [1,/elapsed_ms=\S+/,'elapsed_ms=0'],
    [2,/byte_equal=103501999/,'byte_equal=0'],
    [2,/final_equal=101554431/,'final_equal=1']]) {
    const broken=cuts.slice();
    broken[index]=corrupt(broken[index],pattern,replacement);
    expectFailure(()=>compare(broken));
  }
}
const preserved=key=>fs.readFileSync(path.resolve(dir,'../legacy/'+key+'.txt'),'utf8').replace(/\r/g,'').trimEnd();
const refLog=preserved('cross-reference'),refKey=preserved('base-repeat').match(/canonical_sha256=(\w+)/)[1];
heritage.reference(refLog,refKey);
for (const [pattern,replacement] of [
  [/^checkpoint=101 .*\n/m,''],[/corrupt_rejected=1/,'corrupt_rejected=0'],
  [/crc=2099119206/,'crc=2099119207'],[/reattached=1/,'reattached=0'],
  [/admissions=2041910/,'admissions=2041909'],[/differences=0/,'differences=1'],
  [/v030_equal=1/,'v030_equal=0']]) {
  const changed=corrupt({raw:refLog},pattern,replacement);
  expectFailure(()=>heritage.reference(changed.raw,refKey));
}
const trials=require('./temporal-allocation-trials.cjs');
const trialEvidence=group=>readGroup(path.resolve(dir,'../experiments/'+group+'.txt'));
const brokenTrial=(check,set,index,pattern,value)=>{
  const altered=set.slice();
  altered[index]=corrupt(set[index],pattern,value);
  expectFailure(()=>check(altered));
};
const prefixSeats=trialEvidence('prefix-seats'),stateSeats=trialEvidence('state-seats');
assert.equal(trials.compare(prefixSeats).differences,0);
assert.equal(trials.publications(stateSeats).differences,0);
for (const [index,pattern,value] of [
  [0,/first_choice=13136743/,'first_choice=13136742'],
  [1,/prefix_wait_ms=\S+/,'prefix_wait_ms=90000'],
  [1,/generation_ms=\S+/,'generation_ms=0'],
  [10,/compared_choices=120000000/,'compared_choices=119999999'],
  [10,/verified_evictions=20827595/,'verified_evictions=20827594'],
  [10,/^rejection_pair=3 .*\n/m,''],
  [10,/differences=0/,'differences=1']])
  brokenTrial(trials.compare,prefixSeats,index,pattern,value);
for (const [index,pattern,value] of [
  [0,/proposals=61677836/,'proposals=61677835'],
  [9,/allocation_audit_ms=\S+/,'allocation_audit_ms=0'],
  [24,/pending_checks=\d+/,'pending_checks=0'],
  [24,/deferred_enabled=1/,'deferred_enabled=0'],
  [25,/deferred_updates=\d+/,'deferred_updates=1'],
  [26,/eager_updates=\d+/,'eager_updates=1'],
  [26,/verified_decisions=61677836/,'verified_decisions=61677835']])
  brokenTrial(trials.publications,stateSeats,index,pattern,value);
const badControl=(group,pattern,value)=>{
  const source=fs.readFileSync(path.resolve(dir,'../experiments/'+group+'-small.txt'),'utf8');
  const changed=corrupt({raw:source},pattern,value);
  expectFailure(()=>trials.controls(changed.raw,group==='prefix'));
};
badControl('state',/budget=31 /,'budget=30 ');
badControl('state',/regenerated=80000/,'regenerated=79999');
badControl('state',/incomplete_rejected=1/,'incomplete_rejected=0');
badControl('prefix',/compared_choices=3200000/,'compared_choices=3199999');
badControl('prefix',/verified_slices=\d+/,'verified_slices=0');
const integratedTrials=trialEvidence('prefix-graphics');
assert.equal(trials.testGraphics(integratedTrials).differences,0);
for(const [index,pattern,value] of [
  [1,/generation_ms=\S+/,'generation_ms=0'],
  [2,/prefix_wait_ms=\S+/,'prefix_wait_ms=30000'],
  [4,/proposed=61677836/,'proposed=61677835'],
  [5,/block_avx2=1/,'block_avx2=0'],
  [6,/input_lanes=4/,'input_lanes=3'],
  [7,/^final_allocation_audit_ms=.*\n/m,''],
  [9,/digest=6004355870408743395/g,'digest=6004355870408743396']])
  brokenTrial(trials.testGraphics,integratedTrials,index,pattern,value);
const platform=require('./check-temporal-platform.cjs');
const platformLog=file=>fs.readFileSync(path.resolve(dir,'../platform',file),'utf8').replace(/\r/g,'').trimEnd();
const defective=(name,pattern,replacement,check)=>{
  const original=platformLog(name),changed=original.replace(pattern,replacement);
  assert.notEqual(original,changed,'bad platform fixture '+name);
  expectFailure(()=>check(changed));
};
const receipt=platform.verify(path.resolve(dir,'..'));
assert.deepEqual([receipt.windows.release,receipt.asanUbsan.tests,receipt.tsan.tests,receipt.viewer.cases],[133,22,22,6]);
for (const [file,pattern,replacement] of [
  ['release-ffd3723.txt',/^.*Core\.windows .*\n/m,''],
  ['debug-274cafa.txt',/100% tests passed/,'95% tests passed'],
  ['windows-696ff5f.txt',/headers=55/,'headers=54'],
  ['windows-696ff5f.txt',/# skipped 0/,'# skipped 1'],
  ['installed-windows.txt',/configuration=Debug/,'configuration=Release'],
  ['installed-windows.txt',/paused_debt=40/,'paused_debt=0'],
  ['placement-ffd3723.txt',/crc=2370554819/,'crc=2370554820']])
  defective(file,pattern,replacement,value=>platform.windows(name=>file===name?value:platformLog(name)));
if (receipt.tsan.preMain) defective('linux-thread.txt',/^#0 .+\n/m,'',log=>platform.sanitizer(log,'thread'));
defective('linux-thread.txt',/^test=\.\/windows-build\/exact_host .*\n/m,'',log=>platform.sanitizer(log,'thread'));
defective('linux-thread.txt',/^sanitizer=thread result=PASS$/m,'WARNING: ThreadSanitizer: data race\nsanitizer=thread result=PASS',
          log=>platform.sanitizer(log,'thread'));
defective('linux-address.txt',/attempts=1/,'attempts=2',log=>platform.sanitizer(log,'address,undefined'));
defective('linux-address.txt',/^sanitizer=address,undefined result=PASS$/m,'runtime error: overflow\nsanitizer=address,undefined result=PASS',
          log=>platform.sanitizer(log,'address,undefined'));
for (const [pattern,replacement] of [
    [/verified_slices=4988/,'verified_slices=4987'],
    [/compared_choices=320000/,'compared_choices=319999'],
    [/audit_methods=3 rejected=18/,'audit_methods=3 rejected=16'],
    [/^checkpoint=1300 .*\n/m,''],
    [/^resume=100 .*\n/m,''],
    [/compared_event_steps=1310/,'compared_event_steps=1290'],
    [/lifetime_ticks=48000/,'lifetime_ticks=47999'],
    [/tail_delivered=640/,'tail_delivered=639']])
  defective('linux-address.txt',pattern,replacement,log=>platform.sanitizer(log,'address,undefined'));
defective('viewer.txt',/exit=0/,'exit=1',platform.viewer);
const expected=Object.fromEntries(platformLog('windows-hashes.txt').split('\n').map(line=>line.split(' ')));
defective('linux-release.txt',/cross_target=clang saves=4/,'cross_target=clang saves=3',log=>platform.posix(log,expected));
expectFailure(()=>platform.posix(platformLog('linux-release.txt'),{...expected,'S1.bin':'0'.repeat(64)}));
const traces={A:platformLog('../trace-A.txt'),B:platformLog('../trace-B.txt')};
assert.equal(receipt.runtimeImages.restarts,22);
for (const [pattern,value] of [
    [/^from=0\.4\.0 .* at=10 .*\n/m,''],
    [/from=0\.5\.0 to=0\.4\.0/,'from=0.4.0 to=0.5.0'],
    [/events=117 /,'events=116 '],
    [/cut_equal=1 final_equal=1/,'cut_equal=1 final_equal=0'],
    [/cpp_changed=0/,'cpp_changed=1'],
    [/version_only=1/,'version_only=0']])
  defective('upgrade.txt',pattern,value,log=>platform.upgrade(log,expected,traces));
assert.equal(receipt.prefix.asanUbsan.tests,1);
assert.equal(receipt.prefix.tsan.tests,1);
defective('prefix-thread.txt',/budget=3333/,'budget=3332',value=>platform.prefixSanitizer(value,'thread'));
defective('prefix-address.txt',/verified_slices=494/,'verified_slices=493',value=>platform.prefixSanitizer(value,'address,undefined'));
defective('prefix-thread.txt',/differences=0/,'differences=1',value=>platform.prefixSanitizer(value,'thread'));
const dailyTrials=trialEvidence('prefix-daily');
const checkDaily=rows=>trials.testGraphics(rows,30);
assert.equal(checkDaily(dailyTrials).rows.length,4);
for (const [index,pattern,replacement] of [
  [0,/^assignment_mode=13 .*\n/m,''],
  [1,/generation_ms=\S+/,'generation_ms=0'],
  [1,/^selection_views=.*\n/m,''],
  [2,/^final_allocation_audit_ms=.*\n/m,''],
  [2,/evicted=20827595/,'evicted=20827594'],
  [2,/prefix_wait_ms=\S+/,'prefix_wait_ms=99999'],
  [2,/target_ticks_hz=0/,'target_ticks_hz=2400'],
  [3,/compared_boundaries=180000/,'compared_boundaries=179999'],
  [3,/^paced_day=30 .*\n/m,'']])
  brokenTrial(checkDaily,dailyTrials,index,pattern,replacement);
expectFailure(()=>checkDaily(dailyTrials.slice(1)));
expectFailure(()=>checkDaily([dailyTrials[1],dailyTrials[0],...dailyTrials.slice(2)]));
expectFailure(()=>checkDaily(integratedTrials));
function checkOmissionLog() {
  // Do not accept a generic failing process, a different first event, or
  // a successful rerun that failed to exercise the same reference.
  const divergence=require('./temporal-difference.cjs');
  const omission=JSON.parse(platformLog('divergence.json'));
  const replayBinary=classProof[0].info;
  const diagnostic=divergence.validate(omission,replayBinary);
  assert.equal(diagnostic.negative,4);
  assert.equal(diagnostic.positive,2);
  assert.deepEqual(diagnostic,receipt.divergence);
  function damagedDiagnostic(mutate) {
    const altered=structuredClone(omission);
    mutate(altered.runs,altered);
    assert.notDeepEqual(altered,omission);
    expectFailure(()=>divergence.validate(altered,replayBinary));
  }
  damagedDiagnostic((_,o)=>o.binary='0'.repeat(64));
  damagedDiagnostic(r=>r.pop());
  damagedDiagnostic(r=>r[0].stderr='error\n');
  damagedDiagnostic(r=>r[0].status=139);
  damagedDiagnostic(r=>r[1].args[4]='2');
  damagedDiagnostic(r=>r[3].args[12]='--runtime');
  damagedDiagnostic(r=>r[4].stderr=r[4].stderr.replace(/subject=/,'subject=9'));
  damagedDiagnostic(r=>r[3].stderr=r[3].stderr.replace(/expected_boundary=1/,'expected_boundary=2'));
  damagedDiagnostic(r=>r[0].stderr=r[0].stderr.replace(/reproduce=meridian_replay 600000 4 1 3 1 /,'reproduce=meridian_replay 600000 4 1 3 2 '));
  damagedDiagnostic(r=>r[0].stderr=r[0].stderr.replace(/^version=.+$/m,''));
  damagedDiagnostic(r=>r[1].stderr=r[1].stderr.replace(/^commit=\S+/,'commit='+'f'.repeat(40)));
  damagedDiagnostic(r=>r[3].stdout+='result=PASS\n');
  damagedDiagnostic(r=>r[5].stdout=r[2].stdout);
  damagedDiagnostic(r=>r[2].status=1);
  damagedDiagnostic(r=>r[2].stderr='unexpected warning\n');
  damagedDiagnostic(r=>r[5].stdout=r[5].stdout.replace('differences=0','differences=1'));
  damagedDiagnostic(r=>r[2].stdout=r[2].stdout.replace(/checkpoint=1 crc=\d+/,'checkpoint=1 crc=1'));
}
checkOmissionLog();
function checkDisplayRepetition() {
  const extra=require('./check-temporal-repeats.cjs');
  const extraDir=path.resolve(dir,'..');
  const repeatedEvidence=extra.verify(extraDir);
  assert.equal(repeatedEvidence.result,'PASS');
  for (const [stem,original,seat,width] of [['flightextra','flightShort',false,4],['ownersextra','owners',true,48]]) {
    const test=extra.load(extraDir,stem,original);
    const prove=(set=test.data,env=test.environment)=>extra.repeat(set,test.original,env,test.hardware,seat,width);
    expectFailure(()=>prove([test.data[0],test.data[0]]));
    expectFailure(()=>prove(test.data,{...test.environment,dirty:true}));
    expectFailure(()=>prove(test.data,{...test.environment,flags:['/O1']}));
    expectFailure(()=>prove(test.data,{...test.environment,freeKiB:-1}));
    expectFailure(()=>prove(test.data,{...test.environment,utc:test.data[1].info.utc}));
    expectFailure(()=>prove([test.data[1],test.data[0]]));
    const altered=delta=>[{...test.data[0],info:{...test.data[0].info,...delta}},test.data[1]];
    expectFailure(()=>prove(altered({binary:'0'.repeat(64)})));
    expectFailure(()=>prove(altered({name:test.data[1].info.name})));
    if (seat) {
      expectFailure(()=>prove([corrupt(test.data[0],/block_avx2=1/,'block_avx2=0'),test.data[1]]));
      expectFailure(()=>prove([corrupt(test.data[0],/input_lanes=4 /,'generation_ms=3 input_lanes=4 '),test.data[1]]));
    }
    expectFailure(()=>prove([test.original[0],test.data[1]]));
    for(const [pattern,value] of [
      [/compared_boundaries=\d+/,'compared_boundaries=42'],
      [/physical_bytes=491994901/,'physical_bytes=100'],
      [/^recovery_ms=.*\n/m,''],
      [/^paced_day=1 .*\n/m,'']]) {
      const damaged=corrupt(test.data[1],pattern,value);
      expectFailure(()=>prove([test.data[0],damaged]));
    }
  }
  const {repeatEvidence}=require('./runtime-tour.cjs');
  const details=repeatEvidence(repeatedEvidence);
  const original=require('./temporal-charts.cjs').series(JSON.parse(fs.readFileSync(path.resolve(extraDir,'summary.json'),'utf8')))[1];
  for (const i of [0,1]) {
    assert.deepEqual(details.repeated[i].rates,original[i+1].rates);
    assert.deepEqual(details.repeated[i].waits,original[i+1].waits);
    assert.deepEqual(details.flight[i].map(r=>r.width),[4,8,48]);
  }
  expectFailure(()=>repeatEvidence({...repeatedEvidence,courses:repeatedEvidence.courses.slice(4)}));
  expectFailure(()=>repeatEvidence({...repeatedEvidence,flight:repeatedEvidence.flight.slice(1)}));
  expectFailure(()=>repeatEvidence({...repeatedEvidence,stability:repeatedEvidence.stability.map(v=>({...v,passing:61}))}));
  // The public archive spans two known builds. The --fresh reader accepts
  // only one build. Exercise that flow on in-memory test doubles and keep
  // process stdout unchanged. These fixtures are never used in a report.
  {
    const four=extra.load(extraDir,'flightextra','flightShort');
    const jobs=extra.load(extraDir,'ownersextra','owners');
    const sample=JSON.parse(fs.readFileSync(path.resolve(extraDir,'environments.json'),'utf8'));
    const data={Flight:measurements('candidate-flight'),FlightInteractive:four.original,
      FlightExtra:four.data,Owners:jobs.original,OwnersExtra:jobs.data};
    const records={Flight:sample.flight,FlightInteractive:sample.flightShort,FlightExtra:four.environment,
      Owners:sample.owners,OwnersExtra:jobs.environment};
    assert.deepEqual(extra.compareGroups(data).stability,repeatedEvidence.stability);
    expectFailure(()=>extra.fresh(data,records));
    const all=structuredClone(data),env=structuredClone(records);
    for (const name of Object.keys(all)) {
      env[name].base='a'.repeat(40);
      for (const {info} of all[name]) {
        info.revision=env[name].base;
        info.binary='A'.repeat(64);
      }
    }
    const checked=extra.fresh(all,env);
    assert.equal(checked.courses.length,4);
    assert.equal(checked.flight.length,6);
    assert.deepEqual(checked.stability,repeatedEvidence.stability);
    expectFailure(()=>extra.fresh({...all,FlightExtra:all.FlightInteractive},env));
    expectFailure(()=>extra.fresh({...all,OwnersExtra:all.Owners},env));
    expectFailure(()=>extra.fresh(all,{...env,OwnersExtra:{...env.OwnersExtra,power:'another profile'}}));
    expectFailure(()=>extra.fresh(all,{...env,FlightExtra:{...env.FlightExtra,utc:env.Flight.utc}}));
    expectFailure(()=>extra.fresh({...all,Flight:all.Flight.slice(1)},env));
    const different=structuredClone(all.OwnersExtra);
    different[1].info.binary='F'.repeat(64);
    expectFailure(()=>extra.fresh({...all,OwnersExtra:different},env));
  }
}
checkDisplayRepetition();
console.log('invalid_measurements_rejected='+bad);
