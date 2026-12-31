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
const label=(v,n=0)=>f(v,n).replace(/\B(?=(\d{3})+(?!\d))/g,',');
const lanes=r=>r.lanes+'/'+r.side+(r.pinned?' 逐路':r.classes?' 核类型':'');
const yearly=r=>[['v0.4.0 · 8/6',r.original],['v0.5.0 · 8/6',r.fixed],
  ...[r,r.reserve,r.pinned,r.classes].filter(Boolean).flatMap(g=>g.years.map((v,i)=>['v0.5.0 · '+lanes(v)+' · 第 '+(i+1)+' 次',v,i+1]))];
const daily=r=>[['v0.4.0 · 限速',r.tagOwners],
  ...[r.owners,r.ownersShort].filter(Boolean).flatMap(({limited,uncapped})=>[
    ['v0.5.0 · '+limited.width+' 步限速',limited],['v0.5.0 · '+uncapped.width+' 步不限速',uncapped]])];
function plot(r,owners) {
  const series=(owners?daily(r):yearly(r)).map(([name,s,run],i)=>{
    const rates=owners?s.daysMeasured.map(x=>x.day_hz):s.windows;
    assert.equal(rates.length,owners?30:12);
    assert.ok(rates.every(n=>Number.isFinite(n) && n>0));
    const short=owners?(i?name.replace('v0.5.0 · ',''):'0.4.0 · 限速'):
      i===0?'0.4.0 · 8/6':i===1?'0.5.0 · 8/6':
      (s.pinned?'逐路':s.classes?'核类型':s.physical?'分组':'常规')+' '+s.lanes+'/'+s.side+' · '+run;
    const min=Math.min(...rates);
    return {name,short,rates,mean:owners?s.rate:s.hz,min,index:rates.indexOf(min),count:rates.filter(h=>h>=(owners?2000:10000)).length};
  });
  const title=owners?'每日全员分配与离屏绘制':'连续 360 日的推进速度';
  const desc=owners?'三千万人，每天重建 1.2 亿份志愿。各行共用相同纵轴，虚线表示每日目标。':
    '三千万人，无画面。每格连续 30 日，按结束日排列。路数为总路数 / 乡镇路数。';
  const width=1280,height=owners?184+series.length*108:224+series.length*46;
  const v=['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 '+width+' '+height+'" width="'+width+'" height="'+height+'" role="img" aria-labelledby="title desc">',
    '<title id="title">'+title+'</title><desc id="desc">'+desc+'完整数值见 MEASUREMENTS.md。</desc>',
    '<rect width="'+width+'" height="'+height+'" rx="18" fill="#f6f8fb"/>',
    '<g fill="#172d3b" font-family="Segoe UI,Microsoft YaHei,sans-serif" font-size="17" style="font-variant-numeric:tabular-nums">'];
  const txt=(x,y,str,attrs='')=>v.push('<text x="'+x+'" y="'+y+'" '+attrs+'>'+str+'</text>');
  const line=(x,y,x2,y2,color,style='')=>v.push('<path d="M'+x+' '+y+' L'+x2+' '+y2+'" fill="none" stroke="'+color+'" '+style+'/>');
  const box=(x,y,w,h,fill,stroke='none')=>v.push('<rect x="'+x+'" y="'+y+'" width="'+w+'" height="'+h+'" rx="5" fill="'+fill+'" stroke="'+stroke+'" stroke-width="2.5"/>');
  const middle='text-anchor="middle"',muted='fill="#455d6c"',strong='font-weight="700"';
  txt(32,45,title,'font-size="29" '+strong);
  txt(1248,43,'MERIDIAN　/　步/秒','font-size="16" text-anchor="end" '+muted);
  txt(32,79,desc,muted);
  const heads=(top,left,right)=>{
    txt(32,top,left,muted);
    ['平均','最慢',right].forEach((s,i)=>txt(1054+80*i,top,s,middle+' '+muted));
  };
  const summary=(s,y,n)=>{
    txt(1054,y,label(s.mean),middle+' '+strong);
    txt(1134,y,label(s.min),middle+' '+strong);
    txt(1214,y,s.count+'/'+n,middle+' '+strong+' fill="'+(s.count===n?'#10604d':'#914510')+'"');
  };
  if (!owners) {
    const colors=['#e3e9ef','#fbe2c8','#c8eadc','#10604d'];
    const ink=['#3a5165','#80390d','#0a5947','#ffffff'];
    ['低于 5,000','5,000 档','10,000 档','20,000 档'].forEach((name,i)=>{
      const x=32+i*211;
      box(x,102,23,18,colors[i]);
      txt(x+33,117,name,muted);
    });
    box(884,102,23,18,'none','#243e54');
    txt(917,117,'本轮最低',muted);
    heads(157,'布局 · 轮次','过万窗');
    for (let i=0;i<12;++i) txt(227+i*68,157,(i+1)*30+' 日',middle+' '+muted);
    for (const [i,s] of series.entries()) {
      const y=172+i*46;
      txt(32,y+25,s.short,strong);
      summary(s,y+25,12);
      for (const [j,h] of s.rates.entries()) {
        const x=195+68*j,level=Number(h>=5000)+Number(h>=10000)+Number(h>=20000);
        v.push('<g><title>'+s.name+' · 第 '+(j*30+1)+'–'+(j*30+30)+' 日 · '+label(h,2)+' 步/秒</title>');
        box(x,y,64,38,colors[level],h===s.min?'#243e54':'none');
        txt(x+32,y+25,f(h,0),middle+' font-weight="600" fill="'+ink[level]+'"');
        v.push('</g>');
      }
    }
    txt(32,height-22,'数字四舍五入，颜色与达标窗数按未舍入值计算。持续通过还要求同一布局至少两轮，每轮平均与每一窗都达标。',muted);
  } else {
    const all=series.flatMap(s=>s.rates);
    const floor=Math.min(1500,Math.floor(Math.min(...all)/500)*500);
    const ceiling=Math.max(3000,Math.ceil(Math.max(...all)/500)*500);
    const x=i=>+(232+i*748/29).toFixed(2);
    heads(117,'配置 · 目标 2,000','达标日');
    for (const day of [1,5,10,15,20,25,30]) txt(x(day-1),117,day+' 日',middle+' '+muted);
    for (const [i,s] of series.entries()) {
      const top=138+108*i,mid=top+40,color=i===0?'#526c82':i%2?'#1d6585':'#087363';
      const y=h=>+(top+80*(ceiling-h)/(ceiling-floor)).toFixed(2);
      txt(32,mid+6,s.short,strong);
      summary(s,mid+6,30);
      for (const h of [floor,2000,ceiling]) {
        const ref=h===2000;
        line(220,y(h),994,y(h),ref?'#b36434':'#cbd7df',ref?'stroke-dasharray="5 5" stroke-width="1.5"':'');
        txt(210,y(h)+5,f(h,0),'font-size="14" text-anchor="end" fill="'+(ref?'#914510':'#526574')+'"');
      }
      v.push('<polyline fill="none" stroke="'+color+'" stroke-width="2.5" points="'+s.rates.map((h,j)=>x(j)+','+y(h)).join(' ')+'"/>');
      for (const [j,h] of s.rates.entries()) {
        v.push('<circle cx="'+x(j)+'" cy="'+y(h)+'" r="'+(j===s.index?5.8:3.5)+'" fill="'+
          (h<2000?'#b44e1a':color)+'" stroke="#fff" stroke-width="1.3"><title>'+s.name+' · 第 '+(j+1)+
          ' 日 · '+label(h,2)+' 步/秒</title></circle>');
      }
    }
    txt(32,height-22,'橙色点表示未达标，大点标记本轮最慢日。限速目标为 2,400 步/秒。每日成绩包含提交前的等待，名额结果只用于核账。',muted);
  }
  v.push('</g></svg>');
  return v.join('\n')+'\n';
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
