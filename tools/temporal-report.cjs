'use strict';
// Parse the actual logs again. A manifest only identifies files, never
// provides measurements, expected speeds or verdicts.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const ss=require('./check-ss.cjs');
const t=require('./check-temporal.cjs');
const v040='8a41607faf3e4f6b52174676350d702a7c0a3553';
const n=2160000;
const sha=/^[A-Fa-f0-9]{64}$/;
const load=file=>JSON.parse(fs.readFileSync(file,'utf8').replace(/^\uFEFF/,''));
const num=x=>{
  assert.ok(x!=null && x!=='' && Number.isFinite(+x),'invalid measurement '+x);
  return +x;
};
const numbers=(row,fields)=>Object.fromEntries(fields.split(' ').map(k=>{
  assert.ok(Object.hasOwn(row,k),'missing measurement '+k);
  return [k,num(row[k])];
}));
const count=(array,len,why)=>assert.equal(array.length,len,why);
function one(list,why) {
  count(list,1,why);
  return list[0];
}
function checkRow(row,expected) {
  for (const [k,v] of Object.entries(expected)) assert.equal(row[k],String(v),k);
}
function sorted(entries) {
  return [...entries].sort((a,b)=>a.info.utc.localeCompare(b.info.utc));
}
function consistent(entries,field) {
  const values=new Set(entries.map(e=>e.info[field]));
  assert.equal(values.size,1,'different '+field);
  return values.values().next().value;
}
function executions(entries) {
  const times=new Set();
  for (const {info} of entries) {
    assert.ok(Number.isFinite(Date.parse(info.utc)) && !times.has(info.utc),'reused process timestamp');
    times.add(info.utc);
    assert.match(info.binary,sha);
    assert.match(info.revision,/^[a-f0-9]{40}$/);
    assert.equal(info.dirty,false,'formal run requires an identified source tree');
    assert.ok(num(info.wall)>0 && num(info.cpu)>0);
    // An auxiliary sub-second test can exit before the process sampler.
    assert.ok(num(info.peakBytes)>0 || (info.name==='local-history' && info.wall<1));
  }
  for (const program of new Set(entries.map(e=>e.info.program)))
    consistent(entries.filter(e=>e.info.program===program),'binary');
  return consistent(entries,'revision');
}
function measured(entry) {
  return {entry,info:entry.info,data:ss.parse(entry.raw),row:t.check(entry)};
}
function baseline(entry) {
  const {info,row,data}=measured(entry);
  assert.equal(info.revision,v040);
  assert.equal(info.dirty,false);
  assert.equal(info.args,'30000000 4 8 360 1 2 2 1 0 1 1 1 8 37 6 --runtime');
  assert.ok(row.runtime && row.steps===n && row.digest==='10000152939697370900');
  const windows=data.all('ss_window_day=');
  count(windows,12,'original windows');
  const hz=windows.map((w,i)=>{
    checkRow(w,{ss_window_day:30*(i+1),steps:180000});
    return num(w.steps_per_s);
  });
  const time=numbers(data.last,'initialize_ms advance_wall_ms advance_cpu_ms save_ms load_ms checkpoint_excluded_ms audit_ms program_ms');
  return {...row,windows:hz,worst:Math.min(...hz),time};
}
function shortPairs(entries,reference) {
  const ordered=sorted(entries),size=ordered.length/3;
  assert.ok(Number.isInteger(size) && size>=5,'short measurement count');
  const original='30000000 4 8 1 1 2 2 1 0 1 1 1 8 37 6 ';
  const parameters=reference.info.args.split(' --temporal ')[1];
  const off=t.validatePairs(ordered,'v040','off',size);
  const fast=t.validatePairs(ordered,'v040','candidate',size);
  for (const {info} of ordered) {
    const mode=info.name.split('-')[0];
    assert.equal(info.args,original+(mode==='candidate'?'--temporal '+parameters:'--runtime'));
    if (mode==='v040') {
      assert.equal(info.revision,v040);
      assert.equal(info.dirty,false);
    } else assert.equal(info.binary,reference.info.binary);
  }
  assert.match(consistent(ordered.filter(e=>e.info.name.startsWith('v040-')),'binary'),sha);
  return {...fast,off:off.off,oldRatio:off.ratio,investigate:off.ratio<.95};
}
function confirmation(entries,pairs,reference,first) {
  const sortedRows=sorted(entries);
  assert.ok(sortedRows.length>=10 && !(sortedRows.length%2));
  const controls=t.validatePairs(sortedRows,'v040','off',sortedRows.length/2);
  const initial=pairs.filter(e=>e.info.name.startsWith('v040-'));
  const original=consistent(initial,'binary');
  for (const {info} of entries) {
    const tag=info.name.startsWith('v040-');
    assert.equal(info.args,'30000000 4 8 1 1 2 2 1 0 1 1 1 8 37 6 --runtime');
    assert.equal(info.revision,tag?v040:reference.info.revision);
    assert.equal(info.dirty,false);
    assert.equal(info.binary,tag?original:reference.info.binary);
  }
  const merged=name=>t.describe([...first[name].hz,...controls[name].hz].map(hz=>({hz})));
  const v=merged('v040'),off=merged('off'),ratio=off.median/v.median;
  return {controls,v040:v,off,ratio,investigate:ratio<.95};
}
// These short runs do not have save/load. They explain component trade-offs,
// never vote on the sustained thresholds.
function features(entries,configuration) {
  const {mask,width,lanes,side,physical}=configuration;
  const omit=[0,1,2,4,128,512,2048,4096,32768,65536,131072,262144,33792,34368,344064];
  const options=omit.map(bits=>mask&~bits);
  assert.equal(mask,515815);
  count(entries,options.length*2,'paired feature controls');
  const rows=t.verify(sorted(entries));
  const order=[...options,...options.slice().reverse()];
  for (const [i,row] of rows.entries()) {
    assert.ok(row.program==='combined' && row.runtime && row.tune && row.steps===60000);
    assert.equal(row.label,'tune-w'+width+'-m'+order[i]+'-'+(i<options.length?1:2));
    assert.deepEqual([row.mask,row.width,row.lanes,row.side,row.physical],[order[i],width,lanes,side,physical]);
    assert.equal(row.digest,rows[0].digest);
  }
  const data=options.map((m,i)=>({mask:m,omitted:omit[i],...t.describe(rows.filter(row=>row.mask===m))}));
  return data.map(d=>({...d,ratio:d.median/data[0].median}));
}
function hostWindows(data) {
  return data.all('temporal_day=').map(r=>{
    const h=numbers(r,'cpu_ms wall_ms commits capacity_ms busy_incl_save_ms process_incl_save_ms other_pct');
    assert.ok(h.capacity_ms>0 && h.busy_incl_save_ms>=h.process_incl_save_ms-50 &&
              h.busy_incl_save_ms<=h.capacity_ms+50 && h.process_incl_save_ms>=h.cpu_ms-.001);
    const external=Math.max(0,h.busy_incl_save_ms-h.process_incl_save_ms)*100/h.capacity_ms;
    assert.ok(Math.abs(h.other_pct-external)<.001,'load and CPU counters disagree');
    return h;
  });
}
function year(entry,original) {
  const {info,row,data}=measured(entry);
  assert.ok(!row.tune && row.program==='combined' && row.runtime && row.steps===n && row.mask && row.width>1);
  assert.equal(row.digest,'10000152939697370900');
  ss.equalRun(data,ss.parse(original.raw));
  count(row.windows,12,'year windows');
  assert.equal(+(data.row('combined ').checkpoint_tick??110),110,'standard Year save boundary');
  const counters=numbers(data.row('window_exec='),'ranges singles range_ticks primary_ticks batch_calls batch_ticks town_owners town_wakes town_blocks assisted_ranges loans runtime_events');
  const phase=numbers(data.row('phase_totals_ms='),'input people city region jobs primary town tail_wait finish');
  const cuts=data.row('window_cuts=');
  const totals=numbers(data.row('releases='),'releases arrivals completions');
  assert.deepEqual(totals,{releases:30926964040,arrivals:8600222604,completions:2700000000});
  const work={...counters,...totals,...numbers(data.row('city_streams='),'skipped_city_ticks consumed_arrivals'),
    ...numbers(data.row('shared_after_load='),'ordered_releases packed_moves batched_directions'),
    ...numbers(data.row('route_index='),'via_hubs queries'),indexedTransfers:num(data.last.indexed_transfers)};
  const time=numbers(data.last,'initialize_ms advance_wall_ms advance_cpu_ms commit_ms host_ms checkpoint_excluded_ms checkpoint_cpu_ms save_ms load_ms audit_ms program_ms');
  const host=hostWindows(data);
  const excluded=host.reduce((sum,h)=>sum+h.process_incl_save_ms-h.cpu_ms,0);
  assert.ok(Math.abs(excluded-time.checkpoint_cpu_ms)<.001,'checkpoint CPU');
  assert.equal(row.batches,row.joins,'expected two partitions');
  const layout=(row.pinned || row.classes)?data.row('layout='):
    row.physical?numbers(data.row('layout='),'primary_mask town_mask owner_mask'):null;
  return {...row,work,time,phase,cuts,host,layout,binary:info.binary,utc:info.utc,
    singleFraction:row.singles/row.steps,
    fallbackFraction:(+cuts.missing+ +cuts.dependency+ +cuts.stale)/row.batches};
}
function judge(years) {
  assert.ok(years.length>=2,'two separate years required');
  for (const row of years) {
    count(row.windows,12,'year windows');
    assert.ok(num(row.hz)>0 && row.windows.every(x=>num(x)>0));
  }
  const floor=Math.min(...years.flatMap(r=>[r.hz,...r.windows]));
  const tiers=[5000,10000,20000].map(target=>{
    const average=years.every(r=>r.hz>=target);
    const misses=years.flatMap((row,i)=>row.windows.flatMap((hz,j)=>hz<target?[{run:i+1,day:(j+1)*30,hz}]:[]));
    return {target,sustained:average && !misses.length,average,misses,requiredSpeedup:Math.max(1,target/floor)};
  });
  return {floor,tiers};
}
function repeated(entries,original) {
  executions(entries);
  consistent(entries,'args');
  const evidence=new Set();
  let last=0;
  const years=sorted(entries).map((entry,i)=>{
    const {info,raw}=entry;
    assert.equal(info.name,'year-'+(i+1));
    const stop=Date.parse(info.utc);
    assert.ok(stop-num(info.wall)*1000>=last-100,'overlapping years');
    last=stop;
    assert.ok(!evidence.has(raw.trim()),'duplicate year log');
    evidence.add(raw.trim());
    return year(entry,original);
  });
  for (const run of years) assert.deepEqual(run.layout,years[0].layout,'mixed placement');
  return {years,...judge(years)};
}
function proofs(entries,configuration) {
  count(entries,4,'two lengths on each reference');
  const {lanes,side,width,mask}=configuration;
  const rows=entries.map(measured);
  for (const oracle of [false,true]) for (const size of [1,width]) {
    const {row,info,data}=one(rows.filter(x=>x.row.oracle===oracle && x.row.width===size),'missing differential');
    const mode=oracle?'--runtime-ss':'--runtime';
    const placement=configuration.pinned?' --pin-lanes':configuration.classes?' --group-town-cores':'';
    assert.equal(info.args,'30000000 '+lanes+' 1 3 6000 8 37 '+side+placement+' --temporal '+mask+' '+size+' '+mode);
    if (placement) assert.deepEqual(data.row('layout='),configuration.layout,'replay lane masks');
    assert.equal(row.rows,30000000);
    checkRow(data.last,{steps:6000,admissions:87135767,arrivals:23671257,completions:7500000,
      snapshots:13,reads:2,compared_bytes:30748981587,differences:0});
    checkRow(data.row('compared_event_steps='),{compared_event_steps:6000});
    if (size>1) assert.ok(row.fast>0 && row.calls<6000);
  }
  const receipts=rows.map(({data})=>proofReceipts(data));
  for (const list of receipts.slice(1)) assert.deepEqual(list,receipts[0],'snapshot or module mismatch');
  return rows.map(({row,data})=>({...row,...numbers(data.last,'arrivals completions snapshots reads differences')}));
}
function proofReceipts(data) {
  const snapshots=data.all('checkpoint=').map(c=>{
    assert.match(c.crc,/^\d+$/);
    assert.ok(Number(c.crc)<=4294967295);
    return [c.checkpoint,c.crc,c.byte_equal];
  });
  const modules=data.all('boundary=').map(r=>['boundary','city','freight','workshops','regions','villages'].map(k=>{
    assert.match(r[k],/^\d+$/,'missing module digest '+k);
    return r[k];
  }));
  return {snapshots,modules};
}
function decisions(entries) {
  const rows=entries.map(measured);
  assert.deepEqual(rows.map(x=>x.info.args.split(' ').at(-1)).sort(),['5','7','8'],'expected three independent decisions');
  const candidate=one(rows.filter(x=>x.info.args==='30000000 4 4 1 131072 8'),'candidate decision log');
  return rows.map(({row,data,info})=>{
    assert.match(info.args,/^30000000 4 4 1 131072 (5|7|8)$/);
    checkRow(data.last,{verified_slices:471,verified_evictions:20827595,verified_decisions:61677836,
      compared_choices:120000000,compared_offers:61677836,final_rows:30000000,differences:0});
    assert.equal(row.digest,candidate.row.digest);
    const [parallel,extrema]=t.rejectionPairs(data);
    return {...row,order:+data.last.order,parallelAudit:parallel,extremaAudit:extrema};
  });
}
function groupMetrics(data) {
  const sample=prefix=>numbers(data.row(prefix),'n p50_ms p95_ms p99_ms max_ms');
  const times={
    ...numbers(data.row('paced_ticks='),'initialize_ms advance_ms advance_cpu_ms published frames missed_before_end longest_gap_ms with_save_drain_hz'),
    ...numbers(data.row('mode=paced '),'frame_slots skipped_publications elapsed_s'),
    ...numbers(data.row('checkpoint_byte_equal='),'capture_ms capture_submit_ms finish_seen_ms save_join_ms physical_bytes'),
    ...numbers(data.row('probe='),'issued confirmed pending pending_ms'),
    offline_ms:data.last.offline_ms==null?null:num(data.last.offline_ms),
    final_state_ms:data.last.final_state_ms==null?null:num(data.last.final_state_ms)
  };
  if (data.all('limiter=').length)
    Object.assign(times,numbers(data.row('limiter='),'pacing_ms wait_calls render_waits compared_boundaries'));
  const days=data.all('paced_day=').map(d=>numbers(d,'day_wall_ms day_hz day_engine_ms day_publication_ms'));
  const selection=data.all('selection_views=')[0];
  const moves=data.all('assignment_mode=').map(d=>
    numbers(d,'setup_ms compute_ms worker_ms worker_audit_ms permit_and_overhead_ms commit_ms intermediate_audit_ms release_ms'));
  return {times,daysMeasured:days,workerMeasured:moves,frame:sample('paced_frame '),
    ...(selection?{views:numbers(selection,'held_published held_rendered stage_ms echo_ms next_pending next_pending_max_ms')}:{}),
    ...(data.all('input_to_committed_frame ').length?{committed:sample('input_to_committed_frame ')}:{})};
}
function displays(entries,owners,mask) {
  count(entries,2,'one limited and one uncapped display run');
  const runs=entries.map(measured);
  const pair={};
  let args;
  for (const uncapped of [false,true]) {
    const {info,row,data}=one(runs.filter(x=>x.row.uncapped===uncapped),'limiter policy');
    assert.equal(row.owners,owners);
    assert.equal(row.days,owners?30:10);
    assert.equal(row.mask,mask);
    const options=info.args.replace(' --uncapped --runtime',' --runtime');
    if (args) assert.equal(options,args,'display settings changed with limiter');
    args=options;
    const p=options.split(' ');
    assert.deepEqual(p.slice(0,15),['30000000','4','3','2','1','1',owners?'13':'0','1','1','1','1920','1','0','1','2400']);
    assert.deepEqual(p.slice(17,21),['8','37',owners?'30':'10','60']);
    if (owners) {
      assert.deepEqual(p.slice(21,26),['4','131072','1','4','1']);
      assert.match(p[26],/^[0-5]$/);
      assert.equal(p[27],'--serve-selection');
      checkRow(data.row('concurrent_allocation '),{n:14130});
      for (const item of data.all('assignment_mode=')) checkRow(item,{slices:471,proposed:61677836,evicted:20827595});
    } else assert.deepEqual(p.slice(21,26),['1','12288','1','0','0']);
    assert.equal(p[owners?28:26],'--temporal');
    checkRow(data.row('limiter='),{limiter:uncapped?'none':'deadline',compared_boundaries:row.steps});
    const actual=groupMetrics(data);
    const times=actual.times;
    assert.ok(times.physical_bytes>0 && times.capture_ms>0 && times.capture_submit_ms>=times.capture_ms &&
      times.save_join_ms>=0 && times.finish_seen_ms>=0 && times.finish_seen_ms<=times.elapsed_s*1000+.001);
    assert.ok(times.offline_ms>0 && actual.frame.n===row.frames);
    const whole=times.offline_ms+times.initialize_ms+times.elapsed_s*1000+row.loadMs+row.auditMs+times.final_state_ms;
    assert.ok(whole<=num(info.wall)*1000+2,'process too short for sequential phases');
    const throughput=owners?{stable2000:row.at2000===30,stable500x:row.min>=10000,stable1000x:row.min>=20000}:{};
    pair[uncapped?'uncapped':'limited']={...row,...actual,...throughput};
  }
  return pair;
}
// Compare an independent interactive configuration at the same load. The
// elapsed times, working set, response and verdict remain separate.
function interactive(input,key,standard,mask) {
  const shortKey=key+'Short';
  assert.equal(Object.hasOwn(input,shortKey),standard.limited.width>8,'shorter interactive '+key+' evidence');
  if (!input[shortKey]) return;
  const pair=displays(input[shortKey],key==='owners',mask);
  for (const clock of ['limited','uncapped']) {
    const a=standard[clock],b=pair[clock];
    assert.equal(b.width,8);
    assert.deepEqual([b.lanes,b.side,b.digest],[a.lanes,a.side,a.digest]);
    assert.ok(b.commits>a.commits,'shorter intervals should commit more boundaries');
  }
  const args=(v)=>v.map(x=>x.info.args.replace(/ --temporal (\d+) \d+ /,' --temporal $1 ')).sort();
  assert.deepEqual(args(input[shortKey]),args(input[key]),'only the window size may differ');
  return pair;
}
function oldDisplay(entry,owners) {
  const {info,row,data}=measured(entry);
  assert.equal(info.revision,v040);
  assert.ok(info.dirty===false && row.owners===owners && row.lanes===8 && row.side===6 && !row.uncapped);
  assert.equal(row.days,owners?30:10);
  const old='30000000 4 3 2 1 1 '+(owners?'9':'0')+' 1 1 1 1920 1 0 1 2400 8 6 8 37 ';
  if (owners) assert.ok(['0','2'].some(layout=>info.args===old+'30 60 4 131072 1 4 1 '+layout+' --runtime'));
  else assert.equal(info.args,old+'10 60 1 12288 1 0 0 --runtime');
  return {...row,...groupMetrics(data)};
}
function longRun(entries,extended,horizon,configuration) {
  count(entries,2,'both longevity scopes');
  const town=measured(one(entries.filter(e=>e.info.program==='temporal_lifetime'),'town'));
  const planet=measured(one(entries.filter(e=>e.info.program==='combined'),'planet'));
  assert.equal(town.info.args,'96000');
  const {lanes,side,width,mask}=configuration;
  assert.equal(planet.info.args,'30000000 4 '+lanes+' 513 1 2 2 1 0 1 1 1 8 37 '+side+' 3070500 --temporal '+mask+' '+width+' --runtime');
  const ref=measured(one(extended,'old extended'));
  assert.equal(ref.info.args,'30000000 4 8 513 1 2 2 1 0 1 1 1 8 37 6 3070500 --runtime');
  count(horizon,2,'both original horizon checks');
  const regional=measured(one(horizon.filter(e=>e.info.program==='combined'),'original regional horizon'));
  assert.equal(regional.info.args,'600000 4 4 513 1 1 2 1 0 1 1 1 8 37 2 3070500 --runtime');
  const local=measured(one(horizon.filter(e=>e.info.program==='settlements'),'old local horizon'));
  assert.equal(local.info.args,'1 4 1 96000 0 250 1 0 8 0 37');
  ss.equalRun(planet.data,ref.data);
  const history=t.history(planet.data);
  assert.deepEqual(history,t.history(ref.data),'different segment, checkpoint or continuation');
  // The smaller 513-day fixture changes regional traffic, workshops and
  // settlement sizes. Its four cities, freight and command calendar are
  // unchanged. Cross-check only those shared parts at every boundary.
  const smaller=t.history(regional.data);
  const common=rows=>rows.map(({history_end,cities,freight,future})=>({history_end,cities,freight,future}));
  assert.deepEqual(common(smaller.segments),common(history.segments),'shared city or freight history changed');
  const cuts=t.townBoundaries(town.data);
  assert.deepEqual(cuts,t.townBoundaries(local.data),'different local boundary');
  return {planet:planet.row,segments:history.segments.length,restart:history.restart,
    regional:regional.row,regionalSegments:smaller.segments.length,regionalRestart:smaller.restart,
    planetReference:ref.row,town:town.row,townBoundaries:cuts.length,townReference:local.row};
}
const runs=['pairs','fixed','years','proof','endpoints','decisions','flight','owners','long','confirm','features'];
const paired=['reserve','reserveProof'];
const supplements=[...paired,'flightShort','ownersShort'];
// Optional Windows hosts may follow the original layout trials. Keep
// each source, program fingerprint, dispatch mask and verdict separate.
const layoutTypes=['pinned','classes'];
const laneGroups=layoutTypes.flatMap(k=>[k,k+'Proof']);
const groups=[...runs,'original','originalFlight','originalOwners','extended','horizon'];
function environment(entries,record,revision,active) {
  let hardware;
  const samples={};
  for (const group of active) {
    const env=record[group];
    assert.ok(env && env.base===revision && env.dirty===false,'unexpected source state '+group);
    for (const field of ['os','build','cpu','power','compiler','configuration'])
      assert.ok(typeof env[field]==='string' && env[field].trim(),'missing '+field+' for '+group);
    assert.ok(env.configuration.startsWith('Release x64') && Array.isArray(env.flags) && env.flags.length>=2);
    assert.ok(env.flags.every(x=>typeof x==='string' && x.trim()) && Array.isArray(env.gpu));
    assert.ok(num(env.loadPct)>=0 && num(env.loadPct)<=100);
    assert.ok(num(env.logical)>=num(env.cores) && env.cores>0 && num(env.affinity)>0);
    assert.ok(num(env.ramKiB)>0 && num(env.freeKiB)>=0 && env.freeKiB<=env.ramKiB);
    const machine=Object.fromEntries(['os','build','cpu','cores','logical','ramKiB','gpu','affinity','power','compiler','flags','configuration'].map(k=>[k,env[k]]));
    if (!hardware) hardware=machine;
    else assert.deepEqual(machine,hardware,'mixed test environments');
    const first=sorted(entries[group])[0].info;
    assert.ok(Date.parse(env.utc)<=Date.parse(first.utc)-1000*num(first.wall)+100,
              'environment sampled after the first process started: '+group);
    samples[group]={utc:env.utc,loadPct:env.loadPct,freeKiB:env.freeKiB};
  }
  return {hardware,samples};
}
// Reproduction records the UTC completion time after collecting process stats.
// Allow 100 ms for clock precision and host-side sampling between processes.
function chronology(entries) {
  const order=entries.map(({info})=>{
    const stop=Date.parse(info.utc);
    assert.ok(Number.isFinite(stop) && num(info.wall)>0,'invalid process interval');
    return {stop,start:stop-info.wall*1000,name:info.name};
  }).sort((a,b)=>a.stop-b.stop);
  for (let i=1;i<order.length;++i) {
    const prev=order[i-1],next=order[i];
    assert.ok(next.stop>prev.stop && next.start>=prev.stop-100,
              'overlapping measurements '+prev.name+' / '+next.name);
  }
}
function controlYear(entries) {
  const original=one(entries.filter(e=>e.info.program==='combined' && e.info.args.split(' ')[3]==='360'),'original year');
  // The published evidence has a separate archive for the short v0.4.0
  // controls. A fresh All directory contains them alongside the full year.
  if (entries.length>1) {
    const controls=sorted(entries.filter(e=>e!==original));
    assert.equal(controls.length%2,0,'baseline controls');
    t.validatePairs(controls,'v040','head',controls.length/2);
    for (const {info} of controls) {
      const tag=info.name.startsWith('v040-');
      assert.equal(info.revision,tag?v040:'1e535d5b949a6b84f6c53eb436f7830db181475f');
      assert.equal(info.dirty,false);
      assert.equal(info.args,'30000000 4 8 1 1 2 2 1 0 1 1 1 8 37 6 --runtime');
    }
  }
  return original;
}
function summarize(input,env) {
  chronology(Object.values(input).flat());
  const samples=Object.values(env).map(x=>Date.parse(x.utc));
  assert.equal(new Set(samples).size,samples.length,'reused environment sample');
  const orig=controlYear(input.original);
  const original=baseline(orig);
  const active=[...runs,...supplements.filter(k=>Object.hasOwn(input,k))];
  const sources=active.flatMap(k=>input[k]).filter(e=>e.info.revision!==v040);
  const revision=executions(sources);
  assert.ok(revision!==v040);
  for (const key of active) for (const {info} of input[key]) {
    if ((key==='pairs' || key==='confirm') && info.name.startsWith('v040-')) continue;
    assert.equal(info.revision,revision,'mixed engine sources in '+key);
  }
  const host=environment(input,env,revision,active);
  const fixedEntry=one(input.fixed,'fixed 8/6 run');
  const fixed=year(fixedEntry,orig);
  assert.equal(fixed.lanes,8);
  assert.equal(fixed.side,6);
  assert.equal(ss.parse(fixedEntry.raw).all('layout=').length,0,'unmatched affinity');
  const pairs=shortPairs(input.pairs,fixedEntry);
  const sustained=repeated(input.years,orig);
  const primary=sustained.years[0];
  assert.equal(primary.mask,fixed.mask);
  assert.equal(primary.width,fixed.width);
  const controls=confirmation(input.confirm,input.pairs,fixedEntry,pairs);
  const ablation=features(input.features,primary);
  const trials=proofs(input.proof,primary);
  const hybrid=primary.physical && primary.lanes===20 && primary.side===14;
  for (const key of paired) assert.equal(Object.hasOwn(input,key),hybrid,'expected matching secondary layout evidence for '+key);
  let reserve;
  if (hybrid) {
    reserve=repeated(input.reserve,orig);
    const alternative=reserve.years[0];
    assert.deepEqual([alternative.lanes,alternative.side,alternative.mask,alternative.width,alternative.layout],
                     [18,12,primary.mask,primary.width,primary.layout]);
    assert.equal(reserve.years.length,sustained.years.length);
    reserve.trials=proofs(input.reserveProof,alternative);
    assert.deepEqual(proofReceipts(ss.parse(input.proof[0].raw)),
                     proofReceipts(ss.parse(input.reserveProof[0].raw)),'different layout changed replay');
  }
  const distinctTimes=new Set(sources.map(e=>e.info.utc));
  const layouts={};
  for (const key of layoutTypes) {
    const match=key+'Proof';
    assert.equal(Object.hasOwn(input,key),Object.hasOwn(input,match),key+' proof and year go together');
    if (!input[key]) continue;
    const activeLayout=[key,match],all=activeLayout.flatMap(k=>input[k]);
    const hostRevision=executions(all);
    for (const {info} of all) {
      assert.ok(!distinctTimes.has(info.utc),'reused layout process');
      distinctTimes.add(info.utc);
    }
    const hostEnv=environment(input,env,hostRevision,activeLayout);
    assert.deepEqual(hostEnv.hardware,host.hardware,'different placement machine');
    assert.ok(!layoutTypes.some(k=>primary[k] || fixed[k]),'layout requires a separate control');
    const measured=repeated(input[key],orig),trial=measured.years[0];
    assert.equal(measured.years.length,sustained.years.length);
    assert.deepEqual([trial[key],trial.lanes,trial.side,trial.width,trial.mask],
                     [true,primary.lanes,primary.side,primary.width,primary.mask]);
    if (primary.physical) {
      for (const field of ['primary_mask','town_mask']) assert.equal(trial.layout[field],String(primary.layout[field]));
    }
    const evidence=proofs(input[match],trial);
    assert.deepEqual(proofReceipts(ss.parse(input.proof[0].raw)),
                     proofReceipts(ss.parse(input[match][0].raw)),'different layout replay');
    layouts[key]={revision:hostRevision,samples:hostEnv.samples,...measured,trials:evidence};
  }
  count(input.endpoints,2,'endpoint and history controls');
  const local=one(input.endpoints.filter(e=>e.info.program==='temporal_lifetime'),'short history');
  assert.equal(local.info.args,'3601');
  const ends=one(input.endpoints.filter(e=>e.info.program==='temporal_endpoints'),'endpoints');
  const endpoints=measured(ends).row;
  assert.equal(endpoints.mask,primary.mask);
  for (const e of input.endpoints) t.check(e);
  const competition=decisions(input.decisions);
  const flight=displays(input.flight,false,primary.mask);
  const flightShort=interactive(input,'flight',flight,primary.mask);
  const owners=displays(input.owners,true,primary.mask);
  const ownersShort=interactive(input,'owners',owners,primary.mask);
  const tagFlight=oldDisplay(one(input.originalFlight,'original flight'),false);
  const tagOwners=oldDisplay(one(input.originalOwners,'original allocation'),true);
  assert.deepEqual([flight.limited.lanes,flight.limited.side],[8,6]);
  assert.equal(owners.limited.width,flight.limited.width,'mixed window sizes');
  const placement=input.owners[0].info.args.split(' ')[26];
  assert.deepEqual([owners.limited.lanes,owners.limited.side],placement==='0'?[8,6]:[11,7]);
  assert.equal(input.originalOwners[0].info.args.split(' ')[26],placement==='0'?'0':'2');
  assert.equal(flight.limited.digest,tagFlight.digest);
  assert.equal(owners.limited.digest,tagOwners.digest);
  const history=longRun(input.long,input.extended,input.horizon,primary);
  return {schema:1,revision,...host,original,pairs,controls,ablation,fixed,...sustained,reserve,...layouts,endpoints,trials,competition,
    tagFlight,tagOwners,flight,flightShort,owners,ownersShort,history};
}
// A human-readable view of the validated report. Never read the saved
// summary here. Each topology keeps its own evidence and verdict.
// The standard Year host performs exactly one synchronous round trip
// at tick 110. Charge the whole pause to the window that experienced it.
// The process rate also includes launch, initialization, audit and cleanup.
function withCheckpoint(year) {
  const {windows,time,steps,wall}=year;
  assert.equal(steps,n);
  count(windows,12,'checkpoint windows');
  const pause=num(time.checkpoint_excluded_ms);
  assert.ok(pause>0 && pause+.1>=time.save_ms+time.load_ms);
  assert.ok(wall*1000+5>=time.advance_wall_ms+pause);
  const windowSteps=steps/windows.length;
  const rates=windows.slice();
  // The old tag records rates to six decimal places. Later runs also
  // retain the measured duration of each window at full precision.
  const first=year.host?year.host[0].wall_ms:windowSteps*1000/rates[0];
  rates[0]=windowSteps*1000/(first+pause);
  const hz=steps*1000/(time.advance_wall_ms+pause);
  assert.ok(hz<year.hz && rates[0]<windows[0]);
  return {hz,windows:rates,process:steps/wall};
}
function brief(r) {
  const layouts=[r,r.reserve,r.pinned,r.classes].filter(Boolean);
  const trials=layouts.flatMap(x=>x.trials);
  const hz=v=>v.toFixed(2);
  const out=[
    r.hardware.cpu+' · 30,000,000 人 · 20 Hz · 6,000 步/日',
    '无画面 360 日，单位为步/秒。每轮平均和全部 30 日窗口均需达标。档位按推进时间判定，边界 110 的同步存读另列。',
    '原 8/6 单次对照    v0.4.0 '+hz(r.original.hz)+'    v0.5.0 '+hz(r.fixed.hz)
  ];
  for (const group of layouts) {
    const {years,tiers}=group;
    const v=years[0];
    const placement=v.classes?'按核类型':v.pinned?'逐路绑定':v.physical?'主组分核':'默认调度';
    const minimum=Math.min(...years.flatMap(y=>y.windows));
    const windows=years.length*12;
    const scores=levels=>levels.map(t=>t.target+' '+(windows-t.misses.length)+'/'+windows+
      (t.sustained?' 通过':t.average?' 仅均值':' 未通过')).join('    ');
    out.push(v.lanes+'/'+v.side+' '+placement+'    年均 '+years.map(y=>hz(y.hz)).join(' / ')+
      '    最慢窗 '+hz(minimum),'  '+scores(tiers));
    const next=tiers.find(t=>!t.sustained);
    if (next) out.push('  达到 '+next.target+' 至少需提高 '+hz(100*(next.requiredSpeedup-1))+'% 吞吐');
    const inclusive=years.map(withCheckpoint);
    out.push('  含同步存读的年均 '+inclusive.map(y=>hz(y.hz)).join(' / ')+
      '    首窗 '+inclusive.map(y=>hz(y.windows[0])).join(' / ')+
      '    全进程均值 '+inclusive.map(y=>hz(y.process)).join(' / '),
      '  计入同步存读    '+scores(judge(inclusive).tiers));
  }
  out.push('单日逐事件复核 '+trials.length+' 次，差异 '+trials.reduce((n,t)=>n+t.differences,0)+
    '。三千万人 513 日核对 '+r.history.segments+' 段，千人单镇 96,000 日核对 '+r.history.townBoundaries+' 段。');
  for (const {limited:a,uncapped:b} of [r.flight,r.flightShort].filter(Boolean))
    out.push('1080p 离屏 '+a.width+' 步    限速 '+hz(a.rate)+'    回显 P99 '+hz(a.inputP99)+
      ' ms    帧复用 '+a.reused+'/'+a.frames+'    不限速 '+hz(b.rate));
  for (const {limited:a,uncapped:b} of [r.owners,r.ownersShort].filter(Boolean))
    for (const v of [a,b]) out.push('合成分配 '+v.width+' 步'+(v.uncapped?'不限速':'限速')+
      '    平均 '+hz(v.rate)+'    最慢日 '+hz(v.min)+'    至少 2000 步/秒 '+v.at2000+'/'+v.days+' 日');
  out.push('分配结果未写回城市。限速测量只验证目标速率，吞吐上限须另测。');
  return out.join('\n');
}
function evidencePaths(manifest) {
  assert.equal(manifest.schema,1);
  assert.deepEqual(Object.keys(manifest).sort(),Object.hasOwn(manifest,'environments')?
    ['environments','groups','schema']:['groups','schema'],'unexpected manifest fields');
  const names=[...groups,...[...supplements,...laneGroups].filter(k=>Object.hasOwn(manifest.groups,k))];
  assert.deepEqual(Object.keys(manifest.groups).sort(),[...names].sort(),'missing or unknown evidence group');
  const used=new Set();
  for (const relative of [...names.map(k=>manifest.groups[k]),...(Object.hasOwn(manifest,'environments')?[manifest.environments]:[])]) {
    assert.ok(typeof relative==='string' && relative && !/[:\\\x00]/.test(relative) &&
              !relative.split('/').some(p=>p==='' || p==='.' || p==='..'),'relative evidence path required');
    assert.ok(!used.has(relative),'duplicate evidence path');
    used.add(relative);
  }
  return names;
}
function report(file) {
  const manifest=load(file),base=path.dirname(file);
  const keys=evidencePaths(manifest);
  const root=fs.realpathSync(base);
  const resolve=relative=>{
    const target=fs.realpathSync(path.resolve(base,relative));
    const part=path.relative(root,target);
    assert.ok(part && !path.isAbsolute(part) && part!=='..' && !part.startsWith('..'+path.sep),'source outside evidence tree');
    return target;
  };
  const input={},env=manifest.environments?load(resolve(manifest.environments)):{};
  for (const key of keys) {
    const source=resolve(manifest.groups[key]);
    input[key]=ss.readGroup(source);
    if (!manifest.environments && (runs.includes(key) || supplements.includes(key) || laneGroups.includes(key))) env[key]=load(path.join(source,'environment.json'));
  }
  const expected=keys.filter(k=>runs.includes(k) || supplements.includes(k) || laneGroups.includes(k));
  assert.deepEqual(Object.keys(env).sort(),expected.sort(),'unexpected environment records');
  return summarize(input,env);
}
module.exports={report,brief,withCheckpoint,evidencePaths,chronology,environment,controlYear,groups,runs,confirmation,features,judge,repeated,year,baseline,shortPairs,proofs,decisions,displays,groupMetrics,interactive,oldDisplay,longRun,executions,summarize};
