// Mutation tests on the installed, archived benchmark fixtures.
// Run with: node --test tools/check-results.test.cjs
'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {verify,compare,check,matrix,linkedTrace} = require('./check-results.cjs');
const {commute,yearTables,replayTable,pacedTable,localHeadings} = require('./guide.cjs');
const {report,checkInterop,checkFile}=require('./check-interop.cjs');
const {report:serviceReport,checkRestart}=require('./check-restart.cjs');
const {report:revisitReport,checkRevisit}=require('./check-revisit.cjs');
const {sources}=require('./check-boundaries.cjs');
const figures=require('./check-figures.cjs');
const {progressAt,queueAt,crossingStats,monthInfo} = require('./web/site.js');
const root = path.join(__dirname,'../docs/benchmarks');
const jobs = [...matrix(path.join(__dirname,'bench.ps1')).values()].flat();
const job = name => jobs.find(j=>j.name===name);
const read = name => fs.readFileSync(path.join(root,job(name).suite,name+'.txt'),'utf8');
test('library sources and installed examples respect the module boundary',()=>{
  const original=file=>fs.readFileSync(path.join(__dirname,'..',file),'utf8');
  assert(sources().examples>=18);
  for (const [bad,extra] of [
    ['src/morton.hpp','#include <meridian/executor.hpp>'],
    ['src/interleave.hpp','#include <meridian/planet.hpp>'],
    ['include/meridian/time.hpp','#include <meridian/access_codec.hpp>'],
    ['include/meridian/d3d11.hpp','#include <meridian/block_store.hpp>'],
    ['src/cadence.cpp','#include "../labs/scenario.hpp"'],
    ['examples/consumer/flyover.cpp','#include "../../src/services.hpp"'],
    ['CMakeLists.txt','target_link_libraries(meridian_planet PRIVATE Meridian::Core)'],
    ['examples/consumer/CMakeLists.txt','add_subdirectory(../../)'],
    ['examples/runtime_sandbox/CMakeLists.txt','include_directories("C:/internal")'],
    ['examples/runtime_sandbox/CMakeLists.txt','FetchContent_MakeAvailable(engine)'],
    ['examples/runtime_sandbox/CMakeLists.txt','add_library(bad $<TARGET_OBJECTS:meridian_core>)'],
    ['examples/runtime_sandbox/CMakeLists.txt','ExternalProject_Add(engine)'],
    ['examples/runtime_sandbox/CMakeLists.txt','target_link_libraries(rivergate PRIVATE core.lib)'],
    ['examples/runtime_sandbox/registration.cpp','#include "../consumer/main.cpp"'],
    ['examples/runtime_sandbox/registration.cpp','#include "../../src/runtime.cpp"']
  ]) assert.throws(()=>sources(file=>original(file)+(file===bad?'\n'+extra+'\n':'')),
    /forbidden dependency|cannot include|depends on private|unexpected linked|independent installed|exported SDK targets|different example|outside the installed/);
});
test('the manual images map to distinct captures and compare in top-down RGB order',()=>{
  const refs=fs.readdirSync(path.join(__dirname,'../docs/figures')).filter(n=>n.endsWith('.png'));
  const images=new Set(refs.map(file=>figures.bmp(file.slice(0,-4))));
  assert.equal(refs.length,41);
  assert.equal(images.size,refs.length);
  assert(images.has('zoom--33.bmp') && images.has('capital-open.bmp'));
  const rgb=Buffer.alloc(1280*720*3), data=Buffer.alloc(54+1280*720*4);
  data.write('BM');
  data.writeUInt32LE(54,10);
  data.writeInt32LE(1280,18);
  data.writeInt32LE(-720,22);
  data.writeUInt16LE(32,28);
  rgb[0]=data[56]=17;
  rgb[1]=data[55]=201;
  rgb[2]=data[54]=99;
  data[57]=255;
  assert.deepEqual(figures.compare(rgb,data),{changed:0,first:-1,peak:0});
  data[54+1280*4+2]=7;
  data[data.length-3]=16;
  assert.deepEqual(figures.compare(rgb,data),{changed:2,first:1280,peak:16});
  data.writeInt32LE(720,22);
  assert.throws(()=>figures.compare(rgb,data));
});
test('the paced comparison retains both controls, every missed slot and all four trials',()=>{
  const inputs=check(root,'Capital,Retention');
  const table=pacedTable(inputs);
  assert.equal((table.match(/<th scope="row">/g)||[]).length,6);
  assert.match(table,/capital-uhd\.txt/);
  assert.match(table,/class="overtime">4<\/td>/);
  assert.match(table,/class="overtime">2<\/td>/);
  assert.equal((table.match(/<td>43<\/td>/g)||[]).length,2);
  inputs.reports.find(row=>row.name==='detail-on-b').metrics.missed_frame_slots++;
  assert.throws(()=>pacedTable(inputs),/incomplete pacing record/);
});
test('Chinese headings preserve their names through offline conversion',()=>{
  const page=localHeadings({toc:'<h2 id="section">城市</h2><h3 id="section-1">城市</h3>'+
    '<h2 id="specific">手工锚点</h2><h3 id="section-3">第 3 章</h3>'+
    '<h3 id="section-4">测量 4K</h3><h3 id="section-5">a &amp; b</h3>'}).toc;
  assert.equal(page,'<h2 id="城市">城市</h2><h3 id="城市-1">城市</h3>'+
    '<h2 id="specific">手工锚点</h2><h3 id="第-3-章">第 3 章</h3>'+
    '<h3 id="测量-4k">测量 4K</h3><h3 id="section-5">a &amp; b</h3>');
});
test('handoffs preserve the original, rebuilt and final byte counts',()=>{
  const results=checkInterop(root);
  assert.equal(results.length,2);
  assert.deepEqual(checkFile(path.join(root,'Interop/1200k-raw.txt')),results[0]);
  assert.deepEqual(checkFile(path.join(root,'Interop/30000k-compact.txt')),results[1]);
  assert.deepEqual(results[1].active,[16829,23798]);
  const data=fs.readFileSync(path.join(root,'Interop/30000k-compact.txt'),'utf8');
  for (const [re,to] of [
    [/byte_equal=\d+ byte_equal=/,'byte_equal=42 byte_equal='],
    [/byte_equal=\d+ final_equal=/,'byte_equal=42 final_equal='],
    [/read_tick=310 crc32c=\d+/,'read_tick=310 crc32c=0'],
    [/emitted_tick=3150 crc32c=\d+/,'emitted_tick=3150 crc32c=0'],
    [/physical_bytes=\d+/,'physical_bytes=42'],
    [/digest=13063591104199888982/,'digest=13063591104199888981'],
    [/return_leg=1/,'return_leg=0'],
    [/street_active=23798/,'street_active=0']
  ]) {
    const altered=data.replace(re,to);
    assert.notEqual(altered,data);
    assert.throws(()=>report(altered,30000000,true));
  }
});
test('late-year replays follow the original time indices, traffic and audit',()=>{
  const result=checkRevisit(root);
  assert.equal(result.points.length,24);
  assert.equal(result.finish-result.start,360000);
  assert.deepEqual(result.trials.map(t=>t.lanes),[4,4,8]);
  const table=replayTable(result);
  assert.equal(table.match(/scope="row"/g).length,24);
  assert.equal(table.match(/class="overtime"/g).length,24+result.trials.reduce((a,b)=>a+b.probeOver,0));
  assert.match(table,/347 天 · 3080 步/);
  assert.equal(result.points.reduce((a,b)=>a.original>b.original?a:b).tick,2079080);
  const log=fs.readFileSync(path.join(root,'Revisit/year-local.txt'),'utf8');
  for (const [from,to] of [
    [/probe=2 tick=\d+/,'probe=2 tick=5'],
    [/rural_queued=\d+/,'rural_queued=11111111'],
    [/compared_steps=360000/,'compared_steps=359999'],
    [/match_end=1 byte_equal=\d+/,'match_end=1 byte_equal=1'],
    [/match_start=2 byte_equal=\d+/,'match_start=2 byte_equal=1'],
    [/digest=\d+/,'digest=1'],
    [/window_0 n=\d+/,'window_0 n=1'],
    [/trials=3/,'trials=2']
  ]) {
    const edited=log.replace(from,to);
    assert.notEqual(edited,log);
    assert.throws(()=>revisitReport(read('year-local'),edited));
  }
});
test('service queue and command suffix survive three separate restarts',()=>{
  const [left,right]=checkRestart(root);
  assert.notEqual(left.digest,right.digest);
  const data=fs.readFileSync(path.join(root,'Interop/service-1000k.txt'),'utf8');
  for (const [re,to] of [
    [/compiler=gcc mode=resume/,'compiler=msvc mode=resume'],
    [/checkpoint_crc=\d+/,'checkpoint_crc=4294967296'],
    [/suffix_crc=\d+/,'suffix_crc=4294967296'],
    [/restart=0/,'restart=1'],
    [/mid_equal=\d+/,'mid_equal=1'],
    [/final_equal=\d+/,'final_equal=1'],
    [/mismatched_pair_rejected=1/,'mismatched_pair_rejected=0'],
  ]) {
    const mutated=data.replace(re,to);
    assert.notEqual(mutated,data);
    assert.throws(()=>serviceReport(mutated));
  }
});
test('network guide displays the recorded passenger counts and costs',()=>{
  for (const [k,wait,travel,last] of [['open',25489444,65060980,2285],['shut',16269195,60217595,2050],
    ['trunk',16288276,60215458,2052],['local',25493990,65088438,2286]]) {
    const row=linkedTrace(read('linked-'+k));
    assert.deepEqual(crossingStats(row),{people:65536,wait:wait/65536,move:(travel-wait)/65536,
      total:travel/65536});
    const done={moving:0,waiting:0,fast:0,bypass:0,street:0,arrived:65536};
    assert.deepEqual(queueAt(row,last),done);
    assert.deepEqual(queueAt(row,last+100),done);
    assert.ok(queueAt(row,last-1).arrived<65536);
    const q=queueAt(row,630);
    assert.equal(q.arrived+q.waiting+q.moving,65536);
    assert.equal(q.fast+q.bypass+q.street,q.waiting);
    assert.equal(q.fast===0,k==='shut'||k==='trunk');
  }
});
test('year plot shows all windows, preserving missing stage details',()=>{
  const report=check(root,'Year');
  const data=yearTables(report).timeline;
  assert.equal(data.length,5);
  for (const [i,row] of data.entries()) {
    const record=report.reports[i];
    const steps=record.stats.find(s=>s.label==='all_ticks');
    assert.equal(row.name,record.name);
    assert.equal(row.months.length,12);
    const peak=row.months[Math.floor(steps.worstIndex/180000)];
    assert.equal(peak.worst.index,steps.worstIndex);
    assert.equal(peak.max,steps.max);
    for (const [j,m] of row.months.entries()) {
      const info=monthInfo(m);
      assert.equal(info.range,'第 '+(j*30+1)+' 至 '+((j+1)*30)+' 天');
      if (m.worst) {
        assert.ok(info.day>j*30 && info.day<=(j+1)*30);
        assert.ok(info.longest>=0 && info.longest<=m.max);
        assert.ok(info.event.includes(info.phase));
      } else {
        assert.equal(info.day,undefined);
        assert.ok(info.event.includes('未保留'));
      }
    }
  }
});
test('complete archive, all commands present',()=>{
  const report=check(root);
  assert.equal(report.cases,jobs.length);
  assert.ok(report.comparisons>0);
  const heavy=report.reports.find(r=>r.name==='local-view');
  assert.equal(typeof heavy.marks.world,'string');
  assert.ok(BigInt(heavy.marks.world)>BigInt(Number.MAX_SAFE_INTEGER));
});
for (const [name,re,change] of [
  ['why',/result=PASS/,''],
  ['detail-hd',/pixels=\d+/,'pixels=12'],
  ['detail-uhd',/mismatches=0/,'mismatches=1'],
  ['detail-hd',/hits=\d+/,'hits=0'],
  ['detail-uhd',/retained_submitted=\d+/,'retained_submitted=0'],
  ['detail-off-a',/reused_frames=\d+/,'reused_frames=1'],
  ['detail-on-a',/first_reused=\d+/,'first_reused=0'],
  ['detail-on-b',/detail_bytes=\d+/,'detail_bytes=0'],
  ['detail-off-b',/first_missed=\d+/,'first_missed=999'],
  ['record-solo',/words=\d+/,'words=1'],
  ['record-solo',/commands=\d+/,'commands=2'],
  ['record-parallel',/sorted_inputs=\d+/,'sorted_inputs=0'],
  ['record-parallel',/mid_equal=\d+/,'mid_equal=0'],
  ['record-solo',/checkpoint_compact=\d+/,'checkpoint_compact=0'],
  ['record-solo',/suffix_crc=\d+/,'suffix_crc=4294967296'],
  ['record-solo',/final_equal=\d+/,'final_equal=9'],
  ['record-parallel',/compared=\d+/,'compared=1'],
  ['record-parallel',/queue_area=\d+/,'queue_area=1'],
  ['record-parallel',/base_equal=1/,'base_equal=0'],
  ['turn',/holes=0/,'holes=1'],
  ['ultra',/view=3840x2160/,'view=1920x1080'],
  ['edge-ultra',/hard_samples=0/,'hard_samples=1'],
  ['edge',/settle_frames=\d+/,'settle_frames=1024'],
  ['edge-after',/variant=1/,'variant=0'],
  ['zoom',/max_cursor_drift_px=\S+/,'max_cursor_drift_px=2'],
  ['lookup-uhd',/mismatches=0/,'mismatches=1'],
  ['lookup-hd',/local_steps=0/,'local_steps=22'],
  ['lookup-uhd',/deliberate_holes=\d+/,'deliberate_holes=0'],
  ['lookup-hd',/pixels_checked=\d+/,'pixels_checked=1920'],
  ['local-combined',/integrated_person_ticks=\d+/,'integrated_person_ticks=19'],
  ['basin-combined',/first_min=100/,'first_min=99'],
  ['basin-solo',/empty_area_pct=\S+/,'empty_area_pct=101'],
  ['basin-view',/basins=1/,'basins=0'],
  ['basin-uhd',/viewport=3840x2160/,'viewport=1920x1080'],
  ['basin-uhd',/inherited_samples=\d+/,'inherited_samples=900000000'],
  ['full',/terrain_window=after_first_second/,'terrain_window=unknown'],
  ['basin-capture',/profile=3/,'profile=2'],
  ['basin-capture',/verified=\d+/,'verified=0'],
  ['capital-release',/retained_pages=0/,'retained_pages=1'],
  ['capital-capture',/resume_200 n=90/,'resume_200 n=89'],
  ['capital-uhd',/empty_snapshot_slots=0/,'empty_snapshot_slots=1'],
  ['capital-view',/initial_tick=0/,'initial_tick=1'],
  ['capital-uhd',/\bframe_slots=\d+/,'frame_slots=0'],
  ['basin-session',/basins=1/,'basins=0'],
  ['year-local',/passenger_moves=\d+/,'passenger_moves=1'],
  ['year',/through_day=30\b/,'through_day=15'],
  ['year-jobs',/window_ticks=180000/,'window_ticks=179999'],
  ['year-basins',/window_mean_ms=\S+/,'window_mean_ms=1000'],
  ['year-capital',/window_over=\d+/,'window_over=1800001'],
  ['year-capital',/slow_tick=\d+/,'slow_tick=2160001'],
  ['year',/roster=\S+/,'roster=10000'],
  ['year-jobs',/through_day=30 (.*)\r?\nprocess working_set_bytes=\d+/,'through_day=30 $1\nprocess working_set_bytes=0'],
  ['year-local',/barrier_tail=\S+/,'barrier_tail=-0.025'],
  ['year-basins',/peak_synthetic_backlog_ms=\S+/,'peak_synthetic_backlog_ms=-1'],
  ['town-all',/tail_pending=\d+/,'tail_pending=0'],
  ['range-one',/splits=0/,'splits=2'],
  ['linked-wide',/matched_entries=\d+/,'matched_entries=1'],
  ['linked-wide',/mixed_departures=\d+/,'mixed_departures=0'],
  ['linked-open',/bypass_east=0/,'bypass_east=1'],
  ['linked-trunk',/local_edit=0/,'local_edit=1'],
  ['linked-local',/trunk_edit=0/,'trunk_edit=1'],
  ['linked-shut',/region_rebuilds=4/,'region_rebuilds=2'],
  ['linked-solo',/separate_hits=\d+/,'separate_hits=1'],
  ['linked-one',/wait_integral=\d+/,'wait_integral=2'],
  ['linked-shut',/byte_equal=\d+/,'byte_equal=4'],
  ['linked-shut',/trace_moving \d+,/,'trace_moving 7777,'],
  ['linked-wide',/trace_waiting /,'trace_waiting 0,'],
  ['range-four',/evictions=0/,'evictions=9'],
  ['port-four-4t',/trees_per_port=6/,'trees_per_port=2'],
  ['range-four',/replanned=\d+/,'replanned=0'],
  ['range-parallel',/\blanes=4/,'lanes=1'],
  ['port-burst-8t',/peak_active=30000000/,'peak_active=29999999'],
  ['port-burst',/wait_integral=\d+/,'wait_integral=5'],
  ['port-four-4t',/byte_equal=\d+/,'byte_equal=44'],
  ['port-wide',/compared=30000000/,'compared=2'],
  ['district-general',/compact=0/,'compact=1'],
  ['district-compact',/basins=1/,'basins=0'],
  ['local-view',/street_frames=\d+/,'street_frames=0'],
  ['full',/\bbyte_equal=\d+/,'byte_equal=0'],
  ['session-jobs',/active_frame_unchanged=1/,'active_frame_unchanged=0'],
  ['patch',/marked_leaves=\d+/,'marked_leaves=1'],
  ['patch-group',/shared_pages=\d+/,'shared_pages=0'],
  ['mip',/equal_pixels=1/,'equal_pixels=0'],
  ['blocks-large',/original_intact=1/,'original_intact=0'],
  ['blocks-large',/max_error_px=\S+/,'max_error_px=0.5'],
  ['city-hd',/equal_images=27/,'equal_images=2'],
  ['city-uhd',/camera_rebakes=0/,'camera_rebakes=1'],
  ['street-shut',/closed=1/,'closed=0'],
  ['street-open',/arrived_at_sample=\d+/,'arrived_at_sample=0'],
  ['street-reload',/canonical=1/,'canonical=0'],
  ['street-wide',/main_quota=26/,'main_quota=10'],
  ['street-proof',/strides=\d+/,'strides=1'],
  ['street-proof',/shared_door_trips=20/,'shared_door_trips=0'],
  ['street-hd',/equal_archive=1/,'equal_archive=0'],
  ['street-uhd',/followed_frames=\d+/,'followed_frames=0'],
  ['capital-case',/team_delay=\d+/,'team_delay=0'],
  ['street-tables',/table_queries=\d+/,'table_queries=0'],
  ['street-jobs',/table_closed_rows=\d+/,'table_closed_rows=0'],
  ['street-trace',/trace_frames=\d+/,'trace_frames=1'],
  ['district-rush',/queue_integral=\d+/,'queue_integral=0'],
  ['district-rush',/independent_ticks=\d+/,'independent_ticks=1'],
  ['district-sun',/begin=600\b/,'begin=599'],
  ['district-8t',/finished=6000/,'finished=5999'],
  ['capital-case',/first_wait=294/,'first_wait=293'],
  ['capital-case',/member_2=243/,'member_2=244'],
  ['capital-case',/target=2146/,'target=2147'],
  ['capital-combined',/homeward_trips=\d+/,'homeward_trips=0'],
  ['capital-session',/street_loaded=1/,'street_loaded=0'],
  ['capital-home',/leg=1/,'leg=0'],
  ['capital-home',/replay_tick=\d+/,'replay_tick=1'],
  ['capital-view',/queues_visible=\d+/,'queues_visible=0'],
  ['capital-uhd',/watch_id=34232/,'watch_id=0'],
  ['year-capital',/outward_units=\d+/,'outward_units=1'],
  ['mip',/blend_strong=\d+/,'blend_strong=999999999'],
  ['globe',/p99_ms=\S+/,'p99_ms=NaN'],
  ['metro-staged',/edit_at=200/,'edit_at=201'],
  ['detour',/queue_integral=\d+/,'queue_integral=1'],
  ['crowd',/peak_served=1/,'peak_served=2'],
  ['metro',/restored_at=\d+/,'restored_at=0'],
  ['ferry',/predicted=\d+/,'predicted=0']
]) test(name+' catches '+re,()=>{
  const text=read(name), mutated=text.replace(re,change);
  assert.notEqual(text,mutated);
  verify(job(name),text,new Map());
  assert.throws(()=>verify(job(name),mutated,new Map()));
});
test('cross-case comparison preserves the last digit of uint64',()=>{
  const records = new Map();
  for(const name of ['wake','eager'])verify(job(name),read(name),records);
  assert.ok(compare(records)>0);
  const a=records.get('wake').marks,b=records.get('eager').marks;
  a.tail='18446744073709551614';
  b.tail='18446744073709551615';
  assert.equal(Number(a.tail),Number(b.tail));
  assert.throws(()=>compare(records),/tail/);
});
test('interactive chart reproduces both attendance histories at every step',()=>{
  const input=read('capital-case');
  const [open,shut]=commute(input);
  assert.throws(()=>commute(input.replace('member_2=243','member_2=244')));
  for (const branch of [open,shut]) {
    let work=0;
    for (let boundary=0;boundary<=1000;++boundary) {
      const actual=progressAt(branch,boundary);
      assert.equal(actual.amount,work);
      assert.equal(actual.amount===branch.target,boundary>=branch.complete);
      for (const arrival of branch.members)
        if (arrival<boundary && work<branch.target) ++work;
    }
  }
  assert.equal(progressAt(open,310).amount,264);
  assert.equal(progressAt(shut,310).amount,0);
  assert.match(progressAt(shut,310).status,/已等 16 步/);
  assert.equal(progressAt(open,800).amount,2146);
  assert.equal(progressAt(shut,800).amount,1588);
  assert.match(progressAt(shut,940).status,/迟交 140 步/);
});
