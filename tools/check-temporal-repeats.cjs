#!/usr/bin/env node
'use strict';
// Supplemental tests use a clean integration build. The input, thread
// layout and definitive results are compared to their release controls.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const ss=require('./check-ss.cjs');
const report=require('./temporal-report.cjs');
const temporal=require('./check-temporal.cjs');
const experiments=require('./temporal-allocation-trials.cjs');
const initial='274cafa653cdd8edbfce41f9faac4b1c915dd120';
const version='ffd3723661164b0f0ede6685871d99fc7ce3fdaf';
function repeat(entries,controls,environment,hardware,owners,width) {
  assert.equal(report.executions(controls),initial);
  assert.equal(report.executions(entries),version);
  report.chronology([...entries,...controls]);
  assert.equal(environment.base,version);
  assert.equal(environment.dirty,false);
  assert.ok(hardware.configuration && hardware.compiler && hardware.flags && hardware.power);
  for (const k of Object.keys(hardware)) assert.deepEqual(environment[k],hardware[k],k);
  assert.ok(Number.isFinite(environment.loadPct) && environment.loadPct>=0 && environment.loadPct<=100);
  assert.ok(environment.freeKiB>0 && environment.freeKiB<=environment.ramKiB);
  const first=Date.parse(entries[0].info.utc)-entries[0].info.wall*1000;
  assert.ok(Date.parse(environment.utc)<=first+100);
  const later=compare(entries,controls,owners,width);
  assert.equal(later.limited.lanes,owners?11:8);
  assert.equal(later.limited.side,owners?7:6);
  if (owners) for (const e of entries) assert.equal(ss.parse(e.raw).row('assignment_mode=').block_avx2,'1');
  return later;
}

function compare(entries,controls,owners,width) {
  const earlier=report.displays(controls,owners,515815);
  const later=report.displays(entries,owners,515815);
  const first=Date.parse(entries[0].info.utc)-entries[0].info.wall*1000;
  assert.ok(Date.parse(controls[1].info.utc)<=first+100);
  for(const [i,mode] of ['limited','uncapped'].entries()) {
    const before=earlier[mode],after=later[mode],original=controls[i].info;
    assert.equal(entries[i].info.name,original.name);
    assert.equal(entries[i].info.args,original.args.replace(' --temporal 515815 '+before.width+' ',' --temporal 515815 '+width+' '));
    assert.equal(after.label,original.name);
    assert.equal(before.uncapped,!!i);
    assert.equal(after.uncapped,!!i);
    assert.equal(after.width,width);
    for(const k of ['digest','lanes','side','days','mask','steps']) assert.equal(after[k],before[k],k);
    const header=e=>ss.parse(e.raw).row('observe ');
    assert.deepEqual(header(entries[i]),header(controls[i]));
    assert.equal(after.times.physical_bytes,before.times.physical_bytes);
    assert.equal(after.times.physical_bytes,491994901);
    const expected=owners && Number(original.args.split(' ')[26])!==0?[11,7]:[8,6];
    assert.deepEqual([after.lanes,after.side],expected);
    assert.equal(before.width,owners?48:8);
    assert.equal(after.steps,owners?180000:60000);
    assert.equal(after.commits>before.commits,width<before.width);
    if (width===before.width) assert.equal(after.commits,before.commits);
    const main=ss.parse(entries[i].raw),base=ss.parse(controls[i].raw);
    assert.deepEqual(main.row('reference_bytes '),base.row('reference_bytes '));
    assert.deepEqual(main.row('display_commits='),ss.parse(entries[0].raw).row('display_commits='));
    if (owners) {
      assert.deepEqual(main.row('display_commits='),base.row('display_commits='));
      for (const job of main.all('assignment_mode=')) {
        assert.equal(job.reserved_bytes,'595800580');
        assert.equal(job.block_avx2,base.row('assignment_mode=').block_avx2);
        assert.equal(job.input_lanes,'4');
        assert.ok(!('generation_ms' in job),'unexpected experimental allocation');
      }
    }
    for (const key of ['tick_110','tick_'+after.steps]) assert.ok(+main.row('reference_bytes ')[key]>0);
  }
  return later;
}

