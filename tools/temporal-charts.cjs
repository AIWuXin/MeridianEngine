#!/usr/bin/env node
'use strict';
// This renderer takes only raw measurement sources. A saved JSON summary
// or a plotted line cannot be passed back in as evidence for a verdict.
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const {report}=require('./temporal-report.cjs');
const f=(n,d=2)=>{
  assert.ok(typeof n==='number' && Number.isFinite(n),'missing value for rendering');
  return n.toFixed(d);
};
const colors=['#546578','#cc562c','#007a71','#4a49af','#82530b','#913367','#0065a4','#60456a','#09763f','#994417'];
const label=(v,n=0)=>f(v,n).replace(/\B(?=(\d{3})+(?!\d))/g,',');
const lanes=r=>r.lanes+'/'+r.side+(r.pinned?' 逐路':r.classes?' 核类型':'');
const yearly=r=>[['v0.4.0 · 8/6',r.original],['v0.5.0 · 8/6',r.fixed],
  ...[r,r.reserve,r.pinned,r.classes].filter(Boolean).flatMap(g=>g.years.map((v,i)=>['v0.5.0 · '+lanes(v)+' · 第 '+(i+1)+' 次',v]))];
const daily=r=>[['v0.4.0 · 限速',r.tagOwners],
  ...[r.owners,r.ownersShort].filter(Boolean).flatMap(({limited,uncapped})=>[
    ['v0.5.0 · '+limited.width+' 步限速',limited],['v0.5.0 · '+uncapped.width+' 步不限速',uncapped]])];
function plot(r,owners) {
  const series=(owners?daily(r):yearly(r)).map(([name,s],i)=>({
    name,points:owners?s.daysMeasured.map(x=>x.day_hz):s.windows,color:colors[i%colors.length]
  }));
  const title=owners?'每日全员分配与离屏绘制':'360 个模拟日的连续推进';
  const desc=owners?'每天重新构造一亿两千万份志愿，含图形、后台存档和分配交付。':
    '无画面，连续 30 日为一窗。图例列出总路数和乡镇路数。';
  const v=['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1060 HEIGHT" width="1060" height="HEIGHT" role="img" aria-labelledby="title desc">',
    '<title id="title">'+title+'</title><desc id="desc">'+desc+'完整数值见 MEASUREMENTS.md。</desc>',
    '<rect width="1060" height="HEIGHT" rx="16" fill="#f6f8fb"/>',
    '<g fill="#172d3b" font-family="Segoe UI,Microsoft YaHei,sans-serif" font-size="16">'];
  const txt=(x,y,str,attr='')=>v.push('<text x="'+x+'" y="'+y+'" '+attr+'>'+str+'</text>');
  const line=(x,y,x2,y2,stroke,attr='')=>v.push('<path d="M'+x+' '+y+' L'+x2+' '+y2+'" fill="none" stroke="'+stroke+'" '+attr+'/>');
  txt(36,47,title,'font-size="26" font-weight="700"');
  txt(1024,46,'MERIDIAN　/　30,000,000 人','font-size="15" text-anchor="end" fill="#435767"');
  txt(36,81,desc,'fill="#435767"');
  const n=owners?30:12,step=owners?500:5000,goal=owners?2000:10000;
  const ceiling=Math.max(owners?3000:20000,Math.ceil(Math.max(...series.flatMap(s=>s.points))*1.02/step)*step);
  const top=126+Math.ceil(series.length/3)*30,bottom=top+300;
  const xx=i=>+(99+904*i/(n-1)).toFixed(2),yy=h=>+(bottom-300*h/ceiling).toFixed(2);
  for (let k=0;k<=ceiling;k+=step) {
    const y=yy(k);
    line(86,y,1015,y,k===goal?'#4c776c':'#cdd9df',k===goal?'stroke-width="1.5" stroke-dasharray="5 5"':'');
    txt(77,y+5,label(k),'text-anchor="end" fill="#475b6d"');
  }
  txt(36,top-20,'步/秒','font-size="14" fill="#475b6d"');
  for (let i=0;i<n;++i) {
    const x=xx(i);
    line(x,bottom,x,bottom+6,'#8b9aa0');
    if (!owners || i===0 || (i+1)%5===0) txt(x,bottom+28,(i+1)*(owners?1:30),'text-anchor="middle"');
  }
  txt(553,bottom+62,owners?'模拟日':'窗口结束日','text-anchor="middle" fill="#475b6d"');
  series.forEach(({name,points,color},j)=>{
    assert.equal(points.length,n);
    const px=42+(j%3)*334,py=110+Math.floor(j/3)*30;
    const dash=j===0?'stroke-dasharray="6 4"':j%4===3?'stroke-dasharray="10 3"':'';
    line(px,py,px+24,py,color,'stroke-width="3" '+dash);
    txt(px+34,py+5,name,'font-size="16" fill="'+color+'" font-weight="600"');
    v.push('<polyline fill="none" stroke="'+color+'" stroke-width="2.5" '+dash+
      ' points="'+points.map((h,i)=>xx(i)+','+yy(h)).join(' ')+'"/>');
    points.forEach((h,i)=>{
      const x=xx(i),y=yy(h);
      const shape=j%2?'<rect x="-4" y="-4" width="8" height="8" rx="1"':'<circle r="4.5"';
      v.push(shape+' transform="translate('+x+' '+y+')" stroke="'+color+'" stroke-width="2" fill="'+
        (j===2?color:'#fff')+'"><title>'+name+' · 第 '+(i+1)*(owners?1:30)+' 日 · '+f(h)+' 步/秒</title></'+
        (j%2?'rect':'circle')+'>');
    });
  });
  v.push('</g></svg>');
  return v.join('\n').replaceAll('HEIGHT',String(bottom+86))+'\n';
}
const table=(header,rows)=>{
  const row=fields=>{
    assert.equal(fields.length,header.length);
    assert.ok(fields.every(x=>x!=null),'missing table field');
    return '| '+fields.join(' | ')+' |';
  };
  return [row(header),row(header.map(()=> '---')), ...rows.map(row)].join('\n');
};
const rates=xs=>xs.map(x=>f(x));
const seconds=x=>f(x/1000,3);
const avg=(data,name)=>data.reduce((sum,r)=>sum+r[name],0)/data.length;
const percent=n=>f(100*n,3)+'%';
const targets=(r)=>r.tiers.map(t=>[lanes(r.years[0]),t.target,t.average?'达到':'未达到',t.misses.length,
  t.sustained?'通过':'未通过',f(t.requiredSpeedup,3)+'×']);
