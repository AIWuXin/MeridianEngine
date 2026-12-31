#!/usr/bin/env node
'use strict';
// Validate the complete build and runtime receipts in a source or Review kit.
// These correctness runs have no bearing on throughput.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const ss=require('./check-ss.cjs');
const {verifyLaneMasks,rejectionPairs,replayRun,lifetime}=require('./check-temporal.cjs');

function ctest(log) {
  const totals=[];
  const names=new Set(),ids=new Set();
  let expected;
  for (const line of log.split('\n')) {
    const row=/^\s*(\d+)\/(\d+) Test\s+#(\d+): ([\w.-]+)\s+\.+\s+Passed\s+[\d.]+ sec$/.exec(line);
    if (row) {
      if (!names.size) expected=+row[2];
      assert.equal(+row[2],expected,'mixed CTest totals');
      assert.equal(+row[1],names.size+1,'missing CTest result');
      assert.ok(+row[2]>=+row[1] && !ids.has(row[3]) && !names.has(row[4]),'repeated CTest');
      ids.add(row[3]);
      names.add(row[4]);
    } else if (/^100% tests passed, 0 tests failed out of \d+$/.test(line)) {
      assert.equal(+line.split(' ').at(-1),names.size);
      assert.ok(names.size && names.size===expected);
      totals.push([...names].sort());
      names.clear();
      ids.clear();
    } else assert.doesNotMatch(line,/^\s*\d+\/\d+ Test |tests failed out of |^\s*The following tests FAILED/);
  }
  assert.equal(names.size,0,'missing CTest summary');
  return totals;
}

function windows(read) {
  const release=ctest(read('release-ffd3723.txt'));
  assert.deepEqual(release.map(a=>a.length),[133]);
  for (const test of ['Core.windows','Labs.temporal_endpoints','Labs.temporal_restart','Labs.temporal_negative'])
    assert.ok(release[0].includes(test),'missing '+test);
  const debug=ctest(read('debug-274cafa.txt'));
  assert.deepEqual(debug.map(a=>a.length),[11]);
  assert.ok(debug[0].includes('Core.windows') && debug[0].every(v=>release[0].includes(v)));
  const sdk=read('windows-696ff5f.txt');
  assert.ok(sdk.includes('# tests 149\n# suites 0\n# pass 149\n# fail 0\n# cancelled 0\n# skipped 0\n# todo 0'));
  assert.ok(sdk.includes('canonical_archives=20 result=PASS'));
  assert.ok(sdk.includes('installed=Core,Planet,Pixels,D3D11 result=PASS'));
  assert.ok(sdk.includes('[SDK prior recipe]\nrivergate: unsupported runtime archive or rules'));
  const apps=['External.host','External.streams','External.windows'];
  assert.deepEqual(ctest(sdk),[release[0],apps,apps]);
  for (const config of ['Release','Debug'])
    assert.ok(sdk.includes('configuration='+config+' d3d11=True headers=55 applications=18 result=PASS'));
  assert.ok(sdk.includes('sdk_files=69 changed=0 incompatible_recipe_rejected=1 resumed_bytes_equal=1'));
  const install=read('installed-windows.txt');
  assert.deepEqual(install.match(/^configuration=\w+$/gm),['configuration=Release','configuration=Debug']);
  for (const log of [sdk,install]) {
    assert.doesNotMatch(log,/result=(?:FAIL|UNAVAILABLE)\b/);
    for (const marker of [
      'boundary=250 events=4 calls=4 undeclared_calls=250 result=PASS',
      'boundary=513 commits=5 events=1026 checkpoint=97 reset=151 byte_equal=1 result=PASS',
      'boundary=181 amount=567 events=2 paused_debt=40 delivery=120 stopped_debt=1 result=PASS'])
      assert.equal(log.split(marker).length,3,marker);
  }
  assert.ok(install.endsWith('relocated=1 unchanged=1 configurations=2 result=PASS'));
  const trials=read('placement-ffd3723.txt').split(/(?=^ss_replay )/m);
  assert.equal(trials.length,3);
  assert.match(trials[1],/lanes=19 .*town_lanes=14/);
  assert.ok(trials[1].trimEnd().endsWith('lane placement needs one primary lane per performance core and enough remaining processors'));
  assert.ok(read('lane-reject.txt').endsWith('lane placement needs one primary lane per performance core and enough remaining processors'));
  const verify=(log,grouped)=>{
    const data=ss.parse(log);
    verifyLaneMasks(data,20,14,grouped);
    assert.match(log,/seed=464384013 rows=600000 cities=4 days=1 until=120 reference_lanes=1 lanes=20 camera=3 grain=8 flags=37 town_lanes=14/);
    assert.match(log,/^temporal_mask=515815 max_width=256$/m);
    assert.match(log,/^runtime_steps=120 runtime_boundary=120 .* primary=6 independent=14 joins=7 fallback_steps=0 /m);
    assert.match(log,/compared_event_steps=120 observations=7 fast_ranges=5 fast_ticks=118/);
    assert.match(log,/differences=0 result=PASS\s*$/);
    const cuts=data.all('checkpoint=');
    assert.deepEqual(cuts.map(c=>+c.checkpoint),[0,100,101,110,120]);
    return [cuts,data.row('resume='),data.row('runtime_steps='),data.row('steps=')];
  };
  assert.deepEqual(verify(trials[0],true),verify(trials[2],false));
  assert.deepEqual(verify(trials[2],false),verify(read('lane-replay.txt'),false));
  return {release:release[0].length,debug:debug[0].length,node:149,headers:55,originalClients:18,windowClients:3,configurations:2};
}