function load(root,stem,earlier) {
  const location=path.join(root,'experiments',stem);
  const data=ss.readGroup(location+'.txt');
  const environment=JSON.parse(fs.readFileSync(location+'.json','utf8'));
  const original=ss.readGroup(path.join(root,'raw','candidate-'+earlier+'.sslog'));
  const info=JSON.parse(fs.readFileSync(path.join(root,'environments.json'),'utf8'));
  const {base,dirty,utc,loadPct,freeKiB,...hardware}=info[earlier];
  return {data,original,environment,hardware};
}

function observations(entries) {
  return entries.map(entry=>{
    const checked=temporal.check(entry),data=ss.parse(entry.raw);
    const metrics=report.groupMetrics(data);
    const archive=data.row('reference_bytes ');
    const final=archive['tick_'+checked.steps];
    assert.ok(+final>0 && +archive.tick_110>0);
    const total=metrics.times;
    const duration=total.offline_ms+total.initialize_ms+total.elapsed_s*1000+
      checked.loadMs+checked.auditMs+total.final_state_ms;
    assert.ok(total.offline_ms>0 && total.initialize_ms>0 && total.final_state_ms>0);
    assert.ok(total.advance_cpu_ms>0 && total.finish_seen_ms>0 && total.capture_ms>0);
    assert.ok(duration<=entry.info.wall*1000+2);
    const samples=data.row('paced_commit ');
    const latency=Object.fromEntries(['p50_ms','p95_ms','p99_ms','max_ms'].map(k=>[k,+samples[k]]));
    assert.equal(+samples.n,checked.commits);
    assert.equal(metrics.daysMeasured.length,checked.days);
    const jobs=data.all('assignment_mode=');
    const mean=key=>jobs.reduce((s,j)=>s+ +j[key],0)/jobs.length;
    return {...checked,...metrics,latency,first:metrics.daysMeasured[0].day_wall_ms,finalBytes:final,
      ...(jobs[0]?.generation_ms!=null?{generation:mean('generation_ms'),prefixWait:mean('prefix_wait_ms')}:{})};
  });
}
// A new All run uses a single clean build and no records from the published
// archive. Compare the two 30-day jobs independently for each limiter policy.
function stabilityOf(courses) {
  return [0,1].map(index=>{
    const series=[courses[index],courses[index+2]];
    return {uncapped:!!index,passing:series.reduce((n,r)=>n+r.at2000,0),
      slowest:Math.min(...series.map(r=>r.min)),stable:series.every(r=>r.at2000===30)};
  });
}
const freshGroups=['Flight','FlightInteractive','FlightExtra','Owners','OwnersExtra'];
function compareGroups(input) {
  const {Flight,FlightInteractive,FlightExtra,Owners,OwnersExtra}=input;
  const long=report.displays(Flight,false,515815);
  assert.equal(long.limited.width,48);
  report.interactive({flight:Flight,flightShort:FlightInteractive},'flight',long,515815);
  compare(FlightExtra,FlightInteractive,false,4);
  compare(OwnersExtra,Owners,true,48);
  const flight=observations([...Flight,...FlightInteractive,...FlightExtra]);
  const courses=observations([...Owners,...OwnersExtra]);
  return {flight,courses,stability:stabilityOf(courses)};
}
function fresh(input,env) {
  const records=freshGroups.flatMap(name=>input[name]);
  const revision=report.executions(records);
  report.chronology(records);
  const {hardware,samples}=report.environment(input,env,revision,freshGroups);
  assert.equal(new Set(freshGroups.map(k=>samples[k].utc)).size,freshGroups.length);
  return {revision,binary:records[0].info.binary,hardware,samples,...compareGroups(input),result:'PASS'};
}
function fromDirectory(root) {
  const input={},env={};
  for (const name of freshGroups) {
    const source=path.join(root,name);
    input[name]=ss.readGroup(source);
    env[name]=JSON.parse(fs.readFileSync(path.join(source,'environment.json'),'utf8').replace(/^\uFEFF/,''));
  }
  return fresh(input,env);
}
function verify(root) {
  const four=load(root,'flightextra','flightShort'),allocation=load(root,'ownersextra','owners');
  const full=ss.readGroup(path.join(root,'experiments','prefix-daily.txt'));
  const longFlight=ss.readGroup(path.join(root,'raw','candidate-flight.sslog'));
  const clean=[...four.data,...allocation.data];
  report.chronology([...clean,...full,...four.original,...allocation.original,...longFlight]);
  assert.equal(report.executions([...four.original,...allocation.original,...longFlight]),initial);
  assert.equal(report.executions(clean),version);
  report.displays(longFlight,false,515815);
  repeat(four.data,four.original,four.environment,four.hardware,false,4);
  repeat(allocation.data,allocation.original,allocation.environment,allocation.hardware,true,48);
  experiments.testGraphics(full,30);
  const short=ss.readGroup(path.join(root,'experiments','prefix-graphics.txt'));
  experiments.testGraphics(short);
  report.chronology([...short,...full]);
  assert.equal(full[0].info.binary,short[0].info.binary,'changed experimental binary');
  assert.ok(full[0].info.utc>short.at(-1).info.utc);
  assert.ok(Date.parse(four.data[0].info.utc)>Date.parse(full.at(-1).info.utc));
  assert.ok(Date.parse(allocation.data[0].info.utc)>Date.parse(four.data.at(-1).info.utc));
  assert.notEqual(full[0].info.binary,clean[0].info.binary,'a patched binary cannot count as a confirmation');
  const experiment=observations([full[0],full[3],full[1],full[2]]);
  const reference=ss.parse(allocation.original[0].raw);
  for (const entry of full) {
    const actual=ss.parse(entry.raw);
    for (const key of ['observe ','display_commits=','reference_bytes '])
      assert.deepEqual(actual.row(key),reference.row(key),key+' changed between builds');
  }
  // Group each pair by limiter policy in the printed tables.
  const courses=[...observations(allocation.original),...observations(allocation.data),...experiment];
  const flight=[...observations(longFlight),...observations(four.original),...observations(four.data)];
  for (const [i,r] of courses.entries()) {
    assert.equal(r.uncapped,!!(i%2));
    assert.equal(r.finalBytes,'2362106551');
    assert.equal(r.times.physical_bytes,491994901);
    assert.equal(r.days,30);
    assert.equal(r.workerMeasured.length,30);
    assert.ok(r.committed.n+r.pending===r.times.confirmed);
  }
  const stability=stabilityOf(courses);
  return {flight,courses,stability,result:'PASS'};
}