function measures(r) {
  const year=yearly(r),owners=daily(r),{pairs,controls}=r;
  const configs=[r,r.reserve,r.pinned,r.classes].filter(Boolean);
  const omissions={0:'完整组合',1:'连续页',2:'周期交付',4:'枢纽索引',128:'活动边位集',512:'到达流',
    2048:'到达位集',4096:'有序前缀',32768:'提前借用',65536:'小组汇入',131072:'成员索引',
    262144:'方向表批量绑定',33792:'全部借用',34368:'主组并行与依赖项',344064:'合并行程与绑定'};
  const screens=[['原飞行',r.tagFlight],
    ...[r.flight,r.flightShort].filter(Boolean).flatMap(({limited,uncapped})=>[
      ['飞行 '+limited.width+' 步限速',limited],['飞行 '+uncapped.width+' 步不限速',uncapped]]),
    ...owners.map(([n,v])=>['分配 '+n,v])];
  const groups=[['原标签',pairs.v040],['关闭',pairs.off],['窗口',pairs.candidate]];
  const words=['# v0.5.0 逐窗、逐日和进程时间账',
    '[验收结论](../../TEMPORAL-REPORT.md) · [复现说明](README.md) · [完整数值](summary.json) · [原始记录清单](manifest.json)',
    '本表由 tools/temporal-charts.cjs 从原始日志重算。原始候选提交为 '+r.revision+'。'+
    (r.pinned?'逐路绑定采用宿主提交 '+r.pinned.revision+'。':'')+
    (r.classes?'乡镇按核类型分组采用宿主提交 '+r.classes.revision+'。':'')+
    '不同布局独立判档。'+
    '表内小数仅用于显示，判定采用未舍入值。路数均写成总路数/乡镇路数。',
    '## 同机交替短测',
    '每次 1 个模拟日，8/6，Grain 8，原有标志 37。奇数轮按表中顺序运行，偶数轮反向。吞吐单位为步/秒。',
    table(['配置',...pairs.v040.hz.map((_,i)=>'第 '+(i+1)+' 轮'),'中位','最小','最大'],
      groups.map(([name,row])=>[name,...rates(row.hz),...rates([row.median,row.low,row.high])])),
    '窗口 / 原标签为 '+f(pairs.ratio,3)+'×，关闭 / 原标签为 '+f(pairs.oldRatio,3)+'×。'+
      (pairs.investigate?'关闭路径触及 5% 调查线，详见验收结论。':'关闭路径未触及 5% 调查线。'),
    '补测保持原标签和关闭路径两方交替。合计每方 '+controls.off.count+' 次，原标签中位 '+f(controls.v040.median)+
      '，关闭路径中位 '+f(controls.off.median)+' 步/秒，比值 '+f(controls.ratio,3)+'×。'+
      (controls.investigate?'触及 5% 调查线。':'未触及 5% 调查线。'),
    table(['补测',...controls.controls.v040.hz.map((_,i)=>'第 '+(i+1)+' 轮'),'中位','最小','最大'],
      [['原标签',controls.controls.v040],['关闭',controls.controls.off]].map(([name,row])=>[name,...rates(row.hz),...rates([row.median,row.low,row.high])])),
    '## 持续吞吐',
    '每次 216 万逻辑步。固定 8/6 仅作单次对照。各布局独立判定，每次平均和每次全部连续窗口都须达标。所需倍数以该布局最慢值为基准。'+
      configs.map(c=>lanes(c.years[0])+' 共 '+c.years.length+' 次，最低 '+f(c.floor)+' 步/秒。').join(''),
    table(['布局','目标步/秒','每次平均','不足窗口数','持续判定','至少还需'],configs.flatMap(targets)),
    '![360 日每 30 日窗口](year.svg)',
    table(['结束日',...year.map(([name])=>name)],
      [...Array.from({length:12},(_,i)=>[30*(i+1),...year.map(([,s])=>f(s.windows[i]))]),
       ...[['平均','hz'],['最慢','worst']].map(([label,key])=>[label,...year.map(([,s])=>f(s[key]))])]),
    '## 单项开关',
    '每次运行 10 日，不含同步存档。第一轮按下表顺序，第二轮逆序。第二列是实际启用掩码。比值为移除功能后的中位吞吐除以完整组合中位吞吐。大于 1 说明这两次短测关闭更快。连带移除依赖项时不能拆分收益。此表不用来判定持续档位。',
    table(['移除项','掩码','第 1 轮','第 2 轮','中位步/秒','比值'],
      r.ablation.map(d=>[omissions[d.omitted],d.mask,...rates(d.hz),f(d.median),f(d.ratio,3)])),
    '## 无画面时间账',
    '下表单位为秒，峰值为 MiB。推进含必需的等待和提交。同步检查点单列在推进之外，含写出、重建、挂接和核对。CPU 为进程累计，不能与墙钟相加。',
    table(['运行','初始化','推进','推进 CPU','检查点','保存','读回','终审','程序内','进程墙钟','进程 CPU','峰值'],
      year.map(([name,s])=>[name,...['initialize_ms','advance_wall_ms','advance_cpu_ms','checkpoint_excluded_ms',
        'save_ms','load_ms','audit_ms','program_ms'].map(k=>seconds(s.time[k])),f(s.wall,3),f(s.cpu,3),f(s.peakMiB,1)])),
    '下表为候选版实测批次分布。单步提交也算一批。均摊成本使用全部推进时间。事件包括放行、到达和工序完工。',
    table(['运行','倍速','均摊 μs/步','批次','单步提交','双组汇合','回退占比','P50 ms','P95 ms','P99 ms','最长 ms','百万事件/秒'],
      year.slice(1).map(([name,s])=>[name,f(s.hz/20),f(s.us),s.batches,s.singles,s.joins,percent(s.fallbackFraction),
        ...[s.p50,s.p95,s.p99,s.max].map(v=>f(v,3)),f(s.events/1e6)])),
    '分区跨度与系统阶段可能重叠。尾段从主组完成算起，含帮助另一组工作的时间。以下按逻辑步均摊 μs，宿主列包含统计与调度外围开销。',
    table(['运行','主组','乡镇','尾段','收尾','输入','名册','城市','区域','工坊','宿主'],
      year.slice(1).map(([name,s])=>[name,...['primary','town','tail_wait','finish','input','people','city','region','jobs']
        .map(k=>f(s.phase[k]*1000/s.steps,3)),f(s.time.host_ms*1000/s.steps,3)])),
    '下面保留每窗执行进程占用和其他任务占整机时间的估计。CPU 和总容量以秒计，机器采样含同窗检查点。其他占比由系统忙时扣除本进程得出，不等于某个外部程序的占用。',
    table(['运行','结束日','推进秒','推进 CPU','提交','总容量','系统忙','进程 CPU','其他占比'],
      year.slice(1).flatMap(([name,s])=>s.host.map((h,i)=>[name,(i+1)*30,seconds(h.wall_ms),seconds(h.cpu_ms),h.commits,
        seconds(h.capacity_ms),seconds(h.busy_incl_save_ms),seconds(h.process_incl_save_ms),f(h.other_pct,2)+'%']))),
    '## 1080p 离屏与存档',
    '各组均使用 60 Hz 墙钟。飞行 10 日，分配 30 日。飞行的步数标签是单次请求上限。限速目标 2,400 步/秒。计划帧由墙钟生成，发布为模拟侧快照，复用为渲染侧重复绘制。间隔列表示最长未见新内容的时间。回显为真实绘制探针。',
    table(['组别','路数','宽度','提交','步/秒','含排空','计划帧','发布','新帧','复用','丢帧','最长间隔 ms','回显 P95 ms','回显 P99 ms'],
      screens.map(([name,s])=>[name,lanes(s),s.width,s.commits,f(s.rate),f(s.times.with_save_drain_hz),s.times.frame_slots,s.times.published,
        s.refreshed,s.reused,s.dropped,f(s.times.longest_gap_ms),f(s.inputP95),f(s.inputP99)])),
    '图形时间账以秒计，峰值为 MiB。推进包括限速、模拟、发布和提交。后台存档从请求到可见完成之间与推进重叠。排空是推进结束后的增量。完整进程还包括独立离线运行、恢复、最终状态和回放检查。原版未分别记录的项以横线标记。',
    table(['组别','离线','初始化','推进','推进 CPU','限速','发布','存档可见','排空','恢复','核验','终态','进程墙钟','进程 CPU','峰值'],
      screens.map(([name,s])=>[name,...[s.times.offline_ms,s.times.initialize_ms,s.simMs,s.times.advance_cpu_ms,
        s.times.pacing_ms,s.publishMs,s.times.finish_seen_ms,s.drainMs,s.loadMs,s.auditMs,s.times.final_state_ms]
        .map(x=>x==null?'—':seconds(x)),f(s.wall,3),f(s.cpu,3),f(s.peakMiB,1)])),
    '下表区分确认选择和首次显示随后提交的世界。窗口边界尚未交付时可以用上一次完整投影处理选择。未观察到后继帧的样本单列，不按零延迟计入分位数。',
    table(['组别','探针','已回显','待回显','等待中回显','新提交样本','待新提交','未完成最长 ms','新提交 P95 ms','新提交 P99 ms','新提交最大 ms'],
      screens.map(([name,s])=>[name,s.times.issued,s.times.confirmed,s.times.pending,s.held??'—',s.committed?.n??'—',s.pending??'—',
        s.views?f(s.views.next_pending_max_ms):'—',...['p95_ms','p99_ms','max_ms'].map(k=>s.committed?f(s.committed[k]):'—')])),
    '## 分配专项',
    '每日重新构造 120,000,000 个志愿。每次求解核对 61,677,836 次申请和 20,827,595 次挤出，分配结果不写入城市。目标为 30 天每天都达到 2,000 步/秒。',
    '![全员分配逐日吞吐](daily.svg)',
    table(['组别','平均步/秒','最慢日','达到 2000','不足日期','日界等待合计 s','最大等待 ms','终审 ms'],
      owners.map(([name,s])=>[name,f(s.rate),f(s.min),s.at2000+'/30',s.misses.join('、')||'无',seconds(s.waitMs),
        f(s.worstWaitMs),f(s.finalAuditMs)])),
    '单位为 ms，构造、求解和中间核账都在工作线程墙钟内，交付等待与剩余后台工作重叠。最后一天单列终审。下面的平均包含全部 30 天。',
    table(['组别','构造','求解','许可与额外工作','工作者核账','工作线程','日界等待','交付核账','释放'],
      owners.map(([name,s])=>[name,...['setup_ms','compute_ms','permit_and_overhead_ms','worker_audit_ms','worker_ms',
        'commit_ms','intermediate_audit_ms','release_ms'].map(k=>f(avg(s.workerMeasured,k),3))])),
    table(['日',...owners.flatMap(([name])=>[name+' 步/秒','等待 ms'])],
      Array.from({length:30},(_,i)=>[i+1,...owners.flatMap(([,s])=>[f(s.daysMeasured[i].day_hz),f(s.workerMeasured[i].commit_ms)])]))];
  for (const [name,s] of screens.filter(([,v])=>v.mask)) {
    const sub=name.replace(' · ',' ');
    const hasJobs=!!s.workerMeasured.length;
    const makeHeader=['日','步/秒','整日 ms','引擎 ms','发布 ms'];
    if (hasJobs) makeHeader.push('构造 ms','求解 ms','核账 ms','工作线程 ms','日界等待 ms');
    words.push('### '+sub+' 逐日数据',table(makeHeader,s.daysMeasured.map((d,i)=>{
      const row=[i+1,...rates([d.day_hz,d.day_wall_ms,d.day_engine_ms,d.day_publication_ms])];
      if (hasJobs) row.push(...['setup_ms','compute_ms','worker_audit_ms','worker_ms','commit_ms']
        .map(k=>f(s.workerMeasured[i][k])));
      return row;
    })));
  }
  return words.join('\n\n')+'\n';
}
function outputs(folder) {
  const summary=report(path.join(folder,'manifest.json'));
  return {
    'summary.json':JSON.stringify(summary,null,2)+'\n',
    'MEASUREMENTS.md':measures(summary),
    'year.svg':plot(summary,false),
    'daily.svg':plot(summary,true)
  };
}
function publish(folder,destination) {
  const files=outputs(folder);
  if (destination) {
    fs.mkdirSync(destination,{recursive:true});
    for (const file in files)
      assert.ok(!fs.existsSync(path.join(destination,file)),'refusing to replace '+file);
  }
  for (const [file,value] of Object.entries(files)) {
    if (destination) fs.writeFileSync(path.join(destination,file),value,{flag:'wx'});
    else assert.equal(fs.readFileSync(path.join(folder,file),'utf8').replace(/\r\n/g,'\n'),value,'stale '+file);
  }
  return files;
}
if (require.main===module) {
  const [mode,folder,destination,...rest]=process.argv.slice(2);
  assert.ok(folder && !rest.length && (mode==='--check' && !destination || mode==='--emit' && destination),
    'node tools/temporal-charts.cjs --check folder | --emit folder destination');
  const files=publish(folder,destination);
  console.log('temporal_artifacts='+Object.keys(files).length+' mode='+mode+' result=PASS');
}
// Embed only displayed numbers in the offline viewer, after checking the
// source trials. Keep the static SVG and interactive rows in the same order.
function series(summary) {
  const groups=[yearly(summary),daily(summary)];
  return groups.map((list,i)=>list.map(([name,row])=>{
    const rates=i?row.daysMeasured.map(v=>v.day_hz):row.windows;
    const waits=i?row.workerMeasured.map(v=>v.commit_ms):null;
    const mean=i?row.rate:row.hz;
    assert.equal(rates.length,i?30:12);
    if (waits) {
      assert.equal(waits.length,rates.length);
      assert.ok(waits.every(x=>Number.isFinite(x) && x>=0));
    }
    assert.ok([mean,...rates].every(x=>Number.isFinite(x) && x>0));
    return {name,mean,rates,waits};
  }));
}
module.exports={plot,measures,publish,outputs,series};
