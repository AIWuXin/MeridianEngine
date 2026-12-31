'use strict';
// Keep full-precision identifiers as strings. Speed is derived from committed
// ticks and measured wall time, never from a caller-supplied "pass" field.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const ss=require('./check-ss.cjs');

function number(x,label='number') {
  assert.ok(x!=null && x!=='' && Number.isFinite(+x),'invalid '+label+' '+x);
  return +x;
}
function positive(x,label) {const n=number(x,label);assert.ok(n>0,label+' must be positive');return n;}
function integer(x) {const n=number(x);assert.ok(Number.isSafeInteger(n) && n>=0,'invalid count '+x);return n;}
function close(x,y,tol=1e-5) {assert.ok(Math.abs(number(x)-number(y))<=tol,x+' vs '+y);}
function match(a,b) {for (const [k,v] of Object.entries(b)) assert.equal(a[k],String(v),k);}
function one(data,prefix) {
  const rows=data.all(prefix);
  assert.equal(rows.length,1,prefix);
  return rows[0];
}
function spans(row,n) {
  const busy=integer(row.required),idle=integer(row.idle),runs=integer(row.runs);
  assert.equal(busy+idle,n);
  const bins=[1,2,4,8,16,32,64].map(k=>integer(row['ge'+k]));
  assert.equal(bins.reduce((a,b)=>a+b),runs);
  assert.ok(integer(row.longest)<=idle && runs<=idle && !!idle===!!runs);
  assert.ok(bins.reduce((a,b,i)=>a+b*2**i,0)<=idle);
}
function probe(data,info) {
  assert.equal(data.lines.at(-1),'probe_result=PASS');
  if (!info.args) {
    const rows=data.all('control='),idle=data.all('span=');
    assert.equal(rows.length,6);assert.equal(idle.length,6);
    for (const [i,r] of rows.entries()) {
      const name=['empty','sparse','dense'][i%3],n=60000;
      match(r,{control:name,lanes:i<3?1:8,steps:n,joins:i<3?0:n});
      positive(r.wall_ms,'wall');integer(r.wait_ns);integer(r.task_ns);
      match(idle[i],{span:name,required:[0,Math.ceil(n/127),n][i%3]});
      spans(idle[i],n);
      if (i>=3) assert.equal(r.digest,rows[i-3].digest);
    }
    return {controls:rows.length};
  }
  const p=info.args.split(' ').map(integer);
  const [days,detail,rows,flags,lanes,town_lanes]=p,n=days*6000;
  assert.equal(p.length,6);
  assert.ok(days>0 && days<=360 && detail<=2 && rows===30000000 && flags===37 && town_lanes<lanes);
  match(one(data,'probe=year '),{seed:464384013,days,detail,rows,flags,lanes,town_lanes,grain:8,reload:0});
  match(one(data,'runtime_steps='),{runtime_steps:n,runtime_boundary:n,joins:town_lanes?n:0,
    reattached:0,primary:lanes-town_lanes,independent:town_lanes,system_10:n,system_20:n,system_30:n,
    system_40:n,system_50:n,fallback_steps:0});
  const r=one(data,'probe_steps=');
  match(r,{probe_steps:n});
  positive(r.audit_ms,'audit');positive(r.cpu_ms,'cpu');positive(r.wall_ms,'wall');
  close(r.hz,n*1000/r.wall_ms,.00001);
  if (days===1) match(r,{digest:'13063591104199888982'});
  if (detail) {
    const a=one(data,'phase=all ');
    const parts=['start','traffic','quiet','rollover'].map(id=>one(data,'phase='+id+' '));
    assert.equal(parts.reduce((s,x)=>s+integer(x.n),0),n);
    for (const row of [a,...parts]) {
      close(number(row.primary_us)+number(row.tail_us),row.us);
      close(number(row.positive_join_us)+number(row.commit_us),row.tail_us);
      positive(row.people_us,'people');positive(row.town_us,'town');
      assert.ok(integer(row.town_late)<=row.n && integer(row.longer_town)<=row.n);
    }
    match(a,{n});
  }
  if (detail===2) {
    for (const name of ['roster','city','regional','workshop','town','world','cuts','per_town']) {
      spans(one(data,'span='+name+' '),name==='per_town'?29996*n:n);
    }
    match(one(data,'span=world '),{idle:0});
    match(one(data,'roster_writes='),{roster_writes:5000*n,observations:n,midnights:days});
    const work=one(data,'work=all ');
    match(work,{city_calls:4*n,completions:7500000*days,wakes:one(data,'span=per_town ').required});
    if (days===1) match(work,{releases:87135767,arrivals:23671257,wakes:5081915,moves:343040});
  }
  return {detail,hz:+r.hz,digest:r.digest,profile:true};
}
// A paced observation measures fidelity and stability. It cannot qualify
// a headless throughput tier, even if the producer exceeded its target.
function observation(data,info,result,mask=0,width=1) {
  const a=info.args.split(' '),days=integer(a[19]),n=days*6000,owners=a[6]!=='0';
  const p=one(data,'mode=paced '),t=one(data,'paced_ticks='),h=one(data,'observe ');
  match(h,{rows:30000000,cities:4,seed:464384013,regions:2,workshops:1,local:1,basins:1,capital:1,
    viewport:'1920x1080',stress:3,ticks:n,wall_publish:1,daily_timing:1,grain:8,flags:37});
  match(p,{compact:1,buffered:1,save_mib_s:0,target_frames_hz:60,lanes:a[15]});
  match(t,{publish_hz:60});
  const uncapped=info.args.endsWith(' --uncapped --runtime');
  const grouped=width>1;
  const commits=grouped?integer(one(data,'display_commits=').display_commits):n;
  if (grouped) {
    assert.match(data.lines.at(-1),/ result=PASS$/);
    assert.ok((mask&32) && commits<n && commits*width>=n);
    const report=one(data,'display_commits='),ranges=integer(report.ranges),single=integer(report.singles);
    const systems=1+Number(!!(mask&512));
    match(report,{width,range_ticks:n-single,batched_calls:systems*ranges,batched_ticks:systems*(n-single)});
    assert.equal(ranges+single,commits);
    assert.ok(ranges>0 && ranges*width>=n-single && n-single>=2*ranges);
    const runtime=one(data,'runtime_steps=');
    match(runtime,{runtime_steps:n,runtime_boundary:n,reattached:0,primary:+a[15]-a[16],independent:a[16],
      joins:+a[16]?commits:0,fallback_steps:0,system_10:n,system_20:(mask&512)?commits:n,system_30:n,system_40:n,system_50:commits});
    assert.ok(integer(runtime.archive_schema)>0);
    if (mask&512) match(one(data,'city_streams='),{city_streams:commits,consumed_arrivals:160000*days});
    match(one(data,'recovery_ms='),{byte_equal:one(data,'reference_bytes ').tick_110});
    assert.equal(data.all('paced_engine ').length,0);
    assert.equal(data.all('paced_day=').reduce((s,d)=>s+integer(d.day_commits),0),commits);
  } else assert.equal(data.all('display_commits=').length,0);
  assert.deepEqual(a.slice(10,15),['1920','1','0','1','2400']);
  assert.ok(info.args.endsWith(' --runtime'));
  match(p,{target_ticks_hz:uncapped?0:2400});
  const measure=data.all('limiter=');
  if (uncapped || mask || measure.length) {
    const policy=one(data,'limiter=');
    match(policy,{limiter:uncapped?'none':'deadline',wait_calls:uncapped?0:commits,
      render_waits:t.frames,compared_boundaries:n});
    assert.ok(uncapped?number(policy.pacing_ms)===0:positive(policy.pacing_ms,'pacing')<=+t.advance_ms);
    close(policy.camera_seconds,Math.min(25,n/2400));
    positive(one(data,'offline_ms=').offline_ms,'reference');
    positive(p.final_state_ms,'canonical readback');
    positive(one(data,'capital_frames=').queues_visible,'visible queues');
    assert.ok(+t.frames*2>+p.frame_slots && +p.frame_slots>=+p.elapsed_s*60-1,'render clock lost');
  }
  if (days===10 || days===30) {
    match(p,{digest:days===10?'5474814384866897885':'16451950978913723183'});
    match(one(data,'reference_bytes '),{tick_110:'2373744391',['tick_'+n]:days===10?'2362173295':'2362106551'});
  }
  const frames=integer(t.frames),issued=integer(one(data,'probe=').issued);
  assert.ok(frames>0 && positive(t.fresh_frames,'draws')<=frames && positive(t.published,'published')>0 &&
    issued>0 && +p.last_read_sequence>0,'missing display activity');
  const motion=one(data,'input_to_render '),daily=data.all('paced_day='),jobs=data.all('assignment_mode=');
  const total=(rows,k)=>rows.reduce((s,r)=>s+number(r[k],k),0);
  const rates=daily.map(x=>number(x.day_hz));
  const restored=one(data,'recovery_ms=');
  const tail=number(p.elapsed_s)*1000-number(t.advance_ms);
  assert.ok(tail>=-.001,'process exited before drain');
  const sum={
    rate:+t.actual_hz,days,min:Math.min(...rates),at2000:rates.filter(v=>v>=2000).length,
    misses:rates.flatMap((v,i)=>v<2000?[i+1]:[]),frames,refreshed:+t.fresh_frames,reused:+t.repeat_frames,
    dropped:+p.missed_frame_slots,inputP95:+motion.p95_ms,inputP99:+motion.p99_ms,
    simMs:+t.advance_ms,publishMs:total(daily,'day_publication_ms'),drainMs:tail,
    loadMs:positive(restored.recovery_ms,'reload'),auditMs:positive(restored.validation_ms,'validation')
  };
  if (info.selection) {
    assert.ok(owners && grouped);
    const held=one(data,'selection_views='),echo=one(data,'probe=');
    match(held,{selection_views:days*2});
    assert.ok(integer(held.held_rendered)<=integer(held.held_published) && +held.held_published<=+t.published);
    const count=integer(echo.confirmed)-integer(held.next_pending);
    assert.ok(count>=0 && +held.held_rendered<=+echo.confirmed && +held.next_pending<=+held.held_rendered);
    assert.ok(number(held.echo_ms)>=0 && positive(held.stage_ms,'stage')<+t.advance_ms);
    assert.equal(+held.next_pending>0,number(held.next_pending_max_ms)>0,'pending frame latency');
    assert.ok(+held.next_pending_max_ms>=0 && +held.next_pending_max_ms<=+p.elapsed_s*1000+.001);
    assert.equal(data.all('input_to_committed_frame ').length,Number(count>0));
    if (count) {
      const strict=one(data,'input_to_committed_frame ');
      ss.samples(strict,count);
      sum.committedP99=positive(strict.p99_ms,'commit tail');
    }
    sum.held=+held.held_rendered;
    sum.pending=+held.next_pending;
  } else assert.equal(data.all('selection_views=').length,0);
  if (owners) {
    assert.equal(jobs.length,days);
    const durations=jobs.map(x=>number(x.commit_ms));
    if (+a[0]===30000000 && +a[6]>=4 && +a[22]===131072)
      ss.samples(one(data,'concurrent_allocation '),471*days);
    for (const [i,row] of jobs.entries()) {
      assert.ok(+row.worker_ms>=+row.compute_ms && +row.compute_ms>0 && +row.commit_ms>=0);
      assert.equal(+row.commit_tick,(i+1)*6000);
    }
    Object.assign(sum,{constructMs:total(jobs,'setup_ms')/days,computeMs:total(jobs,'compute_ms')/days,
      workerMs:total(jobs,'worker_ms')/days,privateAuditMs:total(jobs,'worker_audit_ms'),
      waitMs:total(jobs,'commit_ms'),worstWaitMs:Math.max(...durations),
      finalAuditMs:positive(one(data,'final_allocation_audit_ms=').final_allocation_audit_ms,'final audit')});
  }
  return {...result,...sum,owners,uncapped,mask,width,commits,lanes:+a[15],side:+a[16]};
}
function median(input) {
  const a=[...input].sort((x,y)=>x-y);
  assert.ok(a.length);
  const mid=Math.floor(a.length/2);
  return a.length%2?a[mid]:(a[mid-1]+a[mid])/2;
}
function describe(rows) {
  const values=rows.map(x=>positive(x.hz,'throughput'));
  return {count:values.length,hz:values,median:median(values),low:Math.min(...values),high:Math.max(...values)};
}
function validatePairs(entries,left,right,count=5) {
  assert.ok(count>=5);
  const pairs=entries.filter(e=>[left,right].some(k=>e.info.name.startsWith(k+'-')));
  assert.equal(pairs.length,2*count,'short pair count');
  const rows=verify(pairs),byName={};
  for (let i=0;i<count;++i) {
    const ordered=i%2?[right,left]:[left,right];
    for (const [j,name] of ordered.entries()) {
      const index=i*2+j,r=rows[index];
      assert.equal(r.label,name+'-'+(i+1),'pair order');
      assert.ok(r.runtime && r.program==='combined' && r.steps===6000 && r.lanes===8 && r.side===6 &&
        +r.grain===8 && +r.flags===37 && r.digest==='13063591104199888982');
      (byName[name]??=[]).push(r);
    }
  }
  const a=describe(byName[left]),b=describe(byName[right]);
  return {[left]:a,[right]:b,ratio:b.median/a.median};
}
const archive=name=>ss.parse(ss.readGroup(path.join(__dirname,'../docs/benchmarks/Temporal/raw/'+name+'.sslog'))[0].raw);
function part(data,info) {
  const [kind,lanes,days,width,repeats,...methods]=info.args.split(' ').map(x=>integer(x));
  const row=one(data,'micro='),runs=data.all('run=');
  assert.ok(kind<=4 && width>=1 && width<=256 && methods.length>=2 && repeats>0 && days>0);
  match(row,{micro:kind,lanes,days,width,repeats,methods:methods.length});
  match(data.last,{isolated:1,comparisons:runs.length-1,differences:0,result:'PASS'});
  assert.equal(runs.length,repeats*methods.length);
  const {visits,releases,digest,objects,batches}=runs[0];
  assert.ok(integer(visits)>0 && integer(releases)>0 && integer(objects)>0);
  assert.match(digest,/^\d+$/);
  if (kind) {
    assert.equal(lanes,1);
    match(runs[0],{visits:6000*days,batches:6000*days,objects:kind===4?30000000*days:kind===3?10720*days:40000*days*(kind===1?2:1)});
  } else assert.equal(+batches,Math.ceil(days*6000/width));
  const values={},phase=data.all('dep_ms=');
  const setup=data.all('setup_keys_ms=');
  if (kind===4) {
    assert.equal(setup.length,runs.length);
    assert.equal(+releases,7500000*days);
  }
  if (kind===3) assert.equal(phase.length,runs.length);
  for (const [index,r] of runs.entries()) {
    const run=Math.floor(index/methods.length),slot=index%methods.length;
    const method=methods[run%2?methods.length-1-slot:slot];
    match(r,{run,method,visits,releases,digest,objects,batches});
    const wall=positive(r.wall_ms,'wall');
    assert.ok(number(r.cpu_ms)>=0);
    if (kind===4) {
      assert.ok(method<=5 && number(setup[index].setup_keys_ms)>=0 && +setup[index].setup_keys_ms<=wall);
      match(setup[index],{bytes:method&1?240000000:0});
    }
    if (kind===3) {
      const x=phase[index];
      for (const field of ['dep_ms','traffic_ms','integral_ms','ownership_ms']) positive(x[field],field);
      assert.ok(+x.integral_ms>=+x.ownership_ms && +x.dep_ms+ +x.traffic_ms+ +x.integral_ms<=wall+0.1);
      assert.equal(integer(x.indexed_transfers)>0,!!(method&4));
    }
    (values[method]??=[]).push(wall);
  }
  return {label:info.name,isolated:true,kind,lanes,days,width,repeats,visits,releases,digest,values};
}
function verifyLaneMasks(data,lanes,side,classes=false) {
  const record=one(data,'layout=');
  match(record,{layout:classes?'classes':'lanes'});
  function cpuMask(value) {
    assert.match(value,/^[1-9]\d*$/);
    const bits=BigInt(value);
    assert.ok(bits<(1n<<64n));
    return bits;
  }
  const primary=cpuMask(record.primary_mask),town=cpuMask(record.town_mask),low=cpuMask(record.efficient_mask);
  const masks=record.lane_masks.split(',').map(cpuMask);
  assert.equal(masks.length,lanes);
  assert.ok(side>0 && side<lanes);
  assert.ok(!(primary&town) && (town&low)===low);
  assert.equal(masks[0],cpuMask(record.owner_mask));
  const split=mask=>{
    const result=[];
    while (mask) {
      result.push(mask&-mask);
      mask&=mask-1n;
    }
    return result;
  };
  const fastest=split(primary),efficient=split(low),siblings=split(town&~low);
  const allowed=(bits,list)=>classes?list.map(()=>bits):list;
  assert.deepEqual(masks.slice(0,lanes-side),allowed(primary,fastest),'one primary lane per performance core');
  const remote=[...allowed(low,efficient),...allowed(town&~low,siblings)];
  assert.deepEqual(masks.slice(lanes-side),remote.slice(0,side),'town processor order');
  return record;
}
function windowRun(data,info,mask,width) {
  assert.match(data.lines.at(-1),/ result=PASS$/);
  const h=one(data,'combined '),days=integer(h.days),lanes=integer(h.lanes),side=integer(h.town_lanes),n=days*6000;
  assert.ok(days>0 && days<=96000 && lanes>side && lanes<=32);
  const checkpoint=h.checkpoint_tick?' '+h.checkpoint_tick:'';
  const tune=info.name.startsWith('tune-');
  const physical=info.args.includes(' --physical-primary --temporal ');
  const pinned=info.args.includes(' --pin-lanes --temporal ');
  const classes=info.args.includes(' --group-town-cores --temporal ');
  const prefixes=data.all('cached_keys=');
  if (prefixes.length) {
    assert.ok((mask>>>19)===1 && (mask&1));
    match(one(data,'cached_keys='),{cached_keys:30000000});
  }
  const oldLayout=prefixes.length?0:mask>>>19;
  if (pinned || classes) {
    assert.ok(!physical && !oldLayout && !tune);
    verifyLaneMasks(data,lanes,side,classes);
  } else if (physical || oldLayout) {
    assert.ok(side && (!oldLayout || (tune && !physical && oldLayout<=4)),'unknown placement');
    const layout=one(data,'layout=');
    match(layout,{layout:oldLayout||1});
    const [first,other,owner]=[layout.primary_mask,layout.town_mask,layout.owner_mask].map(BigInt);
    assert.ok(first>0n && other>0n && owner>0n);
    if (+layout.layout===1) assert.ok(owner===first && !(first&other),'overlapping primary masks');
  } else assert.equal(data.all('layout=').length,0);
  const reloads=tune?0:1;
  if (tune) assert.ok(days<360 && !checkpoint);
  assert.equal(info.args,'30000000 4 '+lanes+' '+days+' '+reloads+' 2 2 1 0 1 1 1 8 37 '+side+checkpoint+(physical?' --physical-primary':pinned?' --pin-lanes':classes?' --group-town-cores':'')+' --temporal '+mask+' '+width+' --runtime');
  match(h,{seed:464384013,rows:30000000,cities:4,reload:reloads,regions:2,trace:2,workshops:1,prepared:0,
    local:1,basins:1,capital:1,grain:8,flags:37,main_lanes:lanes-side,warmup_ticks:0});
  match(one(data,'regions='),{regions:30000,anchored_commuters:12000000,integrated_person_ticks:n*30000000});
  match(one(data,'workshops='),{workshops:7500000,independent_jobs:7460000*days,team_jobs:40000*days,arrivals:160000*days});
  match(one(data,'capital_plan='),{global_count:40000,homeward_trips:40000*days});
  match(one(data,'districts='),{districts:29996,agents:11840000});
  const audit=one(data,'audit_ms='),saved=tune?null:one(data,'save_ms=');
  match(audit,{visits:n*5000,trips:160000*days});
  if (days===1 || days===360) ss.equalRun(data,archive(days===1?'v040-short':'v040-year'));
  if (checkpoint) match(one(data,'resumed_tick='),{resumed_tick:h.checkpoint_tick,byte_equal:saved.bytes});
  if (days>360) history(data);
  const r=one(data,'temporal_steps='),rows=data.all('temporal_day=');
  match(r,{temporal_steps:n,result:'PASS',windows:Math.ceil(days/30)});
  assert.equal(rows.length,Math.ceil(days/30),'incomplete windows');
  let ticks=0,wall=0,cpu=0,batches=0;
  const windows=rows.map((row,i)=>{
    const steps=Math.min(180000,n-ticks);
    ticks+=steps;
    match(row,{temporal_day:Math.min(30*(i+1),days),steps});
    wall+=positive(row.wall_ms,'wall');cpu+=positive(row.cpu_ms,'CPU');
    const calls=integer(row.commits);
    assert.ok(calls<=steps && calls*width>=steps);
    batches+=calls;
    const rate=steps*1000/row.wall_ms;
    close(row.steps_per_s,rate,.00001);
    return rate;
  });
  close(r.advance_wall_ms,wall,.000002*rows.length);
  close(r.advance_cpu_ms,cpu,.000002*rows.length);
  const hz=n*1000/wall,worst=Math.min(...windows);
  close(r.advance_steps_per_s,hz,.00001);
  close(r.worst_steps_per_s,worst,.00001);
  close(positive(r.commit_ms,'commit')+number(r.host_ms),wall,.000002*(rows.length+1));
  assert.ok(+r.host_ms>=0);
  const init=positive(one(data,'initialize_ms=').initialize_ms,'init'),excluded=number(r.checkpoint_excluded_ms);
  if (tune) {
    assert.equal(excluded,0);
    assert.equal(data.all('load_ms=').length+data.all('save_ms=').length,0);
  } else {
    const reload=positive(one(data,'load_ms=').load_ms,'reload'),save=positive(saved.save_ms,'save');
    assert.ok(save+reload<=excluded+.1 && integer(saved.bytes)>0);
  }
  const total=positive(one(data,'program_ms=').program_ms,'total');
  assert.ok(init+wall+excluded+positive(audit.audit_ms,'audit')<=total+1 && total<=info.wall*1000+5);
  const x=one(data,'window_exec='),s=one(data,'runtime_steps='),cut=one(data,'window_cuts=');
  const singles=integer(x.singles),ranges=integer(x.ranges);
  const systems=mask&512?2:1;
  match(x,{window_exec:batches,primary_ticks:n,host_saves:reloads,batch_calls:systems*ranges,
    batch_ticks:systems*(n-singles),range_ticks:n-singles});
  if (mask&512) {
    const flow=one(data,'city_streams=');
    match(flow,{city_streams:batches,consumed_arrivals:160000*days});
    const skipped=integer(flow.skipped_city_ticks);
    assert.ok(skipped<=4*n && (width===1?skipped===0:skipped>0));
  }
  if (mask&131072) assert.ok(integer(one(data,'indexed_transfers=').indexed_transfers)>0 || checkpoint);
  if ((mask&262144) && (mask&(8192|16384))) {
    const hits=integer(one(data,'shared_after_load=').batched_directions);
    assert.ok(hits>0 || checkpoint,'missing direct direction reads');
  }
  if ((mask&256) && !(mask&(8192|16384))) assert.ok(integer(one(data,'shared_after_load=').shared_after_load)>0 || checkpoint);
  if (mask&4096) assert.ok(integer(one(data,'shared_after_load=').ordered_releases)>0 || checkpoint);
  if (mask&(8192|16384)) assert.ok(integer(one(data,'shared_after_load=').packed_moves)>0 || checkpoint);
  assert.equal(singles+ranges,batches);
  if (mask&1024) {
    const lent=integer(x.assisted_ranges);
    assert.ok(lent<=ranges && integer(x.loans)>=lent && +x.loans<=(lanes-side)*lent);
  }
  if (mask&64 && lanes-side>1 && width>1) {
    assert.ok(integer(x.parallel_ranges)>0 && +x.parallel_ranges<=ranges &&
              integer(x.parallel_ticks)>0 && +x.parallel_ticks<=+x.range_ticks);
  }
  assert.ok(integer(x.max_steps)<=width && +x.max_steps*batches>=n && +x.town_owners<=integer(x.town_wakes));
  if (width>1) assert.ok(ranges>0 && +x.batch_ticks>0 && +x.town_owners<+x.town_wakes,'fast path inactive');
  else assert.equal(ranges,0);
  match(s,{runtime_steps:n,runtime_boundary:n,primary:lanes-side,independent:side,reattached:reloads,
    joins:side?batches:0,fallback_steps:0,system_10:n,system_20:(mask&512)?batches:n,system_30:n,system_40:n,system_50:batches});
  const keys=['request','bound','command','action','external','observation','save','migration','feedback','missing','dependency','stale'];
  assert.equal(keys.reduce((a,k)=>a+integer(cut[k]),0),batches);
  match(cut,{stale:0,dependency:0,missing:0});
  const timings=one(data,'phase_totals_ms=');
  close(number(timings.primary)+number(timings.tail_wait)+number(timings.finish),r.commit_ms,.00001);
  const latency=one(data,'commit_latency ');
  match(latency,{n:batches});
  assert.ok(integer(latency.worst_index)<batches);
  const [p50,p95,p99,max]=['p50_ms','p95_ms','p99_ms','max_ms'].map(k=>positive(latency[k],k));
  assert.ok(p50<=p95 && p95<=p99 && p99<=max && +latency.mean_ms<=max);
  close(latency.mean_ms,+r.commit_ms/batches,.000001);
  const events=one(data,'releases=');
  match(events,{completions:days*7500000});
  assert.equal(integer(events.arrivals),integer(data.row('districts=').arrived)+integer(data.row('regions=').trips)+200000*days);
  assert.ok(integer(events.releases)>+events.arrivals);
  if (days===1) {
    match(events,{releases:87135767,arrivals:23671257});
    match(x,{town_wakes:5081915});
  }
  close(events.events_per_s,(+events.releases+ +events.arrivals+ +events.completions)*1000/wall,1);
  return {label:info.name,program:info.program,runtime:true,tune,lanes,side,grain:8,flags:37,steps:n,mask,width,
    physical,pinned,classes,hz,worst,windows,us:wall*1000/n,batches,p50,p95,p99,max,joins:+s.joins,singles,digest:audit.digest,
    events:+events.events_per_s,wall:info.wall,cpu:info.cpu,peakMiB:Math.round(Math.max(info.peakBytes,
      ...data.all('process ').map(p=>number(p.peak_working_set_bytes)))/1048576)};
}
function replayRun(data,info,mask,width) {
  assert.ok(mask&32);
  const oracle=info.args.endsWith('--runtime-ss');
  const prefix=info.args.split(' --temporal ')[0];
  const pinned=prefix.endsWith(' --pin-lanes');
  const classes=prefix.endsWith(' --group-town-cores');
  const args=prefix.replace(/ --(?:pin-lanes|group-town-cores)$/,'');
  assert.match(info.args,/ --runtime(?:-ss)?$/);
  assert.match(data.lines.at(-1),/ differences=0 result=PASS$/);
  const proof=one(data,'compared_event_steps='),r=one(data,'runtime_steps=');
  const result=ss.replay(data,{...info,args,oracle});
  const n=result.steps,calls=integer(proof.observations),fast=integer(proof.fast_ranges);
  const h=one(data,'ss_replay '),side=integer(h.town_lanes);
  if (pinned || classes) verifyLaneMasks(data,integer(h.lanes),side,classes);
  else assert.equal(data.all('layout=').length,0);
  match(proof,{compared_event_steps:n,grouped_town_calls:fast,fast_ticks:n-(calls-fast)});
  assert.ok(fast<=calls && calls<=n && calls*width>=n && +proof.fast_ticks<=fast*width);
  if (width>1 && n>=110 && +h.rows>=600000) assert.ok(fast>0 && calls<n,'missing batched differential');
  if (width===1) assert.equal(calls,n);
  match(r,{runtime_steps:n,runtime_boundary:n,primary:+h.lanes-side,independent:side,reattached:data.last.reads,
    joins:side?calls:0,fallback_steps:0,system_10:n,system_20:(mask&512)?calls:n,system_30:n,system_40:n,system_50:calls});
  return {label:info.name,program:info.program,wall:info.wall,cpu:info.cpu,runtime:true,oracle,pinned,mask,width,
    calls,fast,rows:+h.rows,...result};
}
function endpoints(data,info) {
  const mask=integer(info.args);
  assert.ok(mask&32);
  match(one(data,'endpoint_seed='),{endpoint_seed:464384013,mask,rows:600000});
  const tests=data.all('center=');
  assert.equal(tests.length,9);
  for (const [i,center] of [100,110,1300,2799,3000,4199,6000,6100,100].entries())
    match(tests[i],{center,closures:i===8?0:5,first:center-2,last:center+4,endpoints:7});
  const r=one(data,'compared_endpoints=');
  match(r,{compared_endpoints:63,ticks:252,inputs:12,events:3976177,joins:46314,moves:11040,
    equal_bytes:3748689273,rejects:3,differences:0,result:'PASS'});
  assert.equal(integer(r.ranges)+integer(r.singles),integer(r.barriers));
  assert.ok(+r.ranges>0 && +r.singles>0 && +r.barriers<252 && +r.barriers>=63);
  assert.match(data.lines.at(-1),/ result=PASS$/);
  return {label:info.name,program:info.program,mask,...r};
}
function townBoundaries(data,days=96000) {
  const rows=data.all('local_boundary=');
  assert.equal(rows.length,Math.ceil(days/3000));
  for (const [i,row] of rows.entries()) {
    const d=Math.min(days,(i+1)*3000);
    match(row,{local_boundary:d*6000});
    assert.equal(integer(row.sent),integer(row.arrived)+integer(row.active));
    assert.ok(+row.sent<=d*80 && +row.sent>(d-1)*80 && +row.active<=40 && integer(row.hops)>+row.arrived);
    integer(row.changes);
    for (const k of ['receipt','history']) assert.match(row[k],/^\d+$/);
  }
  return rows;
}
function lifetime(data,info) {
  const days=integer(info.args),steps=days*6000;
  assert.ok(days>=1 && days<=96000);
  match(one(data,'local_lifetime='),{local_lifetime:days,rows:1000,places:1,lanes:1,
    restore_lanes:4,flags:37,grain:8,temporal:2176,width:256});
  const rows=townBoundaries(data,days),r=one(data,'lifetime_ticks=');
  match(r,{lifetime_ticks:steps,reloads:rows.length,compared_steps:64*rows.length,
    digest:rows.at(-1).history,tail_delivered:80*days,differences:0,result:'PASS'});
  positive(r.wall_ms,'lifetime');
  assert.ok(number(r.cpu_ms)>=0 && integer(r.batches)*256>=steps && +r.batches<steps);
  if (days===96000) {
    assert.ok(integer(r.admissions)>0 && integer(r.arrivals)>0);
    match(r,{tail_digest:'4991429797294899285',digest:'6659448501757690462'});
    match(rows.at(-1),{sent:7679998,arrived:7679979,active:19});
  }
  return {label:info.name,program:info.program,...r};
}
function history(data) {
  const h=one(data,'combined '),rows=data.all('history_end='),days=integer(h.days);
  assert.equal(rows.length,Math.ceil(days/30));
  let last=0;
  const segments=rows.map(({history_ms,...r},i)=>{
    positive(history_ms,'archive verification');
    match(r,{history_end:Math.min(days,30*(i+1))*6000});
    assert.equal(integer(r.sent),integer(r.arrived)+integer(r.active));
    assert.ok(+r.sent>last);
    last=+r.sent;
    assert.ok(integer(r.history_bytes)>+h.rows && integer(r.history_crc)<=4294967295);
    for (const k of ['cities','freight','jobs','region','villages']) assert.match(r[k],/^\d+$/);
    integer(r.future);
    return r;
  });
  const final=one(data,'districts=');
  match(rows.at(-1),{future:0,sent:final.sent,arrived:final.arrived,villages:final.arrival_digest,
                     jobs:one(data,'workshops=').work_digest});
  const {commits,check_ms,...restart}=one(data,'history_restart=');
  const checkpoint=integer(h.checkpoint_tick),steps=Math.min(64,days*6000-checkpoint);
  match(restart,{history_restart:checkpoint,compared_steps:steps,uninterrupted_lanes:4,restored_lanes:1,differences:0});
  assert.ok(integer(commits)>=1 && +commits<=steps && integer(restart.post_crc)<=4294967295);
  for (const k of ['admissions','arrivals','completions','post_bytes']) positive(restart[k],k);
  positive(check_ms,'restart');
  positive(one(data,'history_first_load_ms=').history_first_load_ms,'restore');
  return {segments,restart};
}
// Earlier exploratory runs predate extrema checks. A formal comparison
// always needs both auditors, with every applicant and the ordered digest.
function rejectionPairs(data) {
  const h=one(data,'competition '),totals=one(data,'seats=');
  match(h,{method:4,audit_pairs:0});
  match(one(data,'audit_lanes='),{audit_equal:1,audit_lanes:h.input_lanes});
  const rows=data.all('rejection_pair=');
  assert.equal(rows.length,10,'missing independent audit');
  const times=[[],[]];
  rows.forEach((v,i)=>{
    const index=Math.floor(i/2),mode=(index+i)%2;
    match(v,{rejection_pair:1+index,extrema:mode,checked_rows:h.rows,
      checked_proposals:totals.proposals,checked_digest:totals.digest});
    times[mode].push(positive(v.elapsed_ms,'audit time'));
  });
  return times;
}
function checkRecord(entry) {
  const {info,raw}=entry;
  assert.equal(info.exit,0);
  positive(info.wall,'wall');assert.ok(number(info.cpu)>=0);
  assert.ok(Number.isFinite(Date.parse(info.utc)));
  const data=ss.parse(raw);
  // A second result line must not turn an earlier failed process into a pass.
  const outcome=info.program==='temporal_probe'?'probe_result=PASS':'result=PASS';
  assert.deepEqual(raw.match(/\b(?:probe_)?result=\S+/g),[outcome],'one successful process required');
  assert.ok(data.lines.at(-1).endsWith(outcome),'output after result');
  // The old interchange format lists the two files on one line.
  if (info.program!=='interchange') for (const line of data.lines) {
    const keys=new Set();
    for (const [,key] of line.matchAll(/([a-zA-Z0-9_.]+)=([^\s]+)/g)) {
      assert.ok(!keys.has(key),'duplicate field '+key);
      keys.add(key);
    }
  }
  return data;
}
function check(entry) {
  const {info,raw}=entry;
  const data=checkRecord(entry);
  if (info.program==='temporal_parts') return part(data,info);
  if (info.program==='temporal_lifetime') return lifetime(data,info);
  if (info.program==='temporal_endpoints') return endpoints(data,info);
  if (info.program==='temporal_probe') return {label:info.name,...probe(data,info)};
  const mode=/ --temporal (\d+) (\d+)(?= (?:--uncapped )?--runtime(?:-ss)?$|$)/.exec(info.args);
  if (mode) {
    const mask=integer(mode[1]),width=integer(mode[2]);
    assert.ok(mask<=4194303 && (!(mask&512) || (mask&64)) && (!(mask&64) || (mask&32)) && width>=1 && width<=256 && ['replay','combined','observe'].includes(info.program));
    if (mask>524287) assert.ok(info.program==='combined' && (mask&32) && info.name.startsWith('tune-'));
    if (mask&65536) assert.ok(mask&16384,'combining groups requires a converging frontier');
    if (mask&32768) assert.ok((mask&1024) && (mask&64),'chain lending requires a parallel window');
    if (mask) match(one(data,'temporal_mask='),{temporal_mask:mask,max_width:width});
    if (info.program==='replay') return replayRun(data,info,mask,width);
    if (info.program==='observe') {
      const selection=info.args.includes(' --serve-selection --temporal ');
      const plain={...info,selection,args:info.args.replace(mode[0],'').replace(' --serve-selection','')};
      if (width>1) {
        const uncapped=plain.args.endsWith(' --uncapped --runtime');
        const args=plain.args.replace(/ (?:--uncapped )?--runtime$/,'');
        const report=ss.observe(data,{...info,args,grouped:true,uncapped});
        return observation(data,plain,{...report,label:info.name,program:'observe',runtime:true,
          wall:info.wall,cpu:info.cpu,peakMiB:integer(info.peakBytes)/1048576},mask,width);
      }
      assert.ok(!(mask&(32|64|512|1024)));
      return observation(data,plain,ss.check({info:plain,raw}),mask);
    }
    if (mask&32) return windowRun(data,info,mask,width);
    assert.equal(width,1);
    const legacy={...info,args:info.args.replace(mode[0],'')};
    return {...ss.check({info:legacy,raw}),mask,width};
  }
  assert.equal(data.all('temporal_mask=').length,0);
  const result=ss.check(entry);
  if (info.program==='competition' && data.all('rejection_pair=').length) rejectionPairs(data);
  if (info.program==='observe') return observation(data,info,result);
  return result;
}
function verify(entries) {
  assert.ok(entries.length,'empty group');
  const seen=new Map();
  return entries.map(entry=>{
    const {info,raw}=entry;
    try {
      const result=check(entry);
      if (info.program==='combined') {
        const key=info.args.split(' ').slice(0,12).join(' '),data=ss.parse(raw);
        if (seen.has(key)) ss.equalRun(data,seen.get(key));
        else seen.set(key,data);
      }
      return result;
    } catch(e) {e.message=info.name+' '+e.message;throw e;}
  });
}
function writePack(target,entries) {
  verify(entries);
  fs.mkdirSync(path.dirname(target),{recursive:true});
  fs.writeFileSync(target,entries.map(({info,raw})=>'@@run '+JSON.stringify(info)+'\n'+raw.trimEnd()+'\n').join(''),{flag:'wx'});
}
function main(args) {
  if (args[0]==='--report' || args[0]==='--brief') {
    assert.equal(args.length,2,args[0]+' manifest.json');
    const {report,brief}=require('./temporal-report.cjs');
    const summary=report(args[1]);
    console.log(args[0]==='--brief'?brief(summary):JSON.stringify(summary,null,2));
    return;
  }
  const pack=args[0]==='--pack'?args.splice(0,2)[1]:null;
  assert.ok(args.length,'node tools/check-temporal.cjs [--pack file.sslog] group ...');
  const entries=args.flatMap(ss.readGroup).sort((a,b)=>a.info.utc.localeCompare(b.info.utc));
  if (pack) writePack(pack,entries);
  else for (const row of verify(entries)) console.log(JSON.stringify(row));
  console.log('validated='+entries.length);
}
module.exports={check,checkRecord,verify,verifyLaneMasks,writePack,describe,validatePairs,history,townBoundaries,rejectionPairs,replayRun,lifetime};
if (require.main===module) main(process.argv.slice(2));
