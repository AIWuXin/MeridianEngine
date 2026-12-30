'use strict';
// Derive the tables in docs/benchmarks/SS from the recorded measurements.
// Use real, unrounded values for comparisons. Round only when printing.
const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const {parse,checkGroup,readGroup}=require('./check-ss.cjs');
const base=path.join(__dirname,'../docs/benchmarks/SS');
const load=name=>{
  const entries=readGroup(path.join(base,'raw',name+'.sslog'));
  checkGroup(entries,name);
  return entries.map(({raw,info})=>{
    const p=parse(raw),a=p.row('advance_steps='),s=p.row('all_ticks ');
    return {...p,info,name:info.name,lanes:+p.last.lanes,town:+p.last.town_lanes||0,flags:+p.last.flags||0,
      mean:+a.pure_step_ms*1000/+a.advance_steps,hz:+a.advance_steps_per_s,
      p99:1000*+s.p99_ms,peak:+p.last.peak_working_set_bytes/1048576};
  });
};
const median=xs=>{
  assert.ok(xs.length && xs.every(Number.isFinite));
  const y=[...xs].sort((a,b)=>a-b);
  return (y[Math.floor((y.length-1)/2)]+y[Math.floor(y.length/2)])/2;
};
const num=(v,k=2)=>{assert.ok(v!=='' && v!=null && Number.isFinite(+v),'missing measurement '+v);return (+v).toFixed(k);};
const spread=(a,k=1)=>num(median(a),k)+' ['+num(Math.min(...a),k)+'–'+num(Math.max(...a),k)+']';
const link=name=>'['+name+'](raw/'+name+'.sslog)';
const label=x=>x.lanes+' / '+x.town;
const unroll=xs=>xs.map(x=>num(x.hz,1)).join(' · ');
const output=[];
const line=s=>output.push(s||'');
function table(header,rows) {
  const columns=header.split('|');
  assert.ok(rows.length>0);
  line('| '+columns.join(' | ')+' |');
  line('| '+columns.map(()=>'---').join(' | ')+' |');
  for (const r of rows) {
    assert.equal(r.length,columns.length);
    line('| '+r.join(' | ')+' |');
  }
  line();
}
function paired() {
  line('## 交替实验');
  line();
  line('每组每个配置五次，顺序逐轮反转。tail 组每次 5 天，其余各 1 天。表内为中位数和全范围，最后一列依次为第 1 到 5 轮，包含慢样本。胜次按同轮推进墙钟和该组第一行比较。总路数包含乡镇支路。local 表示仅乡镇，global 表示完整联动。峰值取五次最大工作集。');
  line();
  const rows=[];
  for (const g of ['pair4','pair8','tail','wheel-local','wheel-global','jobs-global','queues-local','queues-global',
    'plans-local','plans-global','layout-local','layout-global']) {
    const group=load(g).filter(x=>!x.name.startsWith('profile'));
    const methods=new Set(group.map(x=>x.name.replace(/-\d+$/,'')));
    let reference;
    for (const method of methods) {
      const runs=group.filter(x=>x.name.startsWith(method+'-'));
      assert.deepEqual(runs.map(x=>x.name),[1,2,3,4,5].map(i=>method+'-'+i));
      const wins=reference?runs.filter((x,i)=>x.hz>reference[i].hz).length+'/5':'—';
      reference??=runs;
      rows.push([link(g),method==='ref'?'原版':runs[0].flags,label(runs[0]),spread(runs.map(x=>x.hz)),
        spread(runs.map(x=>x.mean)),spread(runs.map(x=>x.p99)),num(Math.max(...runs.map(x=>x.peak)),0),wins,unroll(runs)]);
    }
  }
  table('组|flags|总 / 乡|步/秒|均值 μs|P99 μs|峰 MiB|胜次|各轮步/秒',rows);
}

