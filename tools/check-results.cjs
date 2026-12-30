#!/usr/bin/env node
// Offline consistency check for bench.ps1. Timing is descriptive, never a gate.
// Large identifiers and digests stay decimal strings, even in JSON reports.
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const read = file => fs.readFileSync(file, 'utf8').replace(/^\uFEFF/, '').replace(/\r/g, '');
const words = line => Object.fromEntries(Array.from(
  line.matchAll(/(?:^|\s)([\w.]+)=([^\s]+)/g), m => [m[1],m[2]]));
function assert(value, message) { if (!value) throw new Error(message); }
const equal = (a, b, msg) => assert(a !== undefined && b !== undefined &&
  String(a) === String(b), msg+' ('+a+' vs '+b+')');
function number(v) {
  assert(/^\d+$/.test(v) && Number.isSafeInteger(+v),'invalid count '+v);
  return +v;
}
function matrix(file) {
  const chunks = read(file).split('$matrix = [ordered]@{');
  equal(chunks.length,2,'bench matrix');
  let suite = '';
  const suites = new Map(), labels = new Set();
  for (const line of chunks[1].split('\n}')[0].trim().split('\n')) {
    const group = line.trim().match(/^(\w+) = @\($/);
    if (group) {
      suite = group[1];
      assert(!suites.has(suite),'duplicate suite '+suite);
      suites.set(suite,[]); continue;
    }
    if (line.trim() === ')') { suite=''; continue; }
    const row = line.trim().match(/^'([\w-]+) (\w+)((?: \d+)*)',?$/);
    assert(row && suite,'unsupported matrix row '+line);
    const [,name,tool,args] = row;
    assert(!labels.has(name),'duplicate label '+name);
    labels.add(name);
    suites.get(suite).push({name,tool,suite,command:'meridian_'+tool+args,
      args:args.trim() ? args.trim().split(' ').map(number) : []});
  }
  assert(!suite && labels.size,'incomplete matrix');
  return suites;
}
function linkedTrace(contents) {
  const result={};
  for (const name of ['moving','waiting','fast','bypass','arrived']) {
    const prefix='trace_'+name+' ';
    const rows=contents.split('\n').filter(s=>s.startsWith(prefix));
    equal(rows.length,1,'trace '+name);
    result[name]=rows[0].slice(prefix.length).trim().split(',').map(number);
  }
  return result;
}
function verify(job, contents, records) {
  const {name,tool,args} = job;
  assert(contents.length && !/\b(?:FAIL|FAILED|ERROR|EXCEPTION)\b/i.test(contents),
    'empty log or error');
  const lines = contents.trim().split('\n').map(line=>({line,...words(line)}));
  const all = (pattern) => lines.filter(row=>pattern.test(row.line));
  const one = (pattern) => {
    const rows=all(pattern);
    equal(rows.length,1,pattern.toString());
    return rows[0];
  };
  const sample = label=>one(new RegExp('^'+label+' n='));
  const last = key=>lines.findLast(row=>Object.hasOwn(row,key))?.[key];
  const was = (key,value) => equal(last(key), value, key);
  const stats = [];
  for (const row of lines.filter(r=>r.p99_ms!==undefined)) {
    const label=row.line.split(' ')[0], n=number(row.n);
    const values=[row.p50_ms,row.p95_ms,row.p99_ms,row.max_ms].map(Number);
    assert(values.every((v,i)=>Number.isFinite(v) && v>=(i?values[i-1]:0)) &&
      Number(row.mean_ms)>=0 && Number(row.mean_ms)<=values[3] &&
      number(row.worst_index)<n,'invalid sample '+label);
    stats.push({label,n,mean:+row.mean_ms,p50:values[0],p95:values[1],p99:values[2],
      max:values[3],worstIndex:+row.worst_index});
  }
  if (!['zoom','predict','gpu','traffic'].includes(tool))
    equal(one(/\bresult=/).result,'PASS','result');
  const marks = {};
  let timeline;
  const keep = (label,value) => {
    assert(value!==undefined && /^\d+$/.test(value),'missing mark '+label);
    marks[label]=value;
  };
  const population = (row,days,anchor) => {
    equal(row.regions,30000,'places');
    equal(row.anchored_commuters,anchor,'reserved');
    equal(number(row.trips)*16,row.passenger_moves,'groups');
    equal(number(row.passenger_moves)*3,row.units_delivered,'units');
    equal(row.integrated_person_ticks,30000000*6000*days,'person ticks');
    keep('geography',row.geography);
  };
  const workshops = (row,days,cities) => {
    const jobs=cities*10000;
    equal(row.workshops,7500000,'jobs');
    equal(row.arrivals,jobs*4*days,'arrivals');
    equal(row.team_jobs,jobs*days,'groups');
    equal(row.independent_jobs,(7500000-jobs)*days,'other jobs');
    assert(number(row.late_jobs)<=number(row.team_jobs),'late jobs');
    keep('work',row.work_digest);
  };
  const towns = (row,days,count) => {
    equal(row.agents,count,'village agents');
    assert(number(row.arrived)<=number(row.sent) && +row.sent<=count*2*days,
      'village balance');
    assert(number(row.changed)<=number(row.arrived) &&
      number(row.wait_ticks)<=number(row.travel_ticks),'village totals');
    keep('arrivals',row.arrival_digest);
  };
  if (tool==='combined') {
    const [rows,cities,lanes,days,reload,,,work=0,prepared=0,local=0,basins=0,capital=0]=args;
    const header=one(/^combined /);
    for (const [k,v] of Object.entries({rows,cities,lanes,days,reload,regions:args[5],trace:args[6],
      workshops:work,prepared,local,basins,warmup_ticks:0}))
      equal(header[k],v,k);
    equal(sample('all_ticks').n,days*6000,'ticks');
    equal(sample('close_ticks').n,days,'closures');
    if (days===360) {
      const windows=all(/^through_day=/);
      equal(windows.length,12,'monthly windows');
      timeline=[];
      let over=0,mean=0,max=0;
      for (const [i,w] of windows.entries()) {
        equal(w.through_day,(i+1)*30,'months in order');
        equal(w.window_ticks,180000,'ticks per month');
        assert(Number.isFinite(+w.window_max_ms) && +w.window_mean_ms>=0 &&
          +w.window_max_ms>=+w.window_mean_ms && number(w.window_over)<=180000 &&
          (+w.window_over ? +w.window_max_ms>=12.5 : +w.window_max_ms<=12.5),'month timings');
        const next=lines[lines.indexOf(w)+1];
        const usage={};
        if (next?.working_set_bytes!==undefined) {
          usage.working=number(next.working_set_bytes);
          usage.private=number(next.private_bytes);
          usage.peak=number(next.peak_working_set_bytes);
          assert(usage.working>0 && usage.peak>=usage.working && usage.private>0 &&
            (!i || usage.peak>=timeline[i-1].peak),'monthly working set');
        } else if (next?.peak_rss_kib!==undefined) usage.peak=number(next.peak_rss_kib)*1024;
        timeline.push({end:+w.through_day,mean:+w.window_mean_ms,max:+w.window_max_ms,
          over:+w.window_over,...usage});
        mean+=+w.window_mean_ms/12;
        over+=number(w.window_over);
        max=Math.max(max,+w.window_max_ms);
      }
      equal(over,last('over_12.5_ms'),'annual outliers');
      equal(max,+sample('all_ticks').max_ms,'annual maximum');
      assert(Math.abs(mean-Number(sample('all_ticks').mean_ms))<=1.01e-6,'annual mean');
      const slow=all(/^slow_tick=/);
      equal(slow.length,24,'slowest samples');
      equal(+slow[0].elapsed_ms,max,'max trace');
      equal(slow[0].slow_tick,sample('all_ticks').worst_index,'slowest tick');
      assert(slow.every((w,i)=>number(w.slow_tick)<days*6000 &&
        (!i || +w.elapsed_ms<=+slow[i-1].elapsed_ms)),'slow trace order');
      equal(new Set(slow.map(w=>w.slow_tick)).size,slow.length,'unique slow steps');
      for (const w of slow) {
        const month=timeline[Math.floor(+w.slow_tick/180000)];
        const city=number(w.city);
        const stages=['roster','last_city_start_delay','route','settle','barrier_tail',
          'regional','work','settlement'].map(key=>Number(w[key]));
        assert(city<cities && stages.every(x=>Number.isFinite(x) && x>=0) &&
          stages.reduce((a,b)=>a+b,0)<=+w.elapsed_ms+0.000006,'slow step breakdown');
        // The first of the global top 24 seen in a month must also be
        // its monthly maximum. No phase data are inferred for other months.
        if (month.worst) continue;
        equal(+w.elapsed_ms,month.max,'monthly maximum trace');
        month.worst={index:+w.slow_tick,city,stages};
      }
      assert(number(last('late_completions'))>=over && +last('late_completions')<=days*6000 &&
        +last('final_synthetic_backlog_ms')>=0 &&
        +last('peak_synthetic_backlog_ms')>=+last('final_synthetic_backlog_ms'),
        'annual backlog');
    }
    const audit=one(/^audit_ms=/);
    equal(audit.visits,rows*days,'visits');
    equal(audit.trips,cities*40000*days,'trips');
    keep('world',audit.digest);
    population(one(/^regions=/),days,local?12000000:cities*40000);
    if (work) workshops(one(/^workshops=/),days,cities);
    if (local) {
      const traffic=one(/^districts=/);
      towns(traffic,days,11840000);
      keep('townLayout',traffic.signature);
      keep('wait',traffic.wait_ticks);
      keep('hops',traffic.hops);
      if (basins) {
        const dist=one(/^initial_ordinary=/),area=one(/^coverage_level=/);
        equal(dist.initial_ordinary,29996,'ordinary places');
        const q=['min','p25','p50','p75','p90','max'].map(k=>number(dist['first_'+k]));
        assert(q.every((n,i)=>!i || n>=q[i-1]) && q[0]===100 && q[5]===2500,'district quantiles');
        assert(number(dist.at_floor)>0 && number(dist.at_cap)>0 &&
          +dist.at_floor + +dist.at_cap<=29996,'bounded recipient totals');
        equal(area.coverage_level,7,'coverage level');
        equal(area.cells,98304,'coverage cells');
        assert(number(area.empty_cells)>=98304-30000 && +area.empty_cells<98304 &&
          +area.empty_area_pct>0 && +area.empty_area_pct<100 &&
          +area.empty_land_sample_pct>0 && +area.empty_land_sample_pct<100,'area estimate');
        keep('settled',dist.initial_layout);
      }
      equal(sample('settlement_phase').n,days*6000,'settlement ticks');
    }
    if (reload) assert(+one(/^save_ms=/).bytes>0 && +one(/^load_ms=/).load_ms>0,'reload');
    equal(header.capital||0,capital,'expanded city');
    if (capital) {
      const row=one(/^capital_plan=/),city=one(/^crossing /);
      equal(city.records,100000,'local roster');
      equal(city.nodes,14355,'contracted junctions');
      equal(city.links,36032,'contracted links');
      equal(city.sent,40000,'last day commuters');
      equal(city.delivered,40000,'last day arrivals');
      equal(row.global_first,0,'first row');
      equal(row.global_count,40000,'shared riders');
      equal(row.homeward_trips,40000*days,'returns');
      equal(row.homeward_arrived,40000,'last day returns');
      equal(row.outward_units,100000*days,'no extra settlement');
      assert(number(row.homeward_hops)>number(row.homeward_trips) &&
        number(row.homeward_wait)>0 && number(city.on_closed_link)===40*days,'missing detailed trips');
      keep('capitalPlan',row.capital_plan);
      keep('streetMap',last('streets_digest'));
      keep('homeward',row.homeward_digest);
      keep('outward',city.digest);
    }
  }
  if (tool==='capital_case') {
    const policy=all(/^close=/),witness=all(/^case_closed=/);
    equal(policy.map(r=>r.close).join(),'0,1','open and closed');
    equal(witness.map(r=>r.case_closed).join(),'0,1','two witness cases');
    const [a,b]=policy,[x,y]=witness;
    for (const row of policy) {
      equal(row.rows,args[0],'population');
      equal(row.receipt_units,100000,'settled');
      equal(row.homeward,a.homeward,'same return');
      equal(row.plan,a.plan,'same addresses');
    }
    assert(number(a.main)>number(b.main) && number(a.north)<number(b.north) &&
      number(a.resident_wait)<number(b.resident_wait),'missing diversion');
    for (const key of ['same_rural','same_other_cities','same_regional','same_households','same_return']) was(key,1);
    equal(number(last('unchanged_teams'))+number(last('delayed'))+number(last('earlier')),10000,'team balance');
    equal(number(a.late_teams)+number(last('newly_late')),number(b.late_teams)+number(last('recovered')),'late balance');
    for (const row of witness) {
      for (const key of ['global_row','team_id','house','job','leaves','ticket','deadline','target'])
        equal(row[key],x[key],'changed witness '+key);
      equal(row.global_row,34232,'tracked resident');
      equal(row.team_id,Math.floor(+row.global_row/4),'team');
      equal(row.ticket,number(row.global_row)+1,'ticket');
      const arrivals=Array.from({length:4},(_,i)=>number(row['member_'+i]));
      equal(arrivals[+row.global_row%4],row.arrival,'tracked member arrival');
      equal(row.target,2146,'team target');
      // A member arriving at t first contributes from t+1. Do not rely
      // on the website or on every team member arriving at the same time.
      const workAt=t=>arrivals.reduce((sum,a)=>sum+Math.max(0,t-a-1),0);
      const finish=number(row.complete);
      assert(workAt(finish)>=+row.target && workAt(finish-1)<+row.target,'work completion');
      equal(Math.min(+row.target,workAt(310)),+row.case_closed?0:264,'progress at queue');
      equal(Math.min(+row.target,workAt(800)),+row.case_closed?1588:2146,'progress at deadline');
      assert(number(row.leaves)<=number(row.admitted) &&
        +row.admitted+4<=number(row.arrival) && +row.arrival<number(row.complete),'witness times');
      assert(number(row.bridge_wait)<=number(row.total_wait),'wait');
    }
    equal(x.arrival,243,'timely arrival');
    equal(x.complete,781,'on time');
    equal(y.first_wait,294,'diversion queue');
    equal(y.admitted,325,'bridge entry');
    equal(y.arrival,402,'diverted arrival');
    equal(y.complete,940,'late');
    equal(number(y.first_wait)+number(y.bridge_wait),y.admitted,'north wait');
    equal(number(y.complete)-number(x.complete),last('team_delay'),'delay');
    assert(+x.span<2 && +y.span>=2 && +y.span<4 && +x.complete<=number(x.deadline) &&
      +x.deadline<+y.complete,'counterfactual route');
    keep('capitalPlan',a.plan);
    keep('world',b.digest);
    keep('work',b.work);
  }
  if (tool==='settlements') {
    const [places,share,lanes,days,dense=0,stagger=0,compact=dense?0:1,basins=0] = args;
    const header=one(/^mode=settlements /);
    for (const [k,v] of Object.entries({places,share,lanes,days,dense,stagger,compact,basins}))
      equal(header[k],v,k);
    const count=places*10*share-(basins?160000:0);
    const row=one(/^districts=/),tail=one(/^tail_pending=/),wake=one(/^visited=/);
    towns(row,days,count);
    equal(sample('all_ticks').n,days*6000,'ticks');
    equal(tail.with_tail_delivered,count*2*days,'tail');
    equal(number(row.sent)+number(tail.tail_pending),tail.with_tail_delivered,'pending');
    equal(number(row.arrived)+number(tail.tail_on_road),row.sent,'on road');
    equal(wake.possible,days*6000*(places-(basins?4:0)),'possible');
    equal(row.districts,places-(basins?4:0),'districts');
    assert(dense ? wake.visited===wake.possible : number(wake.visited)<number(wake.possible),
      'wakes');
    keep('residents',last('digest'));
    keep('tail',tail.with_tail_digest);
    keep('visits',wake.visited);
    keep('changed',row.changed);
    keep('travel',row.travel_ticks);
    keep('wait',row.wait_ticks);
    keep('hops',row.hops);
  }
  if (tool==='settlements' || tool==='combined') {
    assert(number(last('over_12.5_ms'))<=number(last('late_completions')) &&
      +last('late_completions')<=+sample('all_ticks').n,'late ticks');
  }
  if (tool==='ranges') {
    const [people,width,spread,proof,lanes=0]=args;
    const setup=one(/^passengers=/);
    for (const [key,value] of Object.entries({passengers:people,width,spread,proof,lanes,ports:64,
        closures:48,ticks:6000,outcomes_bytes:people*8,requests:64*Math.ceil(people/64/width)}))
      equal(setup[key],value,'manifest '+key);
    const peak=one(/^peak_active=/),finish=one(/^dispatched=/),saved=one(/^saved_at=/);
    const verify=one(/^proof_lanes=/);
    assert([1,2].includes(proof),'missing independent passenger audit');
    equal(verify.proof_lanes,proof===2?4:1,'reference lanes');
    if(proof===2)equal(verify.independent_ports,64,'independent ports');
    for(const n of [verify.compared,finish.dispatched,finish.arrived]) equal(n,people,'receipts');
    equal(saved.roundtrip,1,'restore');
    equal(saved.saved_at,200,'checkpoint time');
    equal(verify.byte_equal,saved.bytes,'individual checkpoint');
    assert(number(saved.bytes)>0 && number(saved.trips)>0 && +saved.trips<=people &&
      number(saved.runs)>0 && +saved.runs<=+saved.trips,'invalid encoded manifest');
    const travel=number(finish.travel),wait=number(finish.waited),hops=number(finish.hops);
    equal(finish.time_integral,travel,'passenger time');
    equal(finish.wait_integral,wait,'passenger waiting');
    assert(hops>=3*people && hops<=5*people && (hops-people)%2===0 &&
      wait>0 && wait+hops<=travel && number(finish.last)<6000,'journey duration');
    assert(number(peak.peak_runs)>0 && +peak.peak_runs<=number(peak.peak_active) &&
      +peak.peak_active<=people && number(peak.peak_queued)>0 &&
      +peak.peak_queued<=+peak.peak_active,'invalid peak');
    if(spread===1) equal(peak.peak_active,people,'simultaneous departures');
    equal(peak.trip_decisions,hops+number(peak.replanned),'invalidated decisions');
    const trees=one(/^trees_per_port=/);
    equal(trees.trees_per_port,6,'destinations and loads');
    equal(trees.evictions,0,'route evictions');
    assert(number(trees.builds)>0 && +trees.builds<=64*6*2,'unexpected route rebuilds');
    equal(number(trees.hits)+number(trees.builds),peak.decisions,'route queries');
    assert(number(peak.decisions)>0 && +peak.decisions<=+peak.trip_decisions &&
        number(peak.admissions)>0 && +peak.admissions<=hops,'range accounting');
    if(width===1) {
      equal(peak.splits,0,'singletons');
      equal(peak.peak_runs,peak.peak_active,'no shared id state');
    } else assert(number(peak.splits)>0 && +peak.decisions<+peak.trip_decisions,'no split');
    for(const key of proof===1?['range','individual']:['range']) {
      const times=one(new RegExp('^'+key+' compute_ms='));
      const steps=sample(key+'_all');
      equal(steps.n,6000,'duration');
      equal(sample(key+'_busy').n,times.busy_steps,'busy steps');
      assert(number(times.busy_steps)<=6000 && number(times['over_12.5_ms'])<=6000 &&
        Math.abs(steps.mean_ms*6000-times.compute_ms)<.0031,'inconsistent measured time');
    }
    for(const v of ['take_ms','assemble_ms','encode_ms','decode_ms'])
      assert(Number.isFinite(+saved[v]) && +saved[v]>=0,'passenger save '+v);
    for(const field of ['digest','travel','waited','hops','last']) keep('manifest_'+field,finish[field]);
    for(const field of ['peak_active','peak_queued','replanned','trip_decisions'])
      keep('manifest_'+field,peak[field]);
    for(const field of ['trips','runs','bytes'])keep('manifest_'+field,saved[field]);
  }
  if (tool==='capture') {
    equal(one(/^capture rows=/).profile,args[3]||0,'profile');
    equal(all(/^tick=/).map(r=>r.tick).join(),'110,200,6000','capture times');
    const cases=all(/^combined n=/);
    equal(cases.length,3,'capture samples');
    for (const row of cases) equal(row.n,args[1],'repeats');
    const follow=all(/^resume_from=/);
    equal(follow.map(r=>r.resume_from).join(),'110,200','follow-up times');
    const held=args[4]??1;
    for (const r of follow) {
      const from=number(r.resume_from), tickets=number(r.live_tickets);
      equal(r.until,from+90,'resume time');
      equal(r.pinned,held,'pinned state');
      equal(r.verified,tickets*held,'preserved tickets');
      assert(tickets>0 && number(r.retained_pages)*64>=tickets*held &&
        +r.retained_pages<=tickets*held && +r.first_write_ms>=0 &&
        number(r.over_budget)<=90,'retained snapshot');
      equal(sample('resume_'+from).n,90,'post-capture steps');
      keep('orders'+from,r.live_tickets);
    }
    keep('world',last('digest'));
  }
  if (tool==='retained') {
    const [w,n]=args,h=w*9/16;
    const header=one(/^retention /);
    for (const [key,value] of Object.entries({w,h,repeats:n,software:0}))
      equal(header[key],value,key);
    const proof=one(/^compared=/);
    for (const [key,value] of Object.entries({compared:34,pixels:32*w*h+2*(w-7)*(h-5),
      mismatches:0,picks:34*15,reused:15,detail_bytes:4*w*h,moved:1,zoomed:1,actors:1,
      resized:1,edited:1,restored:1,theme:1,ferry:1})) equal(proof[key],value,key);
    assert(number(proof.hits)>0 && +proof.hits<=+proof.picks,'street pick coverage');
    for (const key of ['cpu_direct','cpu_retained','direct','retained'])
      equal(sample(key).n,2*n,'timed frames');
    const draws=one(/^direct_submitted=/);
    equal(draws.retained_submitted,2*n,'unfrozen markers');
    assert(number(draws.direct_submitted)>2*n &&
      number(draws.direct_upload)>number(draws.retained_upload) && +draws.retained_upload>0,
      'static geometry sent again');
  }
  if (tool==='observe') {
    const versions=all(/^mode=/);
    equal(versions.map(row=>row.mode).join(' '),'headless fixed flight restore+flight paced','modes');
    const ref=one(/^reference_bytes /);
    const [mid,end]=[number(ref.tick_110),number(ref.tick_6000)];
    versions.forEach((row,i)=>{
      equal(row.digest,versions[0].digest,'observation digest');
      if(i<4) equal(row.checked_ticks,6000,'trace');
      const sizes=Array.from(row.line.matchAll(/\bbyte_equal=(\d+)/g),m=>number(m[1]));
      equal(sizes.join(),[[],[mid,end],[mid,end],[mid,mid,end],[end]][i].join(),'bytes');
    });
    keep('world',versions[0].digest);
    was('checkpoint_byte_equal',mid);
    was('empty_snapshot_slots',0);
    was('initial_tick',0);
    assert(Number.isFinite(+last('save_join_ms')) && +last('save_join_ms')>=0,
      'save join duration');
    assert(number(last('initial_sprites'))>0 && +last('initial_extract_ms')>=0 &&
      +last('initial_frame_ms')>=+last('initial_record_ms') && +last('initial_record_ms')>=0 &&
      +last('load_to_frame_ms')>=+last('initial_frame_ms'),'initial view');
    equal(number(last('frame_slots')),number(sample('paced_frame').n)+number(last('missed_frame_slots')),
      'frame slot total');
    equal(sample('sim_plus_extract').n,6000,'paced ticks');
    equal(sample('ms_since_planned_start').n,6000,'pace latency');
    assert(number(sample('paced_frame').n)>0 && number(last('frames_with_links'))>0 &&
      number(last('census_frames'))>0 && number(last('rush_peak_active_trips'))>0,
      'no observed motion');
    was('empty_census',0);
    const local=args[8]===1;
    const profile=one(/^observe rows=/);
    equal(profile.capital||0,args[11]||0,'expanded city');
    if (args[11]) {
      was('watch_id',34232);
      was('homeward_arrived',40000);
      assert(number(last('capital_frames'))>=number(last('riders_visible')) &&
        +last('riders_visible')>=number(last('queues_visible')) && +last('queues_visible')>0,
        'no inhabited detailed city');
      keep('capitalPlan',last('capital_plan'));
    }
    equal(profile.basins,args[9]||0,'distribution');
    equal(profile.local,args[8]||0,'villages');
    const width=args[10]||1920;
    equal(profile.viewport,width+'x'+Math.floor(9*width/16),'observation viewport');
    if (args.length>=14) {
      const flag=args[13],row=one(/^retained=/);
      const initial=sample('opening_slots'),next=sample('later_slots');
      equal(row.retained,flag,'reuse configuration');
      equal(number(initial.n)+number(row.first_missed),60,'first 60 slots');
      equal(+initial.n+number(next.n),sample('paced_frame').n,'split frames');
      equal(Math.max(+initial.max_ms,+next.max_ms),+sample('paced_frame').max_ms,'split maximum');
      equal(row.detail_bytes,flag*4*width*width*9/16,'screen bytes');
      assert(number(row.first_reused)<=+initial.n && number(row.reused_frames)>=+row.first_reused &&
        +row.reused_frames<=+sample('paced_frame').n && number(row.first_upload)>0 &&
        number(row.first_issued)>0 && +row.first_missed<=+last('missed_frame_slots'),'retention');
      if (!flag) equal(row.reused_frames,0,'control reuse');
      else assert(+row.first_reused>0,'opening never reused detail');
    }
    const windows=all(/^terrain_window=/);
    equal(windows.map(w=>w.terrain_window).join(' '),'first_second after_first_second','detail periods');
    for (const q of windows) {
      equal(q.holes,0,'terrain gap');
      assert(number(q.checked)<=91*number(q.frames) &&
          number(q.hard_samples)<=number(q.soft_samples) && +q.soft_samples<=+q.checked &&
          number(q.focus_misses)<=+q.soft_samples && number(q.inherited_samples)<=+q.checked &&
          number(q.stale_samples)<=+q.checked && number(q.affected_frames)<=+q.frames &&
          Number.isFinite(+q.worst_sample_px) && +q.worst_sample_px>=+q.worst_focus_px &&
          +q.worst_focus_px>=0,'invalid ground check');
    }
    assert(+windows[1].checked>0,'no stable frames');
    equal(+windows[0].frames + +windows[1].frames,sample('paced_frame').n,'quality frames');
    equal(sample('ground_check').n,sample('paced_frame').n,'quality timings');
    const geos=all(/^regions=/);
    equal(geos.length,4,'observation regions');
    for (const row of geos) population(row,1,local?12000000:160000);
    if (args[7]===1) {
      const jobs=all(/^workshops=/);
      equal(jobs.length,5,'observed work');
      for (const r of jobs) {
        workshops(r,1,4);
        equal(r.work_digest,jobs[0].work_digest,'observed work');
      }
      assert(number(last('team_frames'))>0,'team frames');
    }
    if (local) {
      const rows=all(/^districts=/);
      equal(rows.length,5,'village modes');
      for (const r of rows) {
        towns(r,1,11840000);
        equal(r.arrival_digest,rows[0].arrival_digest,'observed trips');
      }
      assert(number(last('street_frames'))>0,'no observed village traffic');
    }
    if (args[6]===4) was('commit_tick',6000);
  }
  if (tool==='session') {
    const session=one(/^live_session /);
    for (const [tag,arg] of [['rows',0],['workshops',3],['local',4],['basins',5]])
      equal(session[tag],args[arg]||0,tag);
    for (const key of ['wrong_profile_rejected','old_frame_retained','trailing_byte_rejected',
      'active_frame_unchanged']) was(key,1);
    equal(last('save_tick'),last('restored_tick'),'restore');
    const before=number(last('before_switch'));
    assert(before>number(last('save_tick'))+8,'simulation stopped during save');
    equal(last('replay_tick'),args[6]?(before-1)%6000+1:1,'same replay phase');
    assert(number(last('resumed_tick'))>number(last('restored_tick')),'no progress');
    if (args[6]) {
      const row=one(/^capital_riders=/);
      equal(row.capital_riders,40000,'reserved city commuters');
      equal(row.street_loaded,1,'missing city state');
      equal(row.leg,Number(number(session.save_tick)>3000),'wrong returned leg');
      equal(session.closed,args[1],'policy');
      assert(+session.save_tick>=(args[7]||110) && number(row.active_streets)>0,'missing active trips');
      equal(number(row.street_arrivals)+number(row.active_streets),row.street_sent,'trip count');
      equal(row.active_streets,one(/^restored_tick=/).active,'returning active');
    }
  }
  if (tool==='storage') {
    const rows=all(/^tick=/);
    equal(rows.length,8,'file comparisons');
    for (const tick of ['110','6000']) {
      const items=rows.filter(r=>r.tick===tick);
      equal(items.map(r=>r.round+r.compact).sort().join(),'00,01,10,11','modes');
      for (const r of items) {
        equal(r.checksum,items[0].checksum,'payload');
        equal(r.byte_equal,items[0].byte_equal,'canonical bytes');
        if(r.compact==='0') equal(r.bytes,r.byte_equal,'raw bytes');
      }
    }
  }
  if (['storage','background','journal'].includes(tool)) keep('world',last('digest'));
  if (tool==='regions') population(one(/^regions=/),1,0);
  if (tool==='layers') {
    const [n,steps,batch]=args;
    was('surface_cells',n);was('depth',21);was('steps',steps);was('batch',batch);
    was('original_intact',1);was('initial_runs',n);was('restored_runs',n);
    was('edits',steps*batch);was('marked_leaves',n*16384);
    assert(number(last('shared_pages'))>0 && +last('shared_pages')<number(last('source_pages')),
      'invalid page reuse');
    for (const label of ['layer_edit_and_diff','layer_raster_64','layer_queries_1024'])
      equal(sample(label).n,steps,'layer iterations');
  }
  if (tool==='blocks') {
    const [side,frames,swaps]=args;
    was('mode','blocks');was('side',side);was('plots',side*side);was('frames',frames);was('swaps',swaps);
    was('patch_records',2*swaps*frames);was('changes',2*swaps*frames);
    was('original_intact',1);was('restored_equal',1);
    assert(number(last('pages'))>number(last('min_shared')) && +last('min_shared')>0 &&
      number(last('visible'))>0 && number(last('returned'))>=+last('visible') &&
      number(last('max_returned'))<side*side && number(last('index_bytes'))>0,'site projection bounds');
    assert(+last('max_error_px')>=0 && +last('max_error_px')<1e-5,'grid projection error');
    for (const id of ['commit_and_snapshot','exact_difference','viewport_query','query_and_project','clipped_totals'])
      equal(sample(id).n,frames,'block frames');
    assert(number(sample('linear_reference').n)>1,'reference frames');
  }
  if (tool==='metropolis') {
    const [w,count,mode]=args;
    const head=one(/^metropolis /);
    for (const [k,v] of Object.entries({w,h:9*w/16,frames:count,mode})) equal(head[k],v,k);
    if (mode!==1) {
      was('redraws',26);was('equal_images',27);was('zoom_picks',14);
      for (const key of ['old_view_intact','ferry','night','hidden_far_side']) was(key,1);
      assert(number(last('redrawn_pixels'))>0 && number(last('changed_pixels'))>0,'empty city repaint');
      equal(sample('update_and_gpu_wait').n,26,'redraws');
    }
    if (mode!==2) {
      equal(sample('city_cpu').n,count,'CPU frames');
      equal(sample('city_frame').n,count,'GPU frames');
      equal(['city_close','city_blend','city_far'].reduce((n,k)=>n+number(sample(k).n),0),count,'city scale bins');
      was('camera_rebakes',0);was('tick',140);
      for(const key of ['over_60hz','pending_frames','coarse_frames']) assert(number(last(key))<=count,key);
      assert(number(last('checked'))>0 && number(last('submitted'))>0 &&
        number(last('peak_candidates'))<=number(last('plots')),'city visibility');
    }
    was('towers',53);was('landmarks',4);was('gates',25);was('wells',302);was('occupied',202808);
    assert(number(last('image_bytes'))>0 && number(last('view_bytes'))>0,'missing city data');
  }
  if (['street_audit','street_live','street_shift','metropolis'].includes(tool)) {
    keep('cityLayout',last('layout'));
    if (tool==='metropolis' || tool==='street_shift') {
      was('plots',81141);was('homes',7245);
    }
    if (tool!=='metropolis') {
      keep('streetMap',last('streets_digest'));
      keep('roster',last('roster'));
      keep('commuters',last('digest'));
    }
  }
  if (tool==='linked') {
    const [cities,each,width,lanes,closure]=args;
    const trunk=+(closure===1 || closure===2),local=+(closure===1 || closure===3);
    const rows=cities*each, targets=cities*4, nodes=14355*cities+2;
    const n=k=>number(last(k));
    for (const [k,v] of Object.entries({cities,each,width,lanes,closure,rows,targets,nodes,ticks:6000,
      groups:cities*Math.ceil(each/width),links:cities*36036+4,seats:Math.floor(rows/700),warmup:0,
      methods:3,checkpoint:512,sent:rows,arrived:rows,evictions:0,builds:2*targets,
      separate_builds:targets,full_builds:targets,tree_bytes:targets*nodes*12,
      trunk_edit:trunk,local_edit:local,region_rebuilds:4*local,separate_rebuilds:4*local})) was(k,v);
    const payload=n('payload_bytes');
    assert(payload>0 && payload<=128*1024*1024,'linked cache bound');
    for (const label of ['regional','separate','full']) {
      const warm=one(new RegExp('^'+label+' warm_ms='));
      if (label!=='full') {
        for (const [k,v] of Object.entries({regions:cities+2,gates:2*cities+2,crossings:4*cities+4,
            profiles:2,destinations:targets/2,payload_bytes:payload})) equal(warm[k],v,label+' '+k);
      }
      const out=one(new RegExp('^'+label+' over_12_5='));
      equal(sample(label+'_step').n,6000,'linked duration');
      const active=sample(label+'_active');
      equal(active.n,sample('regional_active').n,'linked live steps');
      assert(number(active.n)<=6000 && number(active.n)>=n('last') && +warm.warm_ms>0 &&
        number(out.over_12_5)<=number(out.late) && +out.late<=6000 && +out.peak_debt_ms>=0 &&
        ['close_ms','reopen_ms','local_close_ms','local_open_ms'].every(k=>+out[k]>=0 &&
        +out[k]<=+sample(label+'_step').max_ms),'linked timing accounting');
    }
    equal(n('saved')>0 && n('runs')<=n('saved') && n('saved')<=rows,true,'linked save');
    equal(n('bytes'),n('byte_equal'),'linked checkpoint bytes');
    assert(n('runs')>0 && n('bytes')>0 && n('mixed_departures') && n('peak_trunk') &&
      n('peak_trunk')<=n('peak_queued') && n('peak_queued')<=n('peak_active') &&
      n('peak_active')<=rows && n('proof_runs')>0 && n('proof_runs')<=n('hops'),'linked traffic');
    equal(n('main_east')+n('bypass_east'),rows/2,'east crossings');
    equal(n('main_west')+n('bypass_west'),rows/2,'west crossings');
    equal(+(n('full_repairs')>0),+!!closure,'linked full edits');
    for (const k of ['bypass_east','bypass_west','replanned'])
      equal(+(n(k)>0),trunk,'linked disruption '+k);
    equal(n('queries'),n('hits')+n('builds'),'linked region cache');
    equal(n('separate_hits'),n('full_hits'),'individual cache use');
    assert(n('main_east') && n('main_west') && n('full_hits')>=n('hops')+n('replanned') &&
      n('gates_searched')>=2*targets && n('target_rebuilds')>=2*targets &&
      n('separate_searches')>=targets && n('queries')<=n('full_hits')+2*targets,'linked routing');
    equal(n('wait_integral'),n('waited'),'linked waiting');
    equal(n('moving_integral')+n('waited'),n('travel'),'linked travel');
    equal(n('matched_entries'),n('hops'),'linked entries');
    const trace=linkedTrace(contents);
    for (const series of Object.values(trace)) equal(series.length,n('last')+1,'linked series length');
    let moving=0,waiting=0,peak=0,line=0,busy=0;
    for (let t=0;t<trace.arrived.length;++t) {
      const issued=cities*Math.min(each,width*Math.floor(Math.ceil(each/width)*Math.min(540,t+1)/540));
      const actual=trace.moving[t]+trace.waiting[t];
      equal(actual+trace.arrived[t],issued,'linked passenger balance at '+t);
      assert((!t || trace.arrived[t]>=trace.arrived[t-1]) &&
        trace.fast[t]+trace.bypass[t]<=trace.waiting[t],'linked queue trace at '+t);
      if (trunk && t>=380 && t<710) equal(trace.fast[t],0,'closed fast route');
      if (!trunk || t<380) equal(trace.bypass[t],0,'inactive bypass');
      if (t===511) equal(actual,n('saved'),'saved population');
      moving+=trace.moving[t];waiting+=trace.waiting[t];peak=Math.max(peak,actual);
      line=Math.max(line,trace.waiting[t]);busy=Math.max(busy,trace.fast[t]+trace.bypass[t]);
    }
    equal(trace.arrived.at(-1),rows,'last arrival');
    equal(moving,n('moving_integral'),'linked moving sum');
    equal(waiting,n('wait_integral'),'linked wait sum');
    equal(peak,n('peak_active'),'linked active peak');
    equal(line,n('peak_queued'),'linked queue peak');
    equal(busy,n('peak_trunk'),'linked trunk peak');
    for (const k of ['digest','travel','waited','hops','last','peak_active','peak_queued','peak_trunk',
      'replanned','bytes','main_east','main_west','bypass_east','bypass_west','mixed_departures'])
      keep('linked_'+k,last(k));
  }
  if (tool==='networks') {
    const [n,each,lanes,spread,proof]=args;
    const ticks=6000+Math.floor((n-1)*spread/n);
    for (const [k,v] of Object.entries({networks:n,each,lanes,spread,proof,ticks,rows:each*n,
        shared_layouts:1,width_profiles:2,independent_rosters:n,local_nodes:14355,local_links:36032,
        at_work:each*n,at_home:each*n,table_open_rows:7311,table_closed_rows:810})) was(k,v);
    const cities=all(/^network=/);
    equal(cities.length,n,'district count');
    equal(new Set(cities.map(r=>r.roster)).size,n,'duplicate roster');
    let closures=0,wait=0,time=0,hops=0,queries=0;
    for (const [i,r] of cities.entries()) {
      equal(r.network,i,'district id');
      equal(r.begin,Math.floor(i*spread/n),'scheduled start');
      equal(r.closed,+(i%5!==4),'policy');
      equal(r.finished,6000,'complete local timeline');
      equal(r.arrival_count,each*2,'two trips per person');
      assert(number(r.last_return)<6000 && +r.last_return>=3000,'unreturned commuter');
      closures+=number(r.closed);wait+=number(r.waits);time+=number(r.travel);
      hops+=number(r.hops);queries+=number(r.table_hits);
      assert(+r.hops>0 && +r.travel>=+r.waits + +r.hops && +r.table_hits>=+r.hops,'cost or lookup');
    }
    for (const [k,v] of Object.entries({closures,queue_integral:wait,time_integral:time,
        hops_total:hops,table_queries:queries})) was(k,v);
    equal(sample('all_networks').n,ticks,'district horizon');
    assert(number(sample('active_networks').n)<=ticks && number(last('peak_active'))<=each*n &&
      number(last('peak_queued'))<=+last('peak_active') && number(last('table_bytes'))>0,'district capacity');
    if (proof) {
      was('independent_ticks',n*6000);was('outcomes',n*each*2);
      assert(number(last('byte_equal'))>0,'missing district archives');
    }
    keep('roster',cities[0].roster);keep('commuters',cities[0].state);
    keep('cityLayout',last('layout'));keep('streetMap',last('streets_digest'));
    for (const key of ['digest','assignments','time_integral','queue_integral','table_queries',
        'hops_total','peak_active','peak_queued']) keep('district_'+key,last(key));
  }
  if (tool==='street_shift') {
    const [riders,closed,reload,solver,narrow]=args;
    was('grid','768x768');was('riders',riders);was('solver',solver);was('disrupted',closed);
    was('checkpoint',reload);was('loads',+!!reload);was('main_quota',narrow?10:26);was('north_quota',narrow?9:28);
    was('isolated_homes',0);was('isolated_sites',0);was('workplaces',819);was('wells',302);
    was('original_links',123046);was('links',36032);was('nodes',14355);
    was('street_cells',51714);was('connected',50569);was('footpaths',7293);
    was('all_home',1);was('at_work',riders);was('evictions',0);
    assert((number(last('shared_queries'))>0 || solver===3) && +last('shared_queries')<=number(last('queries')) &&
      number(last('hub_bytes'))<=64*1024*1024 && +last('hub_bytes')>0 && number(last('hub_records'))>0,
      'missing route labels');
    if (solver>=2) {
      was('table_open_rows',solver===3?7311:810);was('table_closed_rows',810);
      assert(number(last('table_queries'))>0 && number(last('table_bytes'))>0,'unused direction table');
      if (solver===3) was('queries',0);
    } else was('table_queries',0);
    keep('turns',String(number(last('queries'))+number(last('table_queries'))));
    if (reload) {
      was('canonical',1);
      assert(number(last('checkpoint_bytes'))>0 && number(last('active_on_disk'))>0,'empty checkpoint');
    } else equal(all(/^checkpoint_bytes=/).length,0,'unexpected reload');
    was('closed',closed);was('policy_tick',700);
    equal(number(last('sent_at_sample')),number(last('arrived_at_sample'))+
      number(last('moving_at_sample'))+number(last('queued_at_sample')),'sample balance');
    assert(number(last('north_line'))+number(last('main_line'))<=+last('queued_at_sample') &&
      number(last('peak_queue'))>=+last('queued_at_sample') && number(last('peak_travelers'))<=riders,
      'queue snapshot');
    if (closed) {was('main_line',0);equal(sample('street_bridge_change').n,2,'changes');}
    else equal(all(/^street_bridge_change /).length,0,'unexpected closure');
    const legs=all(/^leg=/);
    equal(legs.length,2,'journey legs');
    for (const [i,leg] of legs.entries()) {
      equal(leg.leg,i,'phase');equal(leg.sent,riders,'departure total');equal(leg.arrived,riders,'arrivals');
      assert(number(leg.latest)>=3000*i && +leg.latest<3000*(i+1) &&
        number(leg.elapsed)>=number(leg.wait)+number(leg.hops) &&
        number(leg.main)>0 && number(leg.north)>0,'inconsistent trip');
    }
    equal(legs[0].latest,last('last_arrival'),'outbound tail');
    equal(last('queued_tick_sum'),+legs[0].wait + +legs[1].wait,'queue integral');
    equal(sample('street_all').n,6000,'street ticks');
    equal(number(sample('street_outbound_active').n)+number(sample('street_inbound_active').n),
      last('active_ticks'),'active ticks');
    keep('personTime',String(+legs[0].elapsed + +legs[1].elapsed));
    keep('personWait',last('queued_tick_sum'));
    keep('returnTime',legs[1].elapsed);
    keep('returnWait',legs[1].wait);
    keep('north',last('north_line'));
    keep('streetPeak',last('peak_travelers'));
  }
  if (tool==='street_audit') {
    was('riders',args[0]);was('departures',2*args[0]);was('arrivals',2*args[0]);was('ticks',6000);
    was('order','ABBA');was('same_positions',1);was('same_waits',1);was('gap_free',1);
    equal(number(sample('reference_active').n),sample('lookup_active').n,'observation samples');
    equal(number(last('strides')),number(last('queued'))+number(last('moving')),'trajectory lengths');
    equal(last('strides'),last('elapsed'),'occupied person ticks');
    equal(last('queued'),last('waited'),'individual wait');
    assert(number(last('pose_bytes'))>0 && number(last('shared_door_trips'))===20,'pose table');
    keep('personTime',last('elapsed'));keep('personWait',last('waited'));keep('streetPeak',last('peak'));
  }
  if (tool==='street_live') {
    const [w,ticks]=args;
    const head=one(/^street_live /);
    for(const [k,v] of Object.entries({w,h:w*9/16,ticks,people:100000,target_ticks_hz:80,target_frames_hz:60}))
      equal(head[k],v,k);
    was('replay_ticks',ticks);was('equal_archive',1);was('last_published_tick',ticks);
    was('skipped_publications',0);
    for(const k of ['headless','logic','publish','logic_and_publish','since_due']) equal(sample(k).n,ticks,k);
    equal(number(sample('publish_early').n)+number(sample('publish_late').n),ticks,'publication intervals');
    const count=number(sample('street_frame').n);
    assert(number(last('table_queries'))>0 && number(last('table_bytes'))>0,'missing street index');
    if (args[2]) {
      was('trace_frames',count);
      equal(['gpu_valid','gpu_unavailable','disjoint','outstanding'].reduce((a,k)=>a+number(last(k)),0),
        count,'timestamp accounting');
      for (const kind of ['close','blend','far']) {
        const expected=sample('street_'+kind).n;
        for (const part of ['surface','people','blocks','symbols','board'])
          equal(sample(kind+'_cpu_'+part).n,expected,'trace interval');
      }
    }
    for (const k of ['view_cpu','gpu_wait','ground_check']) equal(sample(k).n,count,k);
    equal(['street_close','street_blend','street_far'].reduce((n,k)=>n+number(sample(k).n),0),count,'city layer frames');
    const windows=all(/^terrain_window=/);
    equal(windows.map(w=>w.terrain_window).join(','),'first_second,after_first_second','view intervals');
    equal(windows.reduce((n,w)=>n+number(w.frames),0),count,'ground frames');
    for(const win of windows) {
      equal(win.holes,0,'uncovered ground');
      equal(number(win.checked),91*number(win.frames),'street ground samples');
      assert(number(win.hard_samples)<=number(win.soft_samples) && +win.soft_samples<=+win.checked &&
        number(win.stale_samples)<=+win.checked && number(win.inherited_samples)<=+win.checked,'quality totals');
    }
    for(const k of ['followed_frames','diversion_frames']) assert(number(last(k))>0 && +last(k)<=count,k);
    assert(number(last('peak_icons'))>0 && +last('peak_icons')<=number(last('peak_people')) &&
      +last('peak_people')<=number(last('peak_active')) && +last('peak_active')<=100000 &&
      number(last('over_60hz'))<=count && number(last('over_sim_budget'))<=number(last('late_sim_completions')) &&
      +last('late_sim_completions')<=ticks,'street budget totals');
    keep('streetPeak',last('peak_active'));
  }
  if (tool==='lookup') {
    const [width,rounds,software]=args;
    const height=Math.floor(width*9/16);
    const header=one(/^lookup_width=/);
    const names=['street','seam','corner','district','continent','orbit','sparse','hole'];
    for (const [key,value] of Object.entries({lookup_width:width,height,software,rounds,
        poses:names.length,comparison_frames:2,wait_each:1})) equal(header[key],value,'lookup '+key);
    const poses=all(/^pose=/);
    equal(poses.length,names.length,'lookup poses');
    let direct=0,holes=0;
    for (const [i,row] of poses.entries()) {
      equal(row.pose,names[i],'lookup camera');
      const pages=number(row.pages),levels=number(row.root_steps),steps=number(row.local_steps);
      assert(pages>0 && pages<=8192 && levels<=22 && steps<=levels,'tree depth');
      assert(number(row.root_nodes)>=pages && number(row.local_nodes)>=pages &&
        number(row.direct)<=pages,'tree storage');
      if (i<6) assert(steps<=1 && steps<levels,'unexpected descent');
      if (row.pose==='street') {
        equal(levels,22,'street level');
        equal(steps,0,'street descent');
        equal(row.direct,pages,'street entries');
      }
      if (row.pose==='sparse') assert(steps>=16,'unbounded sparse expansion');
      equal(row.mismatches,0,'image mismatch');
      if (row.pose==='hole') assert(number(row.holes)>0 && +row.holes<width*height,'missing hole control');
      else equal(row.holes,0,'hole');
      direct+=+row.direct;
      holes+=+row.holes;
      for (const style of ['root','window']) equal(sample(row.pose+'_'+style).n,rounds,'timed frames');
    }
    const summary=one(/^pixels_checked=/);
    equal(summary.pixels_checked,width*height*names.length,'readback area');
    equal(summary.mismatches,0,'image comparison');
    equal(summary.deliberate_holes,holes,'deliberate holes');
    equal(summary.direct_pages,direct,'total direct pages');
  }
  if (tool==='levels') {
    const head=one(/^levels /);
    equal(head.sprites,args[0],'sprites');
    equal(head.frames_per_pass,args[1],'passes');
    equal(head.sequence,'ABBA','draw order');
    was('native_and_double',320);
    was('equal_pixels',1);
    const cuts=all(/^bracket=/);
    equal(cuts.length,3,'transitions');
    for (const [i,cut] of cuts.entries()) {
      equal(cut.bracket,i,'bracket');
      equal(cut.epsilon_denominator,16384,'bracket size');
      equal(cut.pairs,cuts[0].pairs,'sample pairs');
      assert(number(cut.pairs)>0,'empty pair set');
      for (const mode of ['single','blend']) {
        const changed=number(cut[mode+'_changed']),strong=number(cut[mode+'_strong']);
        const sum=number(cut[mode+'_rgb_delta']);
        assert(strong<=changed && sum>=changed+95*strong &&
          sum<=95*changed+670*strong,'pixel difference totals');
      }
      assert(+cut.blend_rgb_delta < +cuts[0].single_rgb_delta &&
        +cut.blend_strong < +cuts[0].single_strong,'discontinuity');
    }
    const modes=all(/^filter=/);
    equal(modes.length,2,'draw modes');
    for (const [i,row] of modes.entries()) {
      equal(row.filter,i,'draw filter');
      equal(row.draws,2*args[1],'draw calls');
      equal(row.instances,args[0]*2*args[1],'instances');
      equal(sample(i?'blend_draw':'single_draw').n,2*args[1],'frames');
      assert((number(row.blended)>0)===(i===1) &&
        +row.blended<=+row.instances,'blend activation');
    }
  }
  if (tool==='gpu') {
    const item=one(/^offscreen /);
    equal(item.frames,args[0],'frames');
    equal(item.extra_sprites,args[1],'extras');
    equal(item.w,args[2],'width');
    equal(item.style,args[3],'style');
    equal(sample('record_and_gpu_wait').n,args[0],'frames');
    assert(number(last('peak_sprites'))>=args[1] && number(last('page_uploads'))>0,'geometry');
    assert(number(last('over_16.7_ms'))<=args[0],'frames over budget');
  }
  if (tool==='zoom') {
    equal(sample('camera_and_planner_cpu').n,args[0],'frames');
    assert(+last('max_cursor_drift_px')<0.001 && number(last('evicted'))>0,'camera');
  }
  if (tool==='predict') {
    const scenario=one(/^synthetic /);
    const [latency,issue,upload,reverse=0,count=0,first=24,end=first,blend=14,profile=1,variant=0]=args;
    const expected=profile<2?128:384;
    for (const [field,v] of Object.entries({profile,variant,issue,latency_frames:latency,
        upload_limit:upload,reversals:reverse,pending_limit:expected,progressive:+(profile>0),
        max_level:profile<2?20:22,slots:profile<2?2048:4096,view:profile===3?'3840x2160':'1920x1080'}))
      equal(scenario[field],v,'view '+field);
    equal(+scenario.blend_px,blend/100,'blend');
    const tests=all(/^lookahead_frames=/),timings=all(/^planning_and_mock_queue /);
    equal(tests.length,count ? 1+Math.floor((end-first)/6):10,'planner cases');
    equal(tests.length,timings.length,'planner runs');
    for (const [i,r] of tests.entries()) {
      equal(r.holes,0,'holes');
      equal(r.lookahead_frames,count ? first+i*6:[0,6,12,24,36,51,24,24,24,24][i],'lookahead');
      equal(r.samples,count || [0,1,1,1,1,1,2,3,4,6][i],'path length');
      equal(number(r.frames),number(timings[i].n),'frame count');
      assert(number(r.checked)>0 && number(r.hard_samples)<=number(r.soft_samples) &&
        +r.soft_samples+number(r.capped_samples)<=+r.checked && +r.checked<=91*+r.frames &&
        number(r.inherited_samples)<=+r.checked && number(r.settle_frames)<1024 &&
        number(r.focus_misses)<=+r.soft_samples && number(r.peak_pending)<=expected,'samples');
      if (!profile) equal(r.inherited_samples,0,'legacy quadrants');
      if (['straight','turn','ultra'].includes(name)) equal(r.soft_samples,0,'detail target');
      if (['guard-after','edge','edge-ultra','ultra'].includes(name)) {
        equal(r.focus_misses,0,'focus');
        equal(r.hard_samples,0,'severe degradation');
        assert(+r.worst_sample_px<=3. && number(r.limited)===0,'peak quality');
      }
    }
    if (/^(guard|edge)-(before|after)$/.test(name)) {
      keep('sampleCount',tests[0].checked);
      keep('sampleFrames',tests[0].frames);
      keep('softMiss',tests[0].soft_samples);
      keep('hardMiss',tests[0].hard_samples);
    }
  }
  if (tool==='traffic' || tool==='diversity') {
    was('sent',40000); was('delivered',40000);
    keep('route',last('digest'));
    if (tool==='traffic') {
      equal(last('closure'),args[0],'closure');
      equal(sample('one_rush_to_drain').n,args[3]??1,'runs');
      equal(sample('rush_ticks').n,200*(args[3]??1),'rush');
    }
  }
  if (tool==='reasons') {
    was('identical_explanations',10000);
    was('selected_admissions',40000);
    equal(one(/^policy=open /).finished,768,'open');
    equal(one(/^policy=closed /).finished,802,'closed');
  }
  if (tool==='ferry') {
    equal(all(/^mode=/).length,16,'ferry cases');
    for(const closed of [0,1]) {
      let prev;
      for(const mode of [0,1,2,3]) {
        const cases=all(new RegExp('^mode='+mode+' closed='+closed+' '));
        equal(cases.map(r=>r.restore).join(),'0,1','ferry restoration');
        equal(cases[0].digest,cases[1].digest,'ferry digest');
        if (mode===3) equal(prev,cases[0].digest,'timetable solvers');
        if (mode) equal(cases[1].predicted,cases[1].entered,'next boarding');
        prev=cases[0].digest;
      }
    }
  }
  if (tool==='tides') {
    for (const flag of [0,1]) {
      const rows=all(new RegExp('^changing_tide repeated='+flag+' '));
      equal(rows.length,2,'tide runs');
      equal(rows[0].digest,rows[1].digest,'tide replay');
      for (const r of rows) equal(r.delivered,args[0],'tide deliveries');
    }
  }
  if (tool==='world_routes') was('arrived',args[0]);
  if (tool==='allocation' || (tool==='observe' && args[6]===4)) {
    const row=one(/^seats=/);
    equal(number(row.assigned)+number(row.unmatched),30000000,'applicants');
    equal(row.seats,row.assigned,'places');
    keep('allocation',row.digest);
  }
  if (tool==='meters' || tool==='forecast') {
    const count=args[0]*args[1];
    was('events',count-(tool==='forecast'?args[3]:0));
    if (tool==='meters') {
      was('repack',args[5]??0);
      if (args[5]) was('window',args[6]);
    }
    if (tool==='forecast') {
      was('verified_rows',args[0]);
      equal(one(/^cycle=2 /).rerun_rows,args[0]*args[3]/args[4],'recalculated rows');
    }
    keep('meters',last('digest'));
  }
  if (tool==='recording') {
    const [people,workers]=args;
    const head=one(/^recording people=/);
    for (const [k,v] of Object.entries({people,workers,side:512,duration:800,ticks:6000,initial_terminals:1024}))
      equal(head[k],v,'recording '+k);
    equal(sample('commit_batch').n,800,'recorded intervals');
    const fork=one(/^branch_tick=/);
    equal(fork.branch_tick,200,'branch');
    equal(fork.edits,1024,'expansion size');
    const branches=all(/^expanded=/);
    equal(branches.length,2,'branch count');
    for (const [variant,r] of branches.entries()) {
      equal(r.expanded,variant,'expansion order');
      equal(r.compared,people,'complete receipts');
      equal(r.resumed_tick,400,'checkpoint');
      const count=number(r.commands),words=number(r.words),active=number(r.active);
      assert(active>0 && active<=Math.floor(people/2) && number(r.queued)<=active,'bad live count');
      assert(count>=Math.ceil(people/15)+variant && count<=people+variant,'input groups');
      equal(words,people+count-variant+variant*1024,'argument words');
      equal(r.raw,100+28*count+4*words,'recorded bytes');
      assert(number(r.pages)>=Math.ceil(count/256) && number(r.pages)<=count,'page count');
      assert(number(r.suffix)>0 && +r.suffix<number(r.compact),'missing suffix');
      const fixed=196+8*512*512+512*512/8;
      equal(r.mid_equal,fixed+Math.floor(people/2)*32+active*21,'live bytes');
      equal(r.final_equal,fixed+people*32,'final bytes');
      assert(number(r.checkpoint_compact)>0 && +r.checkpoint_compact<+r.mid_equal &&
        number(r.checkpoint_crc)<=4294967295 && number(r.suffix_crc)<=4294967295 &&
        Number.isFinite(+r.rebuild_ms) && +r.rebuild_ms>=0,'recorded checkpoint');
      equal(r.walked,r.moving_area,'walking integral');
      equal(r.waited,r.queue_area,'waiting integral');
      const prefix=variant?'after':'before';
      equal(last(prefix+'_total'),number(r.waited)+number(r.walked),'trip duration');
      equal(last(prefix+'_last'),r.last,'arrival time');
      assert(number(r.last)>=799 && +r.last<6000,'arrival outside day');
      for (const key of ['commands','words','checksum','digest','waited','walked','mid_equal','last',
        'checkpoint_crc','suffix_crc'])
        keep('record_'+variant+'_'+key,r[key]);
    }
    equal(+branches[0].commands+1,branches[1].commands,'recorded exactly one construction batch');
    assert(number(fork.sorted_inputs)>1 && +fork.sorted_inputs<+branches[1].commands,'suffix size');
    assert(branches[0].digest!==branches[1].digest,'no intervention');
    was('base_equal',1);
    was('repeated_receipts',2*people);
  }
  if (tool==='visits') {
    const [side,requests,window,policy,restore,lead=0]=args;
    const edited=policy===1 || policy===2;
    const header=one(/^mode=visits /);
    for (const [k,v] of Object.entries({side,requests,window,policy,restore,lead,threads:lead?2:1,terminals:(side/32)**2}))
      equal(header[k],v,k);
    was('served',requests);
    was('remaining',0);
    was('updates',edited?2:0);
    if (lead) assert(number(last('spare_bytes'))>side*side*8,'incomplete backup');
    if (edited) {
      const rows=all(/^edit_at=/);
      equal(rows.map(row=>row.edit_at).join(','),[window/4,window*3/4].join(','),'edit times');
      for (const r of rows) {
        for (const key of ['worker_ms','owner_wait_ms','publish_ms']) {
          assert(Number.isFinite(+r[key]) && +r[key]>=0,'edit timing '+key);
          if (!lead) equal(r[key],0,key);
        }
        if (lead) assert(+r.worker_ms>0 && +r.publish_ms>0,'missing edit work');
      }
    }
    equal(all(/^edit_at=/).length,edited?2:0,'edit batches');
    if (edited) equal(sample('apply').n,2,'repair timings');
    equal(all(/^restored_at=/).length,restore,'restores');
    if (restore) was('restored_at',Math.floor(window/2));
    equal(sample('submit_and_step').n,last('ticks'),'timed steps');
    equal(sample('including_edits').n,last('ticks'),'all steps');
    equal(number(last('wait_ticks')),last('queue_integral'),'queue area');
    equal(number(last('walk_ticks')),last('moving_integral'),'moving area');
    assert(number(last('peak_served'))<=header.terminals*(policy===2?1.25:1),'service quota');
    assert(number(last('peak_queued'))>0 && number(last('peak_moving'))>0,'no traffic');
    if (policy===1) assert(number(last('peak_paused'))>0,'no affected queues');
    if (policy===3) {
      was('peak_served',1);
      assert(number(last('ticks'))>=requests,'single terminal rate');
    }
    keep('service',last('digest'));
    keep('queue',last('queue_integral'));
    keep('walk',last('moving_integral'));
  }
  const metrics={};
  const fields=['over_12.5_ms','late_completions','over_sim_budget','late_sim_completions',
    'over_16.7_ms','missed_frame_slots','peak_working_set_bytes','peak_rss_kib','physical_bytes',
    'street_frames','team_frames','final_synthetic_backlog_ms','peak_synthetic_backlog_ms',
    'initial_frame_ms','load_to_frame_ms','frame_slots','capture_ms','capture_submit_ms','finish_seen_ms','save_join_ms','skipped_publications','detached_bytes',
    'rerun_rows','elapsed_s','over_60hz','peak_queue','peak_active','peak_travelers',
    'north_line','queued_tick_sum','pose_bytes','index_bytes','image_bytes','hub_bytes',
    'peak_icons','peak_people','redrawn_pixels','last_display_tick',
    'capital_frames','riders_visible','queues_visible','homeward_arrived','team_delay',
    'first_missed','first_reused','reused_frames','first_upload','first_issued','detail_bytes'];
  for (const field of fields) if (last(field)!==undefined) {
    const value=Number(last(field));
    assert(Number.isFinite(value) && value>=0,field);
    metrics[field]=value;
  }
  records.set(name,{...job,marks,metrics,stats,...(timeline?{timeline}:{})});
}
function compare(records) {
  const groups=[
    ...['world','work','arrivals','capitalPlan','allocation'].map(k=>[k,'capital-uhd',
      'detail-off-a','detail-on-a','detail-on-b','detail-off-b']),
    ...[0,1].flatMap(i=>['commands','words','checksum','digest','waited','walked','mid_equal','last',
        'checkpoint_crc','suffix_crc']
        .map(k=>['record_'+i+'_'+k,'record-solo','record-parallel'])),
    ...['digest','travel','waited','hops','last','peak_active','peak_queued','peak_trunk',
        'replanned','bytes','main_east','main_west','bypass_east','bypass_west','mixed_departures']
        .map(k=>['linked_'+k,'linked-shut','linked-solo']),
    ...['digest','travel','waited','hops','last','peak_active','peak_queued','replanned',
        'trip_decisions','trips','runs','bytes'].flatMap(k=>[
      ['manifest_'+k,'range-sixtyfour','range-parallel'],
      ['manifest_'+k,'port-burst','port-burst-4t','port-burst-8t'],
      ['manifest_'+k,'port-sixteen','port-sixteen-4t'],
      ['manifest_'+k,'port-four','port-four-4t','port-four-8t']]),
    ['residents','wake','eager'],['wait','wake','eager'],['hops','wake','eager'],
    ['arrivals','wake','eager'],['tail','wake','eager'],
    ...['residents','visits','changed','wait','hops','arrivals','tail','travel'].flatMap(field=>[
      [field,'solar','solar-general'],[field,'district-general','district-compact',
        'district-compact-2','district-general-2']]),
    ...['arrivals','wait','hops'].map(field=>[field,'district-compact','basin-combined','capital-combined']),
    ['world','cities-16','cities-16-warm','cities-16-8t'],
    ['world','cities-4','workshops'],['work','cities-4','workshops','local-combined','basin-solo','basin-combined'],
    ['work','full','local-view','basin-view','basin-uhd'],['work','year-jobs','year-local','year-basins'],
    ['world','basin-capture','basin-view','basin-uhd'],
    ...['world','arrivals','wait','hops'].map(field=>[field,'basin-solo','basin-combined']),
    ...['settled','townLayout'].map(field=>[field,'basin-solo','basin-combined','year-basins']),
    ['world','background','base','journal','storage'],
    ['allocation','matching','full','local-view','basin-view','basin-uhd','capital-view','capital-uhd'],
    ['capitalPlan','capital-case','capital-combined','capital-solo','capital-view','capital-uhd','year-capital'],
    ['world','capital-capture','capital-view','capital-uhd'],
    ...['world','orders110','orders200'].map(k=>[k,'capital-release','capital-capture',
      'capital-capture-2','capital-release-2']),
    ...['world','work'].map(k=>[k,'capital-case','capital-view','capital-uhd']),
    ...['world','work','arrivals','wait','hops','homeward','outward'].map(k=>[k,'capital-solo','capital-combined']),
    ...['arrivals','wait','hops'].map(k=>[k,'basin-combined','capital-combined']),
    ...['arrivals','wait','hops'].map(k=>[k,'year-basins','year-capital']),
    ['arrivals','basin-view','capital-view','capital-uhd'],
    ['route','ordinary','prepared','closed'],['route','crosscheck','diverse'],
    ...['commuters','personTime','personWait','streetPeak'].map(k=>[k,'street-shut','street-reload','street-proof',
      'street-jobs','street-tables']),
    ['turns','street-shut','street-reload','street-jobs','street-tables'],
    ['commuters','street-shut','district-rush','district-sun','district-8t'],
    ...['digest','assignments','time_integral','queue_integral','table_queries','hops_total']
      .map(k=>['district_'+k,'district-rush','district-sun','district-8t']),
    ...['peak_active','peak_queued'].map(k=>['district_'+k,'district-rush','district-8t']),
    ['returnTime','street-open','street-shut','street-reload'],
    ['returnWait','street-open','street-shut','street-reload'],
    ['commuters','street-hd','street-uhd','street-trace'],
    ['streetPeak','street-reload','street-hd','street-uhd','street-trace'],
    ...['cityLayout','roster','streetMap'].map(k=>[k,...[...records.values()]
        .filter(r=>r.marks[k] && !(k==='streetMap' && r.name==='street-wide')).map(r=>r.name)]),
    ['world','capture-local','local-view'],
    ['meters','spread','repacked'],
    ['meters','surge','predict-clean','predict-late'],
    ['meters','predict-whole','predict-local'],
    ...['service','queue','walk'].map(mark=>[mark,'metro','metro-direct','metro-staged','metro-late']),
    ...['detour','crowd'].flatMap(id=>['service','queue','walk'].map(field=>[field,id,id+'-resume'])),
    ['geography',...[...records.values()].filter(r=>r.marks.geography).map(r=>r.name)]
  ];
  if (records.has('street-open') && records.has('street-shut')) {
    const open=records.get('street-open').marks,closed=records.get('street-shut').marks;
    assert(+closed.north>+open.north && +closed.personWait>+open.personWait,'closure lost its effect');
  }
  for (const id of ['edge','guard']) {
    const before=id+'-before',after=id+'-after';
    if (!records.has(before) || !records.has(after)) continue;
    for (const key of ['sampleCount','sampleFrames']) groups.push([key,before,after]);
    for (const key of ['softMiss','hardMiss'])
      assert(+records.get(before).marks[key]>+records.get(after).marks[key],id+' degradation '+key);
  }
  let pairs=0;
  for (const [field,...names] of groups) {
    const [first,...rest]=names.filter(k=>records.has(k));
    for (const second of rest) {
      equal(records.get(first).marks[field],records.get(second).marks[field],
        field+': '+first+' / '+second);
      ++pairs;
    }
  }
  return pairs;
}
function check(root,filter='All') {
  const suiteList=matrix(path.join(__dirname,'bench.ps1'));
  const selected=filter==='All' ? [...suiteList.keys()] : filter.split(',');
  assert(selected.length===new Set(selected).size,'duplicate suite');
  const jobs=selected.flatMap(k=>{
    assert(suiteList.has(k),'unknown suite '+k);
    return suiteList.get(k);
  });
  const flat=fs.existsSync(path.join(root,'commands.txt'));
  const folders=new Map(),records=new Map();
  for (const job of jobs) {
    const dir=flat?root:path.join(root,job.suite);
    if (!folders.has(dir)) folders.set(dir,[]);
    folders.get(dir).push(job.name+'.txt  '+job.command);
  }
  for (const [dir,expected] of folders) {
    const actual=read(path.join(dir,'commands.txt')).trimEnd().split('\n');
    equal(actual.length,expected.length,'number of commands in '+dir);
    expected.forEach((line,i)=>equal(actual[i],line,'wrong command at line '+(i+1)));
  }
  for (const job of jobs) {
    const file=path.join(root,flat?'':job.suite,job.name+'.txt');
    try { verify(job,read(file),records); }
    catch (error) { throw new Error(file+' — '+error.message); }
  }
  const comparisons=compare(records);
  return {suites:selected, cases:records.size, comparisons, reports:[...records.values()]};
}
function markdown(results) {
  const table=['# 运行记录','',
    results.cases+' 项负载通过，另有 '+results.comparisons+' 项跨记录比较一致。耗时为毫秒，超时不影响正确性判定。','',
    '| 负载 | 采样 | 次数 | 平均 | P50 | P95 | P99 | 最慢 | 最慢样本序号 |',
    '| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |'];
  for (const r of results.reports) {
    const id=r.suite+'/'+r.name;
    if (!r.stats.length) table.push('| '+id+' | — | — | — | — | — | — | — | — |');
    for (const s of r.stats) {
      table.push('| '+[id,s.label,s.n,...[s.mean,s.p50,s.p95,s.p99,s.max].map(f=>f.toFixed(4)),
        s.worstIndex].join(' | ')+' |');
    }
  }
  return table.join('\n');
}
if (require.main===module) try {
  const [, ,root,filter='All',format='summary',...extra]=process.argv;
  assert(root && !extra.length && ['summary','json','md'].includes(format),
    'node tools/check-results.cjs <dir> [All|Quick,Map,...] [summary|json|md]');
  const results=check(root,filter);
  if (format==='json') console.log(JSON.stringify(results,null,2));
  else if (format==='md') console.log(markdown(results));
  else console.log('verified='+results.cases+' comparisons='+results.comparisons+
    ' suites='+results.suites.join(',')+' result=PASS');
} catch (error) {
  console.error('result=FAIL '+error.message);
  process.exitCode=1;
}
module.exports={check,verify,compare,matrix,markdown,linkedTrace};