function labChecks(log) {
  // GDB startup/exit messages can surround stdout. Compare complete rows
  // from the process itself, without manufacturing performance metadata.
  const lines=log.split('\n');
  function capture(begin,end) {
    const indices=prefix=>lines.flatMap((v,i)=>v.startsWith(prefix)?[i]:[]);
    const a=indices(begin),b=indices(end);
    assert.ok(a.length===1 && b.length===1 && a[0]<b[0],begin+' through '+end);
    return ss.parse(lines.slice(a[0],b[0]+1).join('\n'));
  }
  const seats=capture('competition ','compared_choices=');
  assert.deepEqual(seats.row('competition '),{rows:'80000',input_lanes:'4',method:'4',scattered:'1',budget:'33',
    order:'8',avx2:'1',sse2:'0',audit_pairs:'0',seed:'4242'});
  rejectionPairs(seats);
  assert.deepEqual(seats.row('verified_slices='),{verified_slices:'4988',verified_evictions:'55831',verified_decisions:'164593'});
  assert.deepEqual(seats.row('seats='),{seats:'72000',proposals:'164593',assigned:'72000',unmatched:'8000',
    displaced:'55831',first_choice:'35061',digest:'13122342470636382642'});
  assert.deepEqual(seats.row('compared_choices='),{compared_choices:'320000',compared_offers:'164593',final_rows:'80000',differences:'0'});
  const local=capture('local_lifetime=','lifetime_ticks=');
  const town=lifetime(local,{args:'8'});
  const data=capture('ss_replay ','steps=1310 ');
  assert.deepEqual(data.row('temporal_mask='),{temporal_mask:'515815',max_width:'256'});
  const replay=replayRun(data,{args:'600000 4 1 3 1310 8 37 2 --temporal 515815 256 --runtime-ss'},515815,256);
  assert.equal(data.row('city_streams=').city_streams,String(replay.calls));
  assert.equal(data.row('city_streams=').consumed_arrivals,'159972');
  assert.deepEqual(data.row('steps='),{steps:'1310',batches:'61',pauses:'15',publications:'19',snapshots:'8',
    compared_bytes:'481253616',reads:'1',departures:'183234',admissions:'10698180',arrivals:'182015',
    settlements:'487788',moves:'83200',completions:'63284',differences:'0',result:'PASS'});
  assert.deepEqual([replay.fast,replay.calls],[45,62]);
  return {town:town.digest,tail:town.tail_digest,checkpointCrc:data.all('checkpoint=').map(item=>item.crc),
    events:data.row('steps='),windows:data.row('compared_event_steps=')};
}
function sanitizer(log,kind) {
  const tests='runtime windows renewal_windows periodic_stream regions flow_reference local_transit matching entities road_network spatial_queries scheduled paged'
    .split(' ').map(name=>'./build/meridian_'+name+'_test');
  tests.push('./windows-build/exact_windows','./windows-build/exact_streams','./windows-build/exact_host',
             './app-build/registration','./app-build/river_checks','./build/meridian_decision_checks',
             './build/meridian_competition','./build/meridian_temporal_lifetime','./build/meridian_replay');
  const result=sanitizerProcesses(log,kind,tests,'sanitizer');
  for (const marker of [
      'audit_methods=3 rejected=18 result=PASS',
      'runtime barriers=25 schedules=3 stable=1 overlap=1 invalid_views=0 result=PASS',
      'window_endpoints=492 lanes=1,4,8 omitted_event_detected=1 result=PASS',
      'boundary=250 events=4 calls=4 undeclared_calls=250 result=PASS',
      'boundary=513 commits=5 events=1026 checkpoint=97 reset=151 byte_equal=1 result=PASS',
      'boundary=181 amount=567 events=2 paused_debt=40 delivery=120 stopped_debt=1 result=PASS',
      'branch=A tracked=5 arrived=13 started=14 completed=18 bread=6',
      'branch=B tracked=5 arrived=23 started=26 completed=30 bread=6'])
    assert.equal(log.split(marker).length,2,'missing or duplicated '+marker);
  return {...result,labs:labChecks(log)};
}
function prefixSanitizer(log,kind) {
  const result=sanitizerProcesses(log,kind,['./build/meridian_competition'],'prefix_sanitizer');
  for (const line of [
    'competition rows=800000 input_lanes=4 method=6 scattered=1 budget=3333 order=8 avx2=1 sse2=0 audit_pairs=0 seed=4242',
    'verified_slices=494 verified_evictions=556106 verified_decisions=1645251',
    'seats=720000 proposals=1645251 assigned=720000 unmatched=80000 displaced=556106 first_choice=350116 digest=4845870197442482068',
    'compared_choices=3200000 compared_offers=1645251 final_rows=800000 differences=0',
    'result=PASS']) assert.equal(log.split('\n').filter(x=>x===line).length,1,'incomplete trial '+line);
  const proof=ss.parse(log);
  assert.equal(proof.row('audit_lanes=').audit_equal,'1');
  assert.equal(proof.all('rejection_pair=').length,10);
  return result;
}
function sanitizerProcesses(log,kind,tests,ending) {
  const thread=kind==='thread';
  const records=[];
  assert.ok(log.split('\n')[0].endsWith(' sanitizer='+kind));
  let conflicts=0,allocator=0,retries=0;
  const lines=log.split('\n');
  for (let index=0;index<lines.length;++index) {
    const line=lines[index];
    if (/^FATAL: ThreadSanitizer: unexpected memory mapping 0x[\da-f]+-0x[\da-f]+$/.test(line)) {
      assert.ok(thread);
      ++conflicts;
      ++retries;
      continue;
    }
    if (/^pre_main=tsan_allocator_mapping stack=[\w.-]+-\d+\.txt$/.test(line)) {
      assert.ok(thread);
      assert.ok(records.length<tests.length);
      assert.ok(line.endsWith('stack='+path.basename(tests[records.length])+'-'+(retries+1)+'.txt'),'unexpected pre-main process');
      assert.match(lines[++index],/^#0 .*__sanitizer::internal_mmap /);
      assert.match(lines[++index],/^#\d+ .*__tsan::InitializeAllocator/);
      assert.match(lines[++index],/^#\d+ .* in _dl_init /);
      ++allocator;
      ++retries;
      continue;
    }
    assert.doesNotMatch(line,/^#\d+ |ThreadSanitizer:|AddressSanitizer:|LeakSanitizer:|runtime error:|received signal|pre_main=|result=(?:FAIL|UNAVAILABLE)/i);
    if (!line.startsWith('test=')) continue;
    const item=/^test=(\S+) attempts=(\d+) result=PASS$/.exec(line);
    assert.ok(item && +item[2]<=64);
    assert.equal(+item[2],retries+1,'unexplained retry');
    retries=0;
    records.push(item[1]);
  }
  assert.deepEqual(records,tests);
  assert.equal(retries,0);
  assert.equal(lines.at(-1),ending+'='+kind+' result=PASS');
  return {tests:records.length,mapping:conflicts,preMain:allocator};
}

function viewer(log) {
  const lines=log.split('\n');
  assert.equal(lines.length,8);
  assert.match(lines[0],/^version=0\.5\.0 sha256=[A-F0-9]{64}$/);
  const modes=['Local','World','Workshops','Settlements','Basins','Capital'];
  for (const [i,name] of modes.entries()) {
    const argument='--smoke'+(i?'-'+name.toLowerCase():'');
    assert.ok(lines[i+1].startsWith('mode='+name+' argument='+argument+' exit=0 elapsed_ms='));
    assert.match(lines[i+1],/elapsed_ms=[1-9]\d*$/);
  }
  assert.equal(lines[7],'tests=6 result=PASS');
  return {cases:modes.length,sha256:lines[0].split('sha256=')[1]};
}

function posix(log,hashes) {
  assert.doesNotMatch(log,/\b(?:FAILED|Error|FAIL)\b|uninstalled reference/);
  const records=ctest(log);
  assert.equal(records.length,8,'two compilers with three external projects each');
  const first=records.slice(0,4);
  assert.deepEqual(first,records.slice(4),'different GCC and Clang tests');
  const [core,consumer,sandbox,examples]=first;
  assert.ok(core.includes('Core.windows') && core.includes('Labs.temporal_negative') && core.length>=100);
  assert.equal(consumer.length,18);
  assert.deepEqual(sandbox,['SDK.registration','SDK.restart','SDK.world']);
  assert.deepEqual(examples,['External.host','External.streams','External.windows']);
  for (const [name,avx] of [['gcc','ON'],['clang','OFF']]) {
    for (const line of ['cross_target='+name+' saves=4 streams=2 resumed=1 differences=0',
      'cross_target='+name+' linked=100000 tick=260 differences=0',
      'compiler='+name+' avx2='+avx+' isolation=PASS result=PASS'])
      assert.equal(log.split('\n').filter(v=>v===line).length,1,'missing '+line);
  }
  for (const [file,expected] of Object.entries(hashes)) {
    const rows=[...log.matchAll(/^([a-f0-9]{64})  (.+\.bin)$/gm)].filter(([, ,dest])=>dest.endsWith('/'+file));
    assert.equal(rows.length,2,'missing archive '+file);
    for (const name of ['gcc','clang'])
      assert.equal(rows.filter(([,sha,dest])=>sha===expected && dest.includes('/'+name+'/')).length,1,
                   'Windows and '+name+' '+file+' differ');
  }
  return {compilers:2,testsPerCompiler:first.map(v=>v.length),identicalSaves:Object.keys(hashes).length};
}

function upgrade(log,hashes,traces) {
  const lines=log.split('\n');
  for (const [name,bytes] of [['S0',1762],['S1',2950],['A',1954],['B',1954]]) {
    const expected=hashes[name+'.bin'].toUpperCase();
    assert.equal(lines.shift(),'archive='+name+' bytes='+bytes+' sha256='+expected+' byte_equal=1');
  }
  assert.equal(lines.shift(),'migration=0.4.0 sdk=0.5.0 cmake_pins_changed=1 cpp_changed=0 saves=4 traces=2 byte_equal=1');
  let count=0,events=0;
  for (const [branch,boundaries] of [['A',[3,13,14,18]],['B',[6,8,10,11,23,26,30]]]) {
    // Only parse the small logical tick. Full lines, including 64-bit
    // signals, have already been compared as strings by verify-upgrade.
    const ticks=traces[branch].split('\n').map(l=>JSON.parse(l).step);
    assert.equal(ticks.length,branch==='A'?118:131);
    assert.equal(lines.shift(),'branch='+branch+' events='+ticks.length+' version_only=1');
    for (const tick of boundaries) {
      const remaining=ticks.filter(t=>t>=tick).length;
      let previous;
      for (const [from,to] of [['0.4.0','0.5.0'],['0.5.0','0.4.0']]) {
        const line=lines.shift();
        const digest=line.match(/\bsha256=([A-F0-9]{64}) /);
        assert.ok(digest);
        if (previous) assert.equal(digest[1],previous,'different cut at '+tick);
        previous=digest[1];
        if (tick===8) assert.equal(previous.toLowerCase(),hashes['S1.bin']);
        const record='from='+from+' to='+to+' branch='+branch+' at='+tick+' sha256='+previous+
          ' events='+remaining+' cut_equal=1 final_equal=1 differences=0';
        assert.equal(line,record);
        ++count;
        events+=remaining;
      }
    }
  }
  assert.deepEqual(lines,['kits=2 branches=2 directions=2 checkpoints=11 restarts=22 sdk_changed=0 result=PASS']);
  return {oldClientRecompiled:true,directions:2,restarts:count,events};
}

function verify(root) {
  const read=file=>fs.readFileSync(path.join(root,'platform',file),'utf8').replace(/\r/g,'').trimEnd();
  const saved=JSON.parse(read('../rivergate-696ff5f.json'));
  assert.equal(saved.result,'PASS');
  const app=saved.default.branches;
  assert.deepEqual(app.map(b=>b.branch),['A','B']);
  const link=read('../legacy/cross-reference.txt').match(/sha256=([A-F0-9]{64}) v030_equal=1 result=PASS$/);
  assert.ok(link);
  const hashes=Object.fromEntries(read('windows-hashes.txt').split('\n').map(line=>line.split(' ')));
  assert.deepEqual(Object.keys(hashes).sort(),['A.bin','B.bin','S0.bin','S1.bin','link.bin']);
  assert.equal(hashes['link.bin'],link[1].toLowerCase());
  for (const branch of app) assert.equal(hashes[branch.branch+'.bin'],branch.sha256);
  const traces={A:read('../trace-A.txt'),B:read('../trace-B.txt')};
  const runtimeImages=upgrade(read('upgrade.txt'),hashes,traces);
  const reference=ss.readGroup(path.join(root,'raw/candidate-classesProof.sslog'))[0].info;
  const divergence=require('./temporal-difference.cjs').validate(JSON.parse(read('divergence.json')),reference);
  const asanUbsan=sanitizer(read('linux-address.txt'),'address,undefined');
  const tsan=sanitizer(read('linux-thread.txt'),'thread');
  assert.deepEqual(asanUbsan.labs,tsan.labs,'different lab state under instrumentation');
  return {windows:windows(read),runtimeImages,divergence,linux:posix(read('linux-release.txt'),hashes),
    asanUbsan,tsan,prefix:{asanUbsan:prefixSanitizer(read('prefix-address.txt'),'address,undefined'),
      tsan:prefixSanitizer(read('prefix-thread.txt'),'thread')},viewer:viewer(read('viewer.txt')),result:'PASS'};
}
if (require.main===module)
  console.log(JSON.stringify(verify(process.argv[2]||path.resolve(__dirname,'../docs/benchmarks/Temporal'))));
module.exports={verify,ctest,windows,posix,sanitizer,prefixSanitizer,viewer,upgrade};