function scaling() {
  line('## 调度伸缩和阶段分解');
  line();
  const scale=load('control-scaling'),local=scale.filter(x=>x.info.program==='settlements');
  line('[粒度筛选](raw/control-scaling.sslog)开启了分块计时，单位为 μs/步。末两列取粒度 12 的样本。空闲按派发墙钟乘路数减所有块的累计耗时估计，包含同步和排队。');
  line();
  table('路数|粒度 4|8|12|24|48|粒度 12 空闲路时之和 μs|粒度 12 推进 CPU / 墙钟 s',
    [1,4,6,8,10,12,14].map(n=>{
      const r=local.filter(x=>x.lanes===n);
      const ref=r.find(x=>+x.last.grain===12).last;
      return [n,...[4,8,12,24,48].map(g=>num(r.find(x=>+x.last.grain===g).mean,1)),
        num(ref.idle_lane_sum_us,1),num(ref.advance_cpu_ms/1000)+' / '+num(ref.advance_wall_ms/1000)];
    }));
  line('使用原有阶段顺序与通用路径的联动单日筛选，乡镇粒度 12。按同一构建逐个改变总路数。');
  line();
  table('总路数|推进步/秒|推进 CPU s|推进 s|每步 μs|P99 μs|峰 MiB',
    scale.filter(x=>x.info.program==='combined').map(x=>[x.lanes,num(x.hz,1),num(x.last.advance_cpu_ms/1000,3),
      num(x.last.advance_wall_ms/1000,3),num(x.mean,1),num(x.p99,1),num(x.peak,1)]));
  const stages=[];
  for (const name of ['wheel-local','queues-local']) {
    for (const x of load(name).filter(x=>x.name.startsWith('profile'))) {
      const l=x.last;
      stages.push([link(name),x.flags,...['pop_sort_us','buffers_us','cow_prepare_us','worker_wall_us',
        'merge_us','rebook_us','enter_sum_us','retire_sum_us','idle_lane_sum_us'].map(k=>num(l[k]))]);
    }
  }
  line('乡镇分解为每步均值。入场与离场是各工作块的路时之和，已包含在工作阶段内。分解计时与上表不带分解的五轮吞吐分开。');
  line();
  table('组|flags|取出和排序|缓冲|写时复制准备|工作墙钟|归并|续约|入场合计|离场合计|空闲路时之和',stages);

  const split=load('split'),tune=load('tune');
  line('原始联动的单日伸缩来自 '+link('control-scaling')+'。改变并行结构后，'+link('split')+' 用单日比较仅开时间轮与额外重叠区域、工坊。'+link('tune')+' 为最终候选组合的五日实测。每一列按推进墙钟计算，横杠代表没测该组合。');
  line();
  table('总 / 乡|原始单日步/秒|1 单日步/秒|3 单日步/秒|37 五日步/秒|37 均值 μs|37 P99 μs|37 推进 CPU / 墙钟 s|37 峰 MiB',tune.map(x=>{
    const y=split.filter(v=>label(v)===label(x));
    const old=scale.find(v=>v.info.program==='combined' && label(v)===label(x));
    return [label(x),old?num(old.hz,1):'—',...[1,3].map(f=>num(y.find(v=>v.flags===f).hz,1)),
      num(x.hz,1),num(x.mean,1),num(x.p99,1),
      num(x.last.advance_cpu_ms/1000)+' / '+num(x.last.advance_wall_ms/1000),num(x.peak,0)];
  }));
}
function workloads() {
  line('## 生产与次日名额竞争');
  line();
  const [production]=load('jobs-local'),d=production.all('variant=');
  line(link('jobs-local')+' 含事件复制。每行汇总五日，每日完成 750 万张工单。按步内是否有到岗处理划分两段，保留两个阶段的实际费用。');
  line();
  table('工序变体|每步 μs|无到岗半日 μs|有到岗半日 μs|五日累计完工|五日变速',
    ['通用','周期','通用与有序检查','周期与有序检查'].map((name,i)=>{
      const rows=d.filter(v=>+v.variant===i);
      return [name,...['all_orders ','fixed_only ','with_attendance '].map(k=>
        spread(production.all(k).filter((_,j)=>+d[j].variant===i).map(x=>1000*x.mean_ms))),
        rows.at(-1).completions,rows.at(-1).rate_changes];
    }));
  const plans=[];
  for (const name of ['offers','seats','vector','leaders']) {
    const data=load(name).filter(x=>+x.last.method!==2);
    const key=name==='offers'?'method':'order';
    for (const id of new Set(data.map(x=>x.last[key]))) {
      const runs=data.filter(x=>x.last[key]===id);
      assert.equal(runs.length,5);
      const type=key==='order'?['紧凑堆','标量块','SSE2 块','AVX2 块','AVX2 合并状态','AVX2 独立组首'][+id]:['通用','紧凑堆'][+id];
      plans.push([link(name),type,...['setup_ms','solve_ms','setup_plus_solve_ms','allocation_audit_ms']
        .map(k=>spread(runs.map(x=>+x.last[k]/1000),3)),num(runs[0].last.reserved_bytes/1048576,1),
        runs.map(x=>num(x.last.setup_plus_solve_ms/1000,3)).join(' · ')]);
    }
  }
  line('三千万人，每人四个志愿，单路生成输入。准备和求解时间单列，合计直接取同轮之和的中位数。保留内存按容器容量计。');
  line();
  table('组|实现|准备 s|求解 s|合计 s|审计 s|保留 MiB|五轮合计 s',plans);
  const [audited]=load('audit4');
  const audits=audited.all('audit_pair=');
  line(link('audit4')+' 在同一份已完成分配上交替执行两种核验。准备和提案均在计时之前。单路和多路结果各自核对通用求解器的统计及顺序摘要。');
  line();
  table('核验路数|时间中位数及范围 ms|各轮时间 ms',[0,1].map(parallel=>{
    const costs=audits.filter(v=>+v.parallel===parallel).map(v=>+v.elapsed_ms);
    return [parallel?audited.last.audit_lanes:1,spread(costs,2),costs.map(t=>num(t,2)).join(' · ')];
  }));
  const [recycled]=load('recycle4');
  const recycledRows=recycled.all('reuse_pair=');
  line(link('recycle4')+' 交替比较重新分配内存和复用同一布局。四路生成全部志愿，单路求解。准备含旧存储的释放或重置。核验按同一份通用参照进行，耗时另计。');
  line();
  table('存储方式|准备 ms|求解 ms|合计 ms|各轮合计 ms',[0,1].map(enabled=>{
    const group=recycledRows.filter(v=>+v.recycled===enabled);
    return [enabled?'复用':'新建',...['prepare_ms','compute_ms','elapsed_ms'].map(k=>spread(group.map(x=>+x[k]),2)),
      group.map(x=>num(x.elapsed_ms,2)).join(' · ')];
  }));
}
function windowsChart(items) {
  const labels=['4 路原版','4 路组合','8 路原版','8 路组合'];
  const colors=['#76558D','#AB5106','#456788','#007668'];
  const series=items.map((run,i)=>({
    label:labels[i],color:colors[i],dash:i%2?'':'6 5',
    points:run.all('ss_window_day=').map(w=>[+w.ss_window_day,+w.steps_per_s])
  }));
  const ceiling=500*Math.ceil(Math.max(2500,...series.flatMap(s=>s.points.map(p=>p[1])))/500);
  const x=i=>92+i*(910/11),y=v=>400-298*v/ceiling;
  const svg=[];
  const put=t=>svg.push(t);
  const text=(px,py,value,size=14,color='#384e56',anchor='start',weight=400)=>
    put(`<text x="${num(px)}" y="${num(py)}" font-size="${size}" fill="${color}" text-anchor="${anchor}" font-weight="${weight}">${value}</text>`);
  const rule=(x0,y0,x1,y1,color,width=1,dash='')=>put(
    `<path d="M${num(x0)} ${num(y0)}L${num(x1)} ${num(y1)}" stroke="${color}" stroke-width="${width}"${dash?' stroke-dasharray="'+dash+'"':''}/>`);
  put('<svg xmlns="http://www.w3.org/2000/svg" width="1080" height="472" viewBox="0 0 1080 472" role="img" aria-labelledby="title detail">');
  put('<title id="title">三千万人双岸联动，360 天持续吞吐</title>');
  put('<desc id="detail">'+series.map(s=>s.label+'最慢窗口 '+num(Math.min(...s.points.map(p=>p[1])))+' 步每秒').join('，')+'。完整数字见逐项测量表。</desc>');
  put('<rect width="1080" height="472" rx="14" fill="#fbfcfa"/>');
  put('<g font-family="Segoe UI, Microsoft YaHei, Noto Sans CJK SC, sans-serif">');
  text(32,37,'每 30 天的推进速度',24,'#102e34','start',700);
  text(33,66,'三千万人  ·  每窗 180,000 步  ·  无画面',15);
  for (const [k,s] of series.entries()) {
    const left=467+k*143;
    rule(left,45,left+36,45,s.color,3,s.dash);
    text(left+43,50,s.label,15,s.color,'start',600);
  }
  text(33,95,'步/秒',14);
  for (let v=0;v<=ceiling;v+=500) {
    rule(87,y(v),1015,y(v),v===2000?'#374c50':'#dae4e2',v===2000?1.7:1,v===2000?'2 4':'');
    text(74,y(v)+5,v,14,'#41595c','end');
  }
  text(1022,y(2000)+5,'目标',15,'#213e41','start',600);
  for (const s of series) {
    assert.equal(s.points.length,12);
    const d=s.points.map((p,i)=>(i?'L':'M')+num(x(i))+' '+num(y(p[1]))).join(' ');
    put(`<path d="${d}" fill="none" stroke="${s.color}" stroke-width="3" stroke-linejoin="round"${s.dash?' stroke-dasharray="'+s.dash+'"':''}/>`);
    s.points.forEach(([day,hz],i)=>{
      put(`<circle cx="${num(x(i))}" cy="${num(y(hz))}" r="4.5" fill="${s.dash?'white':s.color}" stroke="${s.color}" stroke-width="2"><title>${s.label}，第 ${day-29}–${day} 天，${num(hz)} 步/秒</title></circle>`);
    });
  }
  for (const [i,[day]] of series[0].points.entries()) text(x(i),424,day,14,'#41595c','middle');
  text(545,453,'窗口结束日',15,'#41595c','middle');
  put('</g></svg>');
  return svg.join('\n')+'\n';
}
function long() {
  line('## 全程明细及三十天窗口');
  line();
  const list=[...load('ref4'),...load('year4'),...load('long8'),...load('final8'),...load('extended')];
  const title=x=>x.lanes+' 路'+(x.name.startsWith('ref')?'原':x===list[4]?'终版':'新')+' '+x.last.days+' 天';
  const group=['ref4','year4','long8','long8','final8','extended'];
  line('外层统计包含程序退出和释放。推进 CPU、墙钟同时排除读回检查点整段。推进墙钟仍包含正常调度、统计以及区间输出。');
  line();
  table('方案|进程墙钟 s|进程 CPU s|初始化 s|写 s|读 s|特殊恢复比对 s|检查点整段 s|终审 s|推进 CPU s|推进墙钟 s|步内 s|步外统计调度 s|峰 MiB',
    list.map((x,i)=>[title(x)+' '+link(group[i]),num(x.info.wall),num(x.info.cpu),
      ...['initialize_ms','save_ms','load_ms','checkpoint_compare_ms','checkpoint_excluded_ms','audit_ms','advance_cpu_ms',
        'advance_wall_ms','pure_step_ms','scheduling_and_observation_ms'].map(k=>x.last[k]?num(x.last[k]/1000,3):'—'),num(x.peak,1)]));
  line('最慢 tick 从零开始。主链中城市部分列出最晚结束城市的派发等待、路线推进和结算。乡镇跨度可能与主链重叠，尾等为主链完成后在乡镇屏障耗费的时间。未拆组时尾等列为完整乡镇阶段。');
  line();
  table('方案|步/秒|均值 μs|P50 μs|P95 μs|P99 μs|最大 ms|tick|名册 ms|城市等待 / 路线 / 结算 ms|区域 ms|工坊 ms|乡镇跨度 ms|尾等 ms',
    list.map(x=>{
      const a=x.row('slow_tick=');
      const s=x.row('all_ticks ');
      const percent=k=>+x.last.days>360?'分段':num(1000*s[k],1);
      return [title(x),num(x.hz),num(x.mean,3),...['p50_ms','p95_ms','p99_ms'].map(percent),num(a.elapsed_ms,4),a.slow_tick,
        num(a.roster,3),[a.last_city_start_delay,a.route,a.settle].map(t=>num(t,3)).join(' / '),num(a.regional,3),num(a.work,3),
        x.town?num(a.town_span,3):'—',num(a.settlement,3)];
    }));
  table('方案|通过窗|最差窗末日|最差步/秒|超 0.5 ms 步|积压步|峰积压 ms|峰值 tick|末积压 ms|恢复步|恢复 ms|超 12.5 ms 步',
    list.map(x=>{
      const l=x.last;
      return [title(x),l.passing_windows+'/'+l.windows,l.worst_window_day,num(l.worst_steps_per_s),l.over_budget,l.late_steps,
        num(l.backlog_peak_ms,3),l.backlog_peak_tick,num(l.backlog_end_ms,3),+l.peak_recovered?l.recovery_steps:'未恢复',
        +l.peak_recovered?num(l.recovery_ms,3):'—',l['over_12.5_ms']];
    }));
  const year=list.slice(0,5),data=year.map(x=>x.all('ss_window_day='));
  const chart=windowsChart([year[0],year[1],year[2],year[4]]);
  if (process.argv.includes('--write')) fs.writeFileSync(path.join(base,'WINDOWS.svg'),chart);
  line('![每三十天的实际推进速度](WINDOWS.svg)');
  line();
  line('每格依次为窗口内步/秒、峰积压 ms 和末积压 ms。积压沿用上窗末值。图中 8 路组合采用新增读档校验的终版。表中另保留加入校验前的配对数据。');
  line();
  table(['日区间',...year.map(title)].join('|'),Array.from({length:12},(_,i)=>[
    (i*30+1)+'–'+((i+1)*30),...data.map(set=>[set[i].steps_per_s,set[i].backlog_peak_ms,set[i].backlog_end_ms].map(x=>num(x)).join(' / '))]));
  const extra=list.at(-1);
  line('延长至 513 天的联动只汇总分段分位数，最后一段为 3 天。');
  line();
  const sets=extra.all('all_ticks ');
  table('末日|步数|推进 s|步/秒|均值 μs|P50 μs|P95 μs|P99 μs|最大 ms|峰积压 ms|末积压 ms',
    extra.all('ss_window_day=').map((w,i)=>[w.ss_window_day,w.steps,num(w.wall_ms/1000,3),num(w.steps_per_s),
      ...['mean_ms','p50_ms','p95_ms','p99_ms'].map(k=>num(1000*sets[i][k],1)),num(w.step_max_ms,3),
      num(w.backlog_peak_ms,3),num(w.backlog_end_ms,3)]));
}
function graphics() {
  line('## 墙钟驱动、后台存档与输入');
  line();
  const runs=[];
  const modes=['无分配','','','','通用竞争','紧凑堆','SSE2 分块','AVX2 分块','合并状态','独立组首'];
  for (const name of ['graphics','gpu-wide','gpu-packed','gpu-credit','gpu-separate','gpu-refresh','gpu-wall','gpu-headroom',
    'gpu-shared8','gpu-shared4','gpu-days','gpu-audit','gpu-recycle','gpu-competition-headroom','gpu-month']) {
    for (const x of load(name)) {
      const h=x.row('observe '),p=x.row('mode=paced '),t=x.row('paced_ticks=');
      const jobs=x.all('assignment_mode=');
      const kind=jobs.length?modes[+jobs[0].assignment_mode]:'飞行';
      const label=x.name==='gpu-matrix'?'四组对照后飞行':kind;
      const prefix=label+(+h.wall_publish?'（墙钟）':'')+(+h.audit_lanes?' 后台核验 '+h.audit_lanes+' 路':'')+
        (+h.recycle?' 复用':'')+' '+link(name);
      runs.push({prefix,x,h,p,t,jobs});
    }
  }
  line('各以表中所列目标步率定速，60 Hz 离屏绘制，开启一次后台存档。含排空步率的分母另包含保存排空、等待最后一个显示时段及线程退出。初始化、事先运行的单路参照与定速结束后的终审核算不计入两种步率。图形进程峰值覆盖对照组。');
  line();
  table('负载|总 / 乡|天|目标步/秒|发布 Hz|推进 s|推进 CPU s|步/秒|含排空步/秒|步内均值 μs|P99 μs|终点滞后 ms|峰 MiB',
    runs.map(({prefix,x,h,p,t})=>{
      const engine=x.row('paced_engine ');
      return [prefix,label(x),h.days,p.target_ticks_hz,t.publish_hz,num(t.advance_ms/1000,3),num(t.advance_cpu_ms/1000,3),
        num(t.actual_hz),num(t.with_save_drain_hz),num(1000*engine.mean_ms,1),num(1000*engine.p99_ms,1),
        num(t.final_lag_ms),num(x.peak,1)];
    }));
  line('漏帧按错过的 60 Hz 时段计。已画出的图像拆成用了新权威边界的帧和复用了上次边界的帧。最长间隔包含没有新状态的结尾。末画面是最后一个真正绘制过的边界，可能早于逻辑终点。');
  line();
  table('负载|漏帧 / 时段|实际帧/秒|新 / 重复|最长间隔 ms|末画面|帧 P99 ms|冻结 ms|保存结束 ms|存档时漏帧',
    runs.map(({prefix,x,p,t})=>{
      const s=x.row('checkpoint_byte_equal=');
      return [prefix,p.missed_frame_slots+' / '+p.frame_slots,num(t.displayed_fps),t.fresh_frames+' / '+t.repeat_frames,
        num(t.longest_gap_ms),t.last_boundary,num(x.row('paced_frame ').p99_ms),num(s.capture_ms),num(s.finish_seen_ms),
        s.missed_slots_while_saving];
    }));
  line('每次最多一个未确认居民选择。只有观察到回显且 GPU 已完成的请求参加分位数。未确认数和停止观察时的等待下界单列。最后一列为紧凑格式的实际存储量。');
  line();
  table('负载|确认 / 发出|接收 P95 ms|绘制 P50 ms|P95 ms|P99 ms|最大 ms|未确认|已等 ms|后台档字节数',
    runs.map(({prefix,x})=>{
      const q=x.row('probe='),t=x.row('input_to_render ');
      return [prefix,q.confirmed+' / '+q.issued,num(x.row('input_to_boundary ').p95_ms),
        ...['p50_ms','p95_ms','p99_ms','max_ms'].map(k=>num(t[k])),q.pending,num(q.pending_ms),
        x.row('checkpoint_byte_equal=').physical_bytes];
    }));
  line('以下时间均以毫秒计。每天重新生成输入并完成分配。工作线程总时间包含准备、求解、许可等待和可选的后台核验。由主线程发布核验结果。早期测量把释放耗时计入主线程审计，后来分开列出。最后一天均在计时后执行终审。横杠表示当时未拆分此项。');
  line();
  const maybe=v=>v===undefined?'—':num(v);
  table('负载|日界 tick|每许可申请数|准备|求解|后台核验|工作线程总时|日界等待|主线程审计或发布|释放|计时后终审',
    runs.filter(r=>+r.h.days!==30).flatMap(({prefix,jobs,x})=>jobs.map((j,i)=>[prefix,j.commit_tick,j.proposals_per_tick,
      num(j.setup_ms),maybe(j.compute_ms),maybe(j.worker_audit_ms),maybe(j.worker_ms),num(j.commit_ms,4),
      num(j.intermediate_audit_ms,4),maybe(j.release_ms),i===jobs.length-1?maybe(x.last.final_allocation_audit_ms):'—'])));
}
function monthChart(days,mean) {
  assert.equal(days.length,30);
  const rates=days.map(d=>+d.day_hz);
  const ceiling=500*Math.ceil(Math.max(2500,...rates)/500);
  const y=v=>358-257*v/ceiling;
  const svg=[
    '<svg xmlns="http://www.w3.org/2000/svg" width="1080" height="433" viewBox="0 0 1080 433" role="img" aria-labelledby="title detail">',
    '<title id="title">三千万人每日分配与飞行，每日的实际步率</title>',
    '<desc id="detail">三十天平均 '+num(mean)+' 步每秒，最低 '+num(Math.min(...rates))+' 步每秒。虚线为每秒两千步。逐日数据见测量表。</desc>',
    '<rect width="1080" height="433" rx="14" fill="#fbfcfa"/>',
    '<g font-family="Segoe UI, Microsoft YaHei, Noto Sans CJK SC, sans-serif">'
  ];
  const text=(x,h,value,size=14,align='start',color='#30484d',weight=400)=>
    svg.push(`<text x="${num(x)}" y="${num(h)}" font-size="${size}" text-anchor="${align}" fill="${color}" font-weight="${weight}">${value}</text>`);
  text(31,38,'开启每日全员分配后的推进速度',24,'start','#102e34',700);
  text(32,68,'三千万人  ·  1080p 飞行  ·  一次后台存档  ·  定速上限 2,400 步/秒',15);
  text(1048,39,'30 天平均 '+num(mean)+' 步/秒',19,'end','#102e34',600);
  text(1048,68,rates.filter(v=>v>=2000).length+' 天达到每秒 2,000 步',15,'end');
  text(33,94,'步/秒');
  for (let value=0;value<=ceiling;value+=500) {
    svg.push(`<path d="M83 ${num(y(value))}h932" fill="none" stroke="#dae4e2"/>`);
    text(71,y(value)+5,value,14,'end');
  }
  for (const [i,hz] of rates.entries()) {
    const color=hz>=2000?'#007668':'#b46215',x=95+i*30.6;
    svg.push(`<rect x="${num(x)}" y="${num(y(hz))}" width="21" height="${num(358-y(hz))}" fill="${color}"><title>第 ${i+1} 天，${num(hz)} 步/秒</title></rect>`);
    text(x+10.5,380,i+1,13,'middle');
  }
  svg.push(`<path d="M83 ${num(y(2000))}h932" stroke="#18333b" stroke-width="2" stroke-dasharray="4 4"/>`);
  text(1022,y(2000)+5,'目标');
  text(540,410,'模拟日，每天 6,000 步',15,'middle');
  svg.push('</g></svg>');
  return svg.join('\n')+'\n';
}

