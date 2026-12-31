'use strict';
// Validate raw output from ss.ps1. Preserve digests as decimal strings.
// Packed logs contain one @@run <stats.json> line followed by verbatim stdout
// (line endings normalized to LF). No executable, archive or local path needed.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');

const historical=parse(fs.readFileSync(path.join(__dirname,'../docs/benchmarks/Year/year-capital.txt'),'utf8'));
const day={towns:'535908654610780944',combined:'13063591104199888982'};
function fields(line) {
  return Object.fromEntries([...line.matchAll(/([a-zA-Z0-9_.]+)=([^\s]+)/g)].map(m=>[m[1],m[2]]));
}
function parse(data) {
  const lines=data.trim().split(/\r?\n/);
  return {lines,row:prefix=>fields(lines.find(x=>x.startsWith(prefix))||''),
    all:prefix=>lines.filter(x=>x.startsWith(prefix)).map(fields),last:fields(lines.join('\n'))};
}

function number(x) {
  assert.ok(x!=='' && x!=null && Number.isFinite(+x),'missing or invalid number '+x);
  return +x;
}
function close(a,b,tolerance,label) {
  assert.ok(Math.abs(number(a)-number(b))<=tolerance,label+' '+a+' vs '+b);
}
function matches(record,expected) {
  for (const [key,value] of Object.entries(expected)) assert.equal(record[key],String(value),key);
}
function args(header,values,names) {
  const keys=names.split(' ');
  assert.ok(values.length<=keys.length,'unexpected parameters');
  values.forEach((v,i)=>{if (keys[i]!=='_') matches(header,{[keys[i]]:v});});
}
function equalRun(a,b) {
  for (const prefix of ['regions=','workshops=','crossing ','street_cells=','capital_plan=',
      'districts=','initial_ordinary=','coverage_level=']) {
    const expected=b.row(prefix),actual=a.row(prefix);
    assert.ok(Object.keys(expected).length,'missing '+prefix);
    matches(actual,expected);
  }
  for (const key of ['visits','trips','digest']) assert.equal(a.row('audit_ms=')[key],b.row('audit_ms=')[key],key);
}
function samples(stats,n) {
  assert.equal(number(stats.n),n);
  assert.ok(number(stats.p50_ms)>=0 && +stats.p50_ms<=number(stats.p95_ms) &&
    +stats.p95_ms<=number(stats.p99_ms) && +stats.p99_ms<=number(stats.max_ms));
  assert.ok(number(stats.mean_ms)>=0 && +stats.mean_ms<=+stats.max_ms);
  assert.ok(Number.isInteger(number(stats.worst_index)) && +stats.worst_index>=0 && +stats.worst_index<n);
}
function distribution(data,n) {
  const groups=data.all(n>2160000 && data.lines[0].startsWith('mode=settlements')?'segment_ticks ':'all_ticks ');
  const segmented=n>2160000;
  assert.equal(groups.length,segmented?Math.ceil(n/180000):1,'number of percentile sets');
  let count=0,worst=-1,tick=-1,total=0;
  for (const stats of groups) {
    const size=segmented?Math.min(n-count,180000):n;
    samples(stats,size);
    if (+stats.max_ms>worst) {worst=+stats.max_ms;tick=count+number(stats.worst_index);}
    count+=size;
    total+=size*number(stats.mean_ms);
  }
  if (data.last.pure_step_ms) close(+data.last.pure_step_ms/n,total/n,.00000051,'mean');
  const slow=data.all('slow_tick=');
  if (+data.row('combined ').trace) {
    assert.ok(slow.length>0);
    matches(slow[0],{slow_tick:tick});
    close(slow[0].elapsed_ms,worst,.000001,'slowest step');
    slow.forEach((s,i)=>{
      assert.ok(number(s.slow_tick)<n && (!i || number(s.elapsed_ms)<=+slow[i-1].elapsed_ms));
    });
  }
  return {mean:1000*number(data.last.pure_step_ms??total)/n,
    p99:segmented?null:1000*number(groups[0].p99_ms),max:1000*worst,tick};
}
function timeline(data,n) {
  const l=data.row('advance_steps='),budget=data.row('budget_ms=');
  const windows=data.all('ss_window_day=');
  assert.equal(windows.length,Math.ceil(n/180000));
  matches(l,{advance_steps:n,windows:windows.length});
  let count=0,wall=0,cpu=0,pure=0,over=0,late=0,peak=0,passed=0,worst=Infinity,worstDay=0;
  for (const w of windows) {
    const size=Math.min(n-count,180000);
    count+=size;
    matches(w,{steps:size,ss_window_day:count/6000});
    wall+=number(w.wall_ms);
    cpu+=number(w.cpu_ms);
    pure+=size*number(w.step_mean_ms);
    over+=number(w.over_budget);
    late+=number(w.late_steps);
    assert.ok(+w.over_budget>=0 && +w.over_budget<=+w.late_steps && +w.late_steps<=size);
    assert.ok(number(w.backlog_peak_ms)>=number(w.backlog_end_ms) && +w.backlog_end_ms>=0);
    peak=Math.max(peak,+w.backlog_peak_ms);
    close(w.steps_per_s,1000*size/number(w.wall_ms),.001,'window Hz');
    passed+=+w.steps_per_s>=2000;
    if (+w.steps_per_s<worst) {worst=+w.steps_per_s;worstDay=+w.ss_window_day;}
  }
  matches(l,{passing_windows:passed,worst_window_day:worstDay});
  assert.equal(worst,number(l.worst_steps_per_s));
  matches(budget,{over_budget:over,late_steps:late});
  assert.equal(number(budget.budget_ms),.5);
  assert.equal(peak,number(budget.backlog_peak_ms));
  assert.equal(+windows.at(-1).backlog_end_ms,number(budget.backlog_end_ms));
  const at=number(budget.backlog_peak_tick),steps=number(budget.recovery_steps),ms=number(budget.recovery_ms);
  assert.ok(at>=0 && at<n && (budget.peak_recovered==='0' || budget.peak_recovered==='1'));
  if (+budget.peak_recovered && peak>0) {
    assert.ok(steps>0 && at+steps<n && ms>=0);
    // The last step is allowed to clear more than the remaining backlog.
    assert.ok(steps*.5-ms>=peak-.000001 && steps*.5-ms<=peak+.500001);
  } else {
    assert.ok(steps===0 && ms===0 && (!peak || +budget.backlog_end_ms>0));
  }
  close(wall,l.advance_wall_ms,.000002*windows.length,'elapsed windows');
  close(cpu,l.advance_cpu_ms,.000002*windows.length,'CPU windows');
  close(l.advance_steps_per_s,1000*n/wall,.001,'overall Hz');
  close(+l.pure_step_ms/n,pure/n,.00000051,'partitioned mean');
  close(+l.pure_step_ms+number(l.scheduling_and_observation_ms),wall,.000002*(windows.length+1),'overhead');
  assert.ok(+l.scheduling_and_observation_ms>=0 && number(l.checkpoint_excluded_ms)>=0);
}