function format(proof) {
  const {flight,courses,stability}=proof;
  const name=['首测 13','复测 13','补丁 13','补丁 14'];
  const policy=v=>v.uncapped?'不限速':'限速';
  const title=v=>v.owners?name[courses.indexOf(v)>>1]+' '+policy(v):v.width+' 步 '+policy(v);
  const formatNumber=(n,places=2)=>Number(n).toLocaleString('en-US',{minimumFractionDigits:places,maximumFractionDigits:places});
  const fmt=n=>{assert.ok(Number.isFinite(n));return formatNumber(n);};
  const sec=t=>{assert.ok(Number.isFinite(t));return formatNumber(t/1000,3);};
  const pair=(a,b)=>fmt(a)+' / '+fmt(b);
  const form=(header,items,cols)=>[
    '| '+header.join(' | ')+' |',
    '| --- |'+' ---: |'.repeat(header.length-1),
    ...items.map(v=>'| '+[title(v),...cols(v)].join(' | ')+' |')].join('\n');
  const lines=['# 交互窗口与全员分配复测',
    '[主报告](../../TEMPORAL-REPORT.md) · [第一次测量](MEASUREMENTS.md) · [分配算法实验](EXPERIMENTS.md) · [重算脚本](../../../tools/check-temporal-repeats.cjs)',
    '每条记录来自一次独立进程。三千万人、四城、1080p、60 Hz 墙钟发布。限速目标 2,400 步/秒，不限速保留绘制、存读和逐边界参考。原始数据按运行顺序保留，表格把相同配置的两种限速策略放在一起。所有测试都使用本机 Windows x64、i5-14600KF、MSVC Release 和相同电源方案。补丁实验未另采集环境快照。外部负载可能变化。',
    '## 飞行 10 日',
    '原 8/6 路、同一相机策略和种子。48 步和 8 步来自 274cafa，4 步来自集成版 ffd3723。对照 [48 步](raw/candidate-flight.sslog)、[8 步](raw/candidate-flightShort.sslog)，新增 [4 步](experiments/flightextra.txt)及其[环境](experiments/flightextra.json)。每次飞行验证 60,000 个边界。复用帧已包含在绘制数中。回显单位为毫秒，推进 CPU 单位为秒。',
    form(['上限','步/秒','提交数','绘制 / 复用 / 错过','回显 P95 / P99','回显样本','推进 CPU'],flight,v=>[
      fmt(v.rate),formatNumber(v.commits,0),[v.frames,v.reused,v.dropped].join(' / '),
      pair(v.inputP95,v.inputP99),v.times.confirmed,sec(v.times.advance_cpu_ms)]),
    '## 全员分配 30 日',
    '11 路模拟含 7 路乡镇，布局 5。所有组都启用 48 步窗口和等待期间的选择回显。每组重新生成 30 份完整输入，逐日交付 6,000 步并完成核账。每一天都至少 2,000 步/秒才算该轮稳定通过。分配不写回世界。',
    '* [首测 13](raw/candidate-owners.sslog)与[复测 13](experiments/ownersextra.txt)采用同一组参数和相同实现。前者为首次测量的 274cafa，后者为集成版本 ffd3723。可查看[复测环境](experiments/ownersextra.json)。\n* [补丁 13 和 14](experiments/prefix-daily.txt)来自同一份实验程序，基底为 ffd3723，应用 [prefix.patch](experiments/prefix.patch)。13 顺序生成，14 分段生成。执行顺序为限速 13、限速 14、不限速 14、不限速 13。两种策略各做一对长跑，单独列示。它们不计入发布程序的跨轮判定。',
    ...stability.map(r=>'**'+policy(r)+'，未加补丁的两轮** 共有 '+r.passing+'/60 天达标，最慢日 '+fmt(r.slowest)+' 步/秒。'+(r.stable?'两轮都逐日通过。':'未满足两轮逐日通过。')),
    form(['分配','平均 / 最慢日，步/秒','首日 ms','达标日','未达标日序号','等待总计 / 最大 ms'],courses,v=>[
      pair(v.rate,v.min),fmt(v.first),v.at2000+'/30',v.misses.join('、')||'无',pair(v.waitMs,v.worstWaitMs)]),
    '### 每日分配线程与核账',
    '单位为毫秒。前四列为日均，私有核账按发生的 29 次取均值。第 30 天另做终审。工作线程包含准备、求解、许可等待和私有核账。作业 14 的准备阶段截至启动生成线程，生成跨度与求解重叠。不能把两项时长直接相加。每日核对总量、分配摘要与核账结果。另用相同的固定输入做独立逐次申请对照。',
    form(['分配','准备','求解','生成跨度 / 等待前缀','工作线程','私有核账','终审'],courses,v=>[
      fmt(v.constructMs),fmt(v.computeMs),v.generation?pair(v.generation,v.prefixWait):'—',
      fmt(v.workerMs),fmt(v.privateAuditMs/29),fmt(v.finalAuditMs)]),
    '### 选择与后续进度',
    '单位为毫秒。回显可以来自上一份已提交状态。下一份有进度的画面单独计时，观测结束时还未等到的样本记为截尾，不能按零毫秒并入分位数。',
    form(['分配','绘制 / 复用 / 错过','选择 P95 / P99','已确认 / 等待时回显','有进度 P95 / P99','有进度样本 / 截尾','截尾最长'],courses,v=>[
      [v.frames,v.reused,v.dropped].join(' / '),pair(v.inputP95,v.inputP99),
      v.times.confirmed+' / '+v.held,pair(v.committed.p95_ms,v.committed.p99_ms),v.committed.n+' / '+v.pending,
      fmt(v.views.next_pending_max_ms)]),
    '## 提交延迟与存档',
    '单位为毫秒。提交样本为一次引擎调用的实测耗时。限速等待与分配的日界等待都在引擎调用之后，单独计时。存档完成是宿主观察到写入完成的时刻，相对抽取开始计时。它包含后台调度和轮询间隔，可能跨过多次提交。所有组都在 110 抽取，写入 491,994,901 字节并验证 2,373,744,391 个规范字节。',
    form(['组别','提交 P50 / P95','提交 P99 / 最长','抽取 / 提交存档','观察到完成','限速等待'],[...flight,...courses],v=>[
      pair(v.latency.p50_ms,v.latency.p95_ms),pair(v.latency.p99_ms,v.latency.max_ms),
      pair(v.times.capture_ms,v.times.capture_submit_ms),fmt(v.times.finish_seen_ms),fmt(v.times.pacing_ms)]),
    '## 完整进程时间账',
    '下表单位为秒。单路对照独立计算，不进入推进吞吐。发布与等待已在推进内，存档写入和模拟重叠。进程时间还包含启动、清理和测量工具的开销。初始化为显示阶段的初始化。存档在边界 110 捕获，各组都执行排空并读回比较。',
    form(['组别','单路对照','初始化','推进 / 推进 CPU','发布','排空','恢复','验证 / 终态','进程墙钟 / CPU','峰值 MiB'],[...flight,...courses],v=>[
      sec(v.times.offline_ms),sec(v.times.initialize_ms),sec(v.simMs)+' / '+sec(v.times.advance_cpu_ms),
      sec(v.publishMs),sec(v.drainMs),sec(v.loadMs),sec(v.auditMs)+' / '+sec(v.times.final_state_ms),
      pair(v.wall,v.cpu),formatNumber(v.peakMiB,1)]),
    '## 分配逐日吞吐',
    '单位为步/秒，粗体表示低于 2,000。按原始记录中的六位小数判定。',
    '| 日 | '+courses.map(title).join(' | ')+' |\n| ---: |'+' ---: |'.repeat(courses.length)+'\n'+
      Array.from({length:30},(_,i)=>'| '+(i+1)+' | '+courses.map(r=>{
        const hz=r.daysMeasured[i].day_hz;
        return hz<2000?'**'+fmt(hz)+'**':fmt(hz);
      }).join(' | ')+' |').join('\n')];
  return lines.join('\n\n')+'\n';
}

if(require.main===module && process.argv[2]==='--fresh') {
  assert.ok(process.argv.length===4,'expected --fresh <new All results directory>');
  console.log(JSON.stringify(fromDirectory(process.argv[3])));
} else if(require.main===module) {
  const option=process.argv[2]||'--check';
  assert.ok(['--check','--json','--emit'].includes(option),'expected --check, --json or --emit');
  const root=path.resolve(process.argv[3]||path.resolve(__dirname,'../docs/benchmarks/Temporal'));
  const proof=verify(root);
  if (option==='--json') console.log(JSON.stringify(proof));
  else {
    const out=path.join(root,'CONFIRMATION.md'),page=format(proof);
    if (option==='--emit') fs.writeFileSync(out,page,{flag:'wx'});
    else assert.equal(fs.readFileSync(out,'utf8').replace(/\r/g,''),page,'recomputed tables differ');
    console.log(JSON.stringify({stability:proof.stability,result:proof.result}));
  }
}
module.exports={load,repeat,verify,format,compareGroups,fresh,fromDirectory};