function daily() {
  const [month]=load('gpu-month');
  const days=month.all('paced_day=');
  const jobs=month.all('assignment_mode=');
  const hz=+month.row('paced_ticks=').actual_hz;
  const chart=monthChart(days,hz);
  if (process.argv.includes('--write')) fs.writeFileSync(path.join(base,'PACED.svg'),chart);
  line('## 每日分配和飞行的三十天实测');
  line();
  line('![开启每日全员分配后的逐日步率](PACED.svg)');
  line();
  line(link('gpu-month')+' 每天 6,000 步，按相邻日界的墙钟间隔算速度。间隔包含定速等待、分配交付和途中核验。引擎与发布为主线程记录的累计跨度，分配工作线程与其重叠。日末滞后按 2,400 步/秒的调度目标计算，图中横线为首个吞吐目标 2,000 步/秒。');
  line();
  table('天|用时 s|步/秒|引擎 s|发布 ms|分配线程 s|其中求解 s|其中核验 ms|日界等待 ms|日末滞后 s',
    days.map((d,i)=>{
      const j=jobs[i];
      assert.equal(j.commit_tick,d.day_boundary);
      return [d.paced_day,num(d.day_wall_ms/1000,3),num(d.day_hz),num(d.day_engine_ms/1000,3),
        num(d.day_publication_ms),num(j.worker_ms/1000,3),num(j.compute_ms/1000,3),num(j.worker_audit_ms),
        num(j.commit_ms,4),num(d.day_end_lag_ms/1000,3)];
    }));
  line('最后一日的串行分配终审另用 '+num(month.last.final_allocation_audit_ms)+' ms，未计入推进墙钟。');
  line();
}

function main() {
  line('# 逐项测量和全部窗口');
  line();
  line('[返回报告](../../SS-REPORT.md) · [运行说明](README.md) · [生成程序](../../../tools/ss-tables.cjs)');
  line();
  line('按原始日志逐次核验后生成。运行 `node tools/ss-tables.cjs` 打印此页，加 `--write` 更新文件和窗口图。方括号内的范围包含全部样本，未删除离群值。数字取舍不参与达标判断。');
  line();
  long();
  paired();
  scaling();
  workloads();
  graphics();
  daily();
  const result=output.join('\n');
  if (process.argv.includes('--write')) fs.writeFileSync(path.join(base,'MEASUREMENTS.md'),result);
  else process.stdout.write(result);
}
if (require.main===module) main();
module.exports={median,spread,load};