function simulation(data,info) {
  const l=data.last,combined=info.program==='combined';
  const h=data.row(combined?'combined ':'mode=settlements ');
  args(h,info.args.split(' '),combined?
    'rows cities lanes days reload regions trace workshops prepared local basins capital grain flags town_lanes checkpoint_tick':
    'places share lanes days dense stagger compact basins grain profile flags');
  const n=number(h.days)*6000,full=combined && h.rows==='30000000';
  if (l.advance_steps) timeline(data,n);
  else assert.ok(['day','towns','full'].includes(info.name),'missing advance metrics');
  const stats=distribution(data,n);
  if (combined) {
    matches(h,{seed:464384013,warmup_ticks:0});
    if (h.main_lanes) assert.equal(+h.main_lanes+number(h.town_lanes),+h.lanes);
    if (+h.reload) {
      assert.ok(number(l.save_ms)>0 && number(l.load_ms)>0 && number(l.bytes)>0);
      if (h.checkpoint_tick) matches(data.row('resumed_tick='),{resumed_tick:h.checkpoint_tick,byte_equal:l.bytes});
    }
    if (full) {
      matches(h,{cities:4,reload:1,regions:2,trace:2,workshops:1,prepared:0,local:1,basins:1,capital:1});
      matches(data.row('regions='),{regions:30000,anchored_commuters:12000000,integrated_person_ticks:n*30000000});
      matches(data.row('workshops='),{workshops:7500000,independent_jobs:7460000*h.days,
        team_jobs:40000*h.days,arrivals:160000*h.days});
      matches(data.row('capital_plan='),{global_count:40000,homeward_trips:40000*h.days});
      matches(data.row('districts='),{districts:29996,agents:11840000});
      matches(data.row('audit_ms='),{visits:n*5000,trips:160000*h.days});
      if (n===2160000) equalRun(data,historical);
    }
  } else {
    assert.equal(+l.with_tail_delivered,number(l.agents)*2*h.days);
    assert.equal(+l.arrived+number(l.tail_on_road)+number(l.tail_pending),+l.with_tail_delivered);
    if (n===576000000 && h.places==='1' && h.share==='4' && h.stagger==='250' && h.basins==='0')
      matches(l,{agents:40,sent:7679998,arrived:7679979,tail_pending:2,tail_on_road:19,
        with_tail_delivered:7680000,with_tail_digest:'4991429797294899285',digest:'6659448501757690462'});
  }
  if (combined && h.rows==='600000' && n===3078000 && h.capital==='1' && h.basins==='1')
    matches(data.row('audit_ms='),{visits:307800000,trips:82080000,digest:'7560292992178246927'});
  if (n===6000 && (full || (!combined && h.places==='30000' && h.share==='40' && h.basins==='1' && h.stagger==='250'))) {
    matches(l,{digest:full?day.combined:day.towns});
    matches(data.row('districts='),{arrived:23460537,wait_ticks:548118235});
  }
  return {lanes:+h.lanes,side:+h.town_lanes||0,grain:h.grain,flags:h.flags,steps:n,
    hz:+l.advance_steps_per_s||null,...stats,digest:l.digest};
}
function replay(data,info) {
  const h=data.row('ss_replay '),l=data.last;
  args(h,info.args.split(' '),'rows lanes days camera until grain flags town_lanes');
  matches(h,{seed:464384013,reference_lanes:info.oracle?+h.lanes:1,input:'bridge_cycle_v1',exhaustive:h.rows==='100000'?1:0});
  matches(l,{differences:0,steps:h.until});
  const n=number(l.steps);
  const cuts=new Set([0,100,101,110,1300,1301,n]);
  if (!+h.exhaustive) [2799,2800,4199,4200].forEach(t=>cuts.add(t));
  for (let t=3000;t<=n;t+=3000) cuts.add(t);
  const checkpoints=data.all('checkpoint=');
  assert.deepEqual(checkpoints.map(x=>+x.checkpoint),[...cuts].filter(t=>t<=n).sort((a,b)=>a-b));
  const resumes=data.all('resume=');
  assert.deepEqual(resumes.map(x=>+x.resume),[100,3000].filter(t=>t<=n));
  matches(l,{reads:resumes.length,snapshots:checkpoints.length+Number(n>=110)});
  for (const r of resumes) matches(r,{byte_equal:checkpoints.find(x=>x.checkpoint===r.resume).byte_equal});
  if (n>=110) {
    matches(data.row('background_equal='),{tick:110,background_equal:checkpoints.find(x=>x.checkpoint==='110').byte_equal});
    assert.ok(+l.pauses>0 && +l.admissions>0 && (+l.publications>0)===Boolean(+h.camera));
  }
  if (n>=100 && +h.exhaustive) matches(l,{corrupt_rejected:1});
  assert.equal(number(l.compared_bytes),checkpoints.reduce((sum,x)=>sum+number(x.byte_equal),0)+Number(l.background_equal||0));
  assert.deepEqual(data.all('boundary=').map(x=>+x.boundary),Array.from({length:Math.floor(n/1000)},(_,i)=>(i+1)*1000));
  if (h.rows==='30000000' && n===6000)
    matches(l,{audit:day.combined,departures:23818179,admissions:87135767,arrivals:23671257,
      settlements:512160,moves:343040,completions:7500000,compared_bytes:30748981587});
  return {lanes:+h.lanes,steps:n,admissions:l.admissions,compared:l.compared_bytes,digest:l.audit};
}
function production(data,info) {
  const h=data.row('production ');
  args(h,info.args.split(' '),'days layout');
  matches(h,{groups:7500000,independent:7460000,teams:40000,event_log:1});
  matches(data.last,{differences:0});
  const variants=data.all('variant=');
  assert.equal(variants.length,+h.days*4);
  for (let i=1;i<=+h.days;++i) {
    const same=variants.filter(x=>+x.day===i).sort((a,b)=>+a.variant- +b.variant);
    assert.equal(same.length,4);
    same.forEach((x,j)=>matches(x,{variant:j,completions:7500000*i,
      rate_changes:same[0].rate_changes,signature:same[0].signature}));
  }
  for (const [key,n] of [['all_orders ',6000],['fixed_only ',3000],['with_attendance ',3000]]) {
    const sets=data.all(key);
    assert.equal(sets.length,variants.length);
    for (const s of sets) samples(s,n);
  }
  return {steps:+h.days*6000,digest:data.last.work_digest};
}
function allocation(x,rows) {
  assert.equal(number(x.assigned)+number(x.unmatched),rows);
  assert.ok(number(x.displaced)<=number(x.proposals));
  if (rows===30000000) matches(x,{seats:27000000,proposals:61677836,assigned:27000000,
    unmatched:3000000,displaced:20827595,first_choice:13136743,digest:'8532160628563337592'});
}
function competition(data,info) {
  const h=data.row('competition '),l=data.last;
  const reuse=h.method==='3';
  args(h,info.args.split(' '),'rows input_lanes method scattered budget order '+(reuse?'reuse_pairs':'audit_pairs'));
  matches(h,{seed:4242,scattered:1});
  allocation(l,+h.rows);
  assert.ok([0,1,2,3,4].includes(+h.method));
  if (+h.method===2 || reuse || h.method==='4') {
    matches(l,{compared_choices:4*h.rows,compared_offers:l.proposals,final_rows:h.rows,differences:0});
    if (h.method==='4') {
      matches(l,{verified_slices:Math.ceil(number(l.proposals)/number(h.budget)),
        verified_evictions:l.displaced,verified_decisions:l.proposals});
      assert.equal(data.all('verified_slices=').length,1);
    }
    if (reuse) matches(l,{regenerated:h.rows,incomplete_rejected:1});
    if (l.audit_lanes || info.name==='audit4' || reuse) {
      matches(l,{audit_equal:1,audit_lanes:h.input_lanes});
      assert.ok(number(l.worker_audit_ms)>0);
    }
    const field=reuse?'reuse_pair':'audit_pair';
    const timings=data.all(field+'=');
    assert.equal(timings.length,2*number(h[field+'s']||0));
    timings.forEach((v,i)=>{
      const round=1+Math.floor(i/2);
      matches(v,{[field]:round,[reuse?'recycled':'parallel']:(round+i)%2?0:1,checked_rows:h.rows,
        checked_proposals:l.proposals,checked_digest:l.digest});
      assert.ok(number(v.elapsed_ms)>0);
      if (reuse) {
        assert.ok(number(v.prepare_ms)>0 && number(v.compute_ms)>0);
        close(+v.prepare_ms+ +v.compute_ms,v.elapsed_ms,.000002,'recycled allocation');
      }
    });
  }
  else {
    close(number(l.setup_ms)+number(l.solve_ms),l.setup_plus_solve_ms,.000002,'setup and solve');
    samples(data.row('slices '),Math.ceil(+l.proposals/number(h.budget)));
  }
  return {digest:l.digest,solveMs:+l.setup_plus_solve_ms||null};
}
function observe(data,info) {
  const h=data.row('observe '),p=data.row('mode=paced '),t=data.row('paced_ticks=');
  const a=info.args.split(' '),n=number(h.days)*6000,head=data.row('mode=headless ');
  const commits=info.grouped?number(data.row('display_commits=').display_commits):n;
  args(h,a,'rows cities stress regions _ _ _ workshops local basins _ capital _ _ _ _ town_lanes grain flags days _ _ _ wall_publish audit_lanes recycle _');
  matches(h,{seed:464384013,ticks:n});
  assert.equal(+(h.placement??0),+(a[26]??0),'thread placement mismatch');
  assert.ok([0,1,2,3,4,5].includes(+(h.placement??0)));
  if (+h.placement) {
    const m=[h.owner_mask,h.allocation_mask,h.drawing_mask].map(BigInt);
    assert.ok(m[0]>0n && m[1]>0n && (+h.placement!==2?m[2]>0n:m[2]===0n));
    assert.ok(!(m[0]&m[1] || m[0]&m[2] || m[1]&m[2]),'overlapping thread placement');
    if (+h.placement>=3) {
      const [workers,writer,core]=[h.pool_mask,h.writer_mask,h.reserved_mask].map(BigInt);
      assert.ok(workers>0n && writer>0n && (core&m[1])===m[1]);
      assert.ok(!(core&(workers|writer|m[2]|m[0])) && !(m[0]&workers),'unreserved allocation core');
    }
  }
  matches(head,{checked_ticks:n,lanes:1});
  if (h.rows==='30000000' && n===6000) matches(head,{digest:day.combined});
  const bytes=data.row('reference_bytes '),end=number(bytes['tick_'+n]);
  matches(p,{target_ticks_hz:info.uncapped?0:a[14],lanes:a[15],digest:head.digest,byte_equal:end});
  if (info.uncapped) {
    matches(h,{wall_publish:1});
    matches(t,{target_step_ms:'0.000000'});
    matches(data.row('limiter='),{limiter:'none',wait_calls:0,pacing_ms:'0.000000'});
    assert.ok(t.final_lag_ms===undefined && !data.all('paced_deadline_lag ').length);
  } else if (data.all('limiter=').length)
    matches(data.row('limiter='),{limiter:'deadline',wait_calls:commits});
  matches(t,{paced_ticks:n,publish_hz:a[20]});
  const save=data.row('checkpoint_byte_equal=');
  matches(save,{tick:110,checkpoint_byte_equal:bytes.tick_110,empty_snapshot_slots:0});
  assert.ok(number(save.physical_bytes)>0 && end>0 && number(save.capture_submit_ms)>0);
  for (const m of ['fixed','flight','restore+flight']) {
    const rows=data.all('mode='+m+' ');
    assert.equal(rows.length,+h.stress===2?1:0);
    for (const r of rows) matches(r,{lanes:a[15],checked_ticks:n,digest:head.digest,byte_equal:end});
  }
  assert.equal(number(t.frames)+number(p.missed_frame_slots),number(p.frame_slots));
  assert.ok(number(t.missed_before_end)<=+p.missed_frame_slots && number(t.published)+1>=number(p.last_read_sequence));
  close(t.actual_hz,n*1000/number(t.advance_ms),.00001,'paced throughput');
  close(t.with_save_drain_hz,n/number(p.elapsed_s),.001,'drained throughput');
  close(t.displayed_fps,+t.frames/+p.elapsed_s,.001,'frame rate');
  if (+h.daily_timing || +h.days===30) {
    const days=data.all('paced_day=');
    assert.equal(days.length,+h.days);
    let span=0;
    for (const [d,v] of days.entries()) {
      matches(v,{paced_day:d+1,day_boundary:(d+1)*6000});
      const wall=number(v.day_wall_ms);
      span+=wall;
      close(v.day_hz,6000000/wall,.00001,'daily step rate');
      assert.ok(number(v.day_engine_ms)>0 && number(v.day_publication_ms)>=0 &&
        +v.day_engine_ms+ +v.day_publication_ms<=wall+.001);
      if (info.uncapped) assert.equal(v.day_end_lag_ms,undefined);
      else close(v.day_end_lag_ms,Math.max(0,span- +v.day_boundary*1000/+p.target_ticks_hz),
        d===days.length-1?1:.001,'end of day lag');
    }
    close(span,t.advance_ms,days.length*.000002,'day intervals');
    if (!info.uncapped) close(days.at(-1).day_end_lag_ms,t.final_lag_ms,.000001,'last tick lag');
  }
  const probe=data.row('probe=');
  assert.equal(number(probe.confirmed)+number(probe.pending),number(probe.issued));
  assert.ok(+probe.pending<=1);
  if (probe.pending_ms!==undefined) assert.ok(number(probe.pending_ms)>=0 && (+probe.pending || !+probe.pending_ms));
  if (t.fresh_frames!==undefined) {
    assert.equal(number(t.fresh_frames)+number(t.repeat_frames),+t.frames);
    assert.ok(+t.fresh_frames<=+t.published && number(t.longest_gap_ms)>0 && number(t.last_boundary)<=n);
    if (+h.wall_publish) assert.ok(+t.published<=Math.ceil(+t.advance_ms*+t.publish_hz/1000)+number(probe.issued)+1);
  }
  for (const label of ['input_to_boundary ','input_to_render ']) samples(data.row(label),+probe.confirmed);
  samples(data.row(info.grouped?'paced_commit ':'paced_engine '),commits);
  samples(data.row('paced_frame '),+t.frames);
  const tasks=data.all('assignment_mode=');
  assert.equal(tasks.length,+a[6] ? +h.days:0);
  if (+h.audit_lanes) assert.ok(tasks.length>1 && +h.audit_lanes<=16);
  if (+h.recycle) assert.ok(tasks.length>1 && +a[6]>=8);
  if (tasks.length && h.audit_lanes!==undefined) assert.ok(number(data.last.final_allocation_audit_ms)>0);
  tasks.forEach((x,i)=>{
    matches(x,{assignment_mode:a[6],commit_tick:(i+1)*6000,proposals_per_tick:a[22]||12288});
    if (h.recycle!==undefined) {
      matches(x,{recycled:+h.recycle && i>0?1:0,reserved_bytes:tasks[0].reserved_bytes});
      if (+h.recycle) assert.equal(number(x.release_ms),0);
    }
    assert.ok(number(x.observed_ready_tick)===0 || (+x.observed_ready_tick>i*6000 && +x.observed_ready_tick<=+x.commit_tick));
    if (x.intermediate_audit_ms!==undefined) {
      if (i+1===tasks.length) assert.equal(number(x.intermediate_audit_ms),0);
      else assert.ok(number(x.intermediate_audit_ms)>=0 && (+h.audit_lanes || +x.intermediate_audit_ms>0));
    }
    let checked=0;
    if (h.audit_lanes!==undefined) {
      checked=number(x.worker_audit_ms);
      const mid=i+1<tasks.length;
      if (mid && +h.audit_lanes) assert.ok(checked>0,'missing private audit');
      else assert.equal(checked,0,'unexpected private audit');
      assert.ok(number(x.release_ms)>=0 && (mid || +x.release_ms===0));
    }
    if (x.worker_ms) {
      assert.ok(number(x.compute_ms)>0 && number(x.permit_and_overhead_ms)>=0);
      close(x.worker_ms,number(x.setup_ms)+number(x.compute_ms)+number(x.permit_and_overhead_ms)+checked,.000003,'worker duration');
    }
    if (x.input_lanes) matches(x,{input_lanes:a[21]||1});
    assert.ok(number(x.commit_ms)>=0 && number(x.setup_ms)>0);
  });
  const seats=data.all('seats=');
  assert.equal(seats.length,tasks.length);
  for (const x of seats) allocation(x,+h.rows);
  return {lanes:+p.lanes,steps:n,hz:+t.actual_hz,frames:+t.frames,missed:+p.missed_frame_slots,digest:p.digest};
}
function interchange(data,info) {
  const l=data.last;
  matches(l,{mode:info.args.split(' ')[0],rows:1200000,cities:4,seed:464384013,capital:1});
  if (l.mode!=='write-compact') {
    matches(l,{compact:1,read_tick:l.mode==='relay'?310:3150,digest:'8240709812088718203'});
    assert.ok(+l.street_active>0 && number(l.final_equal)>0);
  }
  if (l.mode!=='verify') matches(l,{emitted_tick:l.mode==='relay'?3150:310});
  return {digest:l.digest};
}
const validate={combined:simulation,settlements:simulation,replay,production,competition,observe,interchange};
function check({info,raw}) {
  assert.equal(info.exit,0,'process failed');
  assert.ok(number(info.wall)>0 && number(info.cpu)>=0 && number(info.peakBytes)>=0);
  const data=parse(raw);
  assert.match(data.lines.at(-1),/\bresult=PASS$/);
  assert.ok(Object.hasOwn(validate,info.program),'unknown program '+info.program);
  const runtime=/ --runtime(?:-ss)?$/.test(info.args);
  const oracle=info.args.endsWith(' --runtime-ss');
  if (runtime) {
    assert.ok(oracle?info.program==='replay':['replay','combined','observe'].includes(info.program));
    info={...info,oracle,args:info.args.replace(/ --runtime(?:-ss)?$/,'')};
  }
  const uncapped=info.args.endsWith(' --uncapped');
  if (uncapped) assert.equal(info.program,'observe');
  info={...info,uncapped,grouped:false,args:info.args.replace(/ --uncapped$/,'')};
  const row=validate[info.program](data,info);
  const registered=data.all('runtime_steps=');
  if (runtime) {
    const lens=info.args.split(' '),gpu=info.program==='observe';
    const side=gpu?+lens[16]:row.side??+lens[7],lanes=gpu?+lens[15]:row.lanes;
    const ticks=gpu?+lens[19]*6000:row.steps;
    const scenes=gpu && +lens[2]===2?4:1;
    assert.equal(registered.length,scenes,'runtime dispatches');
    for (const [i,c] of registered.entries()) {
      const resumes=gpu?Number(scenes===4 && i===2):info.program==='replay'?+data.last.reads:+lens[4];
      matches(c,{runtime_steps:ticks,runtime_boundary:ticks,reattached:resumes,primary:lanes-side,independent:side,
        joins:side?ticks:0,fallback_steps:0,system_10:ticks,system_20:ticks,system_30:ticks,system_40:ticks,system_50:ticks});
      assert.ok(number(c.archive_schema)>0);
    }
    if (gpu) {
      const restored=data.row('recovery_ms=');
      assert.ok(number(restored.recovery_ms)>0);
      matches(restored,{byte_equal:data.row('reference_bytes ').tick_110});
    }
    row.runtime=true;
    row.oracle=oracle;
  } else assert.equal(registered.length,0);
  return {label:info.name,program:info.program,wall:info.wall,cpu:info.cpu,
    peakMiB:Math.round(Math.max(info.peakBytes,Number(data.last.peak_working_set_bytes||0))/1048576),...row};
}
function readTrial(file) {
  const dir=path.dirname(file);
  const info=JSON.parse(fs.readFileSync(file,'utf8').replace(/^\uFEFF/,''));
  const raw=fs.readFileSync(path.join(dir,'stdout.log'),'utf8').replace(/\r\n/g,'\n');
  const errors=path.join(dir,'stderr.log');
  if (fs.existsSync(errors)) assert.equal(fs.readFileSync(errors,'utf8').trim(),'','stderr in '+dir);
  return {info,raw};
}
function unpack(file) {
  const chunks=fs.readFileSync(file,'utf8').split(/^@@run /m);
  assert.equal(chunks.shift(),'','invalid log format');
  return chunks.map(s=>{
    const i=s.indexOf('\n');
    return {info:JSON.parse(s.slice(0,i)),raw:s.slice(i+1)};
  });
}
function readGroup(root) {
  if (fs.statSync(root).isFile()) return unpack(root);
  const entries=[];
  function visit(dir) {
    for (const f of fs.readdirSync(dir,{withFileTypes:true})) {
      const file=path.join(dir,f.name);
      if (f.isDirectory()) visit(file);
      if (f.isFile() && f.name==='stats.json') entries.push(readTrial(file));
      if (f.isFile() && f.name.endsWith('.sslog')) entries.push(...unpack(file));
    }
  }
  visit(root);
  return entries.sort((a,b)=>a.info.utc.localeCompare(b.info.utc));
}
function checkGroup(entries,root) {
  assert.ok(entries.length,'no results in '+root);
  const paired=new Map(),result=[];
  for (const entry of entries) {
    const {info,raw}=entry;
    try {
      result.push(check(entry));
      // Match only the same workload, diagnostic options, input and lane
      // budget. Grain, solver flags and lane split are tuning parameters.
      if (info.program==='combined') {
        const key=info.args.split(' ').slice(0,12).join(' ');
        const data=parse(raw);
        if (paired.has(key)) equalRun(data,paired.get(key));
        else paired.set(key,data);
      }
    } catch(error) {error.message=root+'/'+info.name+' '+error.message;throw error;}
  }
  return result;
}
function pack(dir,roots) {
  fs.mkdirSync(dir,{recursive:true});
  for (const root of roots) {
    const entries=readGroup(root);
    checkGroup(entries,root);
    const raw=entries.map(({info,raw})=>'@@run '+JSON.stringify(info)+'\n'+raw.trimEnd()+'\n').join('');
    fs.writeFileSync(path.join(dir,path.basename(root)+'.sslog'),raw,{flag:'wx'});
  }
}
function report(roots) {
  return roots.flatMap(root=>checkGroup(readGroup(root),root));
}
function main(argv) {
  const options=argv.includes('--json');
  const roots=argv.filter(arg=>arg!=='--json');
  if (roots[0]==='--pack' && roots.length>=3) return pack(roots[1],roots.slice(2));
  assert.ok(roots.length,'usage: node tools/check-ss.cjs [--json | --pack DEST] results-directory-or-sslog [...]');
  const result=report(roots);
  if (options) console.log(JSON.stringify(result,null,2));
  else {
    console.table(result.map(r=>Object.fromEntries(Object.entries(r).map(([k,v])=>
      [k,typeof v==='number'?+v.toFixed(3):v]))));
    console.log('checked='+result.length);
  }
}
if (require.main===module) main(process.argv.slice(2));
module.exports={parse,samples,timeline,check,readGroup,checkGroup,pack,report,equalRun,replay,observe};
