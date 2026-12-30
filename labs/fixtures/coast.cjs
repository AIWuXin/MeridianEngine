// Optional offline fixture compiler. Drawing primitives adapted from the
// workspace's original Tidepost art study. No game dependency at runtime.
// node coast.cjs [output-file]  (only needed to regenerate the packed atlas)
/* Tidepost • native pixel scene. One byte per pixel, 16 inks, no smoothing.
   World X/Y steps are (+16,+8) and (-16,+8). Screen Z is one pixel per unit. */
'use strict';
const Tidepost = (() => {
  const { abs,round,floor,ceil,sin,cos,PI,min,max,sqrt }=Math, tau=PI*2;
  const palettes = {
    noon : '162643 374875 8b86a1 d6a596 ffdfa4 fff8d9 9a423b e43e2e ff8050 ffb432 155054 448640 b9d14c 246bb3 0da5bb 5adfd5',
    dusk : '2c203e 573361 966587 e5907b ffbc74 fff1ad 9f3742 e94b39 ff8542 ffce51 31385b 825858 df9445 555395 7869a1 de89a2',
    night: '0c1530 1c2754 394a78 536895 8199c5 b9ddff 532443 94304a e87757 ffd26e 0f3246 205166 438997 275187 153466 2765a0'
  };
  // Ink, slate, violet, sandstone, cream, white, russet, red, coral, gold,
  // deep leafy green, pine, lime, cobalt, ocean, mint.
  const [K,S,V,B,C,W,M,R,O,Y,D,F,L,A,U,T]=Array.from({length:16},(_,i)=>i);
  const width=512,height=336,tile=[32,16];
  let w=0,h=0,ox=0,oy=0,screen,seed=1,t=0,mode,windowInk;
  const random=()=>((seed=Math.imul(seed,1664525)+1013904223>>>0)>>>8)/16777216;
  const ri=(a,b)=>a+floor(random()*(b-a+1));
  const pick=a=>a[ri(0,a.length-1)];
  const mod=(v,n)=>(v%n+n)%n;
  function px(x,y,c) {
    x=round(x)+ox; y=round(y)+oy;
    if(x>=0 && y>=0 && x<w && y<h) screen[x+y*w]=c;
  }
  function get(x,y) {
    x=round(x)+ox; y=round(y)+oy;
    return x<0||y<0||x>=w||y>=h?-1:screen[x+y*w];
  }
  function bar(x,y,n,c) {
    x=round(x)+ox; y=round(y)+oy; n=round(n);
    if(n<=0 || y<0||y>=h||x>=w||x+n<=0)return;
    screen.fill(c,max(0,x)+y*w,min(w,x+n)+y*w);
  }
  function rect(x,y,a,b,c){for(let i=0;i<b;i++)bar(x,y+i,a,c)}
  function line(x,y,X,H,c){
    x=round(x);y=round(y);X=round(X);H=round(H);
    let n=max(abs(X-x),abs(H-y));
    if(!n){px(x,y,c);return}
    for(let i=0;i<=n;i++) px(x+(X-x)*i/n,y+(H-y)*i/n,c);
  }
  function path(points,c){
    for(let i=1;i<points.length;i++)line(...points[i-1],...points[i],c);
  }
  function poly(p,c,edge){
    let lo=Infinity,hi=-Infinity;
    for(let [x,y] of p){lo=min(lo,y);hi=max(hi,y)}
    for(let y=ceil(lo);y<hi;y++){
      let cuts=[];
      for(let i=0;i<p.length;i++){
        let [a,b]=p[i],[x,z]=p[(i+1)%p.length];
        if((b<=y && z>y)||(z<=y && b>y))cuts.push(round(a+(x-a)*(y-b)/(z-b)));
      }
      cuts.sort((a,b)=>a-b);
      for(let i=1;i<cuts.length;i+=2)bar(cuts[i-1],y,cuts[i]-cuts[i-1]+1,c);
    }
    path([...p,p[0]],edge??c);
  }
  function oval(x,y,rx,ry,c){
    for(let dy=-ry;dy<=ry;dy++){
      let d=floor((rx+.38)*sqrt(1-(dy/(ry+.35))**2));
      bar(x-d,y+dy,d*2+1,c);
    }
  }
  function diamond(x,y,dx,dy,c){poly([[x-dx,y],[x,y-dy],[x+dx,y],[x,y+dy]],c)}
  // A local wall coordinate system. u goes to the right, v down the facade.
  function face(x,y,s){
    const point=(u,v)=>[x+u,y+floor(u*s/2)+v];
    function box(u,v,a,b,c){
      for(let i=0;i<a;i++){let [xx,yy]=point(u+i,v);rect(xx,yy,1,b,c)}
    }
    function stroke(i,j,k,l,c){line(...point(i,j),...point(k,l),c)}
    return {p:point,b:box,l:stroke,d:(u,v,c)=>px(...point(u,v),c)};
  }
  // Recolor only the ground for cast shadows. Shadows do not accumulate.
  const shade=[K,K,S,V,B,B,M,M,M,O,K,D,F,S,A,U];
  function shadow(x,y,rx,ry) {
    for(let v=-ry;v<=ry;v++){
      let d=floor(rx*sqrt(1-(v/(ry+.3))**2));
      for(let i=-d;i<=d;i++){
        const n=get(x+i,y+v); if(n===W||n===C||n===B||n===L||n===F)px(x+i,y+v,shade[n]);
      }
    }
  }

  function wake(x,y,rx,ry,id,deep=false){
    oval(x+3,y+2,rx+3,ry+1,A); oval(x,y,rx,ry,deep?D:A);
    for(let i=0;i<rx*1.6;i++){
      let a=i*3.447+id, pulse=sin(i*17.34+id+t*tau*2);
      let xx=x+round((rx+2+pulse*2)*cos(a)),yy=y+round((ry+1+pulse)*sin(a));
      if(pulse>-.6)bar(xx-2,yy,3+round(1.6*pulse),pulse>.37?W:T);
    }
  }
  function rock(x,y,r,z,rim=true) {
    seed=(3452+x*76+y*17)>>>0;
    if(rim)wake(x,y,r+2,ceil(r*.36),x*y);
    let a=x-ri(1,ceil(r*.6)),b=x+ri(1,ceil(r*.56)),q=y-round(r*.25);
    poly([[x-r,y-1],[a-1,y-z+2],[a+2,y-z],[b,y-z+2],[x+r,q],[x+r-1,y+1],[x+2,y+round(r*.28)],[x-r+1,y+1]],V);
    poly([[x-r,y],[a-1,y-z+2],[a+2,y-z],[b,y-z+2],[x+2,q-1],[x-1,y+round(r*.22)]],B);
    poly([[x-r,y],[a-1,y-z+2],[a+2,y-z],[b,y-z+2],[a,y-z+3]],C);
    if(r>7){
      path([[b,y-z+3],[x+1,q],[x+1,y+1]],M); line(x+r-3,q,x+r-2,y,S);
      line(a+1,y-z+3,a-2,y-z+6,W);bar(a-2,y-1,3,O);
      line(x-4,y-1,a+3,y-z+5,O);
    }
  }
  const quay=[[48,176],[256,72],[464,176],[416,200],[432,208],[352,248],[336,240],[272,272],[240,256],[224,264],[144,224],[128,232],[64,200],[80,192]];
  function seawall(){
    seed=901;
    poly(quay.map(([x,y])=>[x+4,y+22]),A);
    for(let i=2;i<quay.length;i++){
      let [x,y]=quay[i],[a,b]=quay[(i+1)%quay.length];
      let s=(b-y)/(a-x)*2,side=face(min(x,a),s===1?min(b,y):max(b,y),s),n=abs(x-a);
      let {b:block}=side;
      block(0,0,n,19,K);
      block(0,1,n,16,S);
      for(let j=0;j<n;j++){
        let [u,v]=side.p(j,20);
        let p=sin(u*.15+v*.22+t*tau*2);
        bar(u,v+round(p),ri(1,4),p>0?W:T);
        if(j%4===0)bar(u+2,v+ri(2,5),ri(2,7),p>.3?T:A);
      }
      for(let k=0;k<3;k++){
        for(let j=0;j<n;){
          let a=min(ri(7,14),n-j);
          const c=k===0?pick([B,C,C,W]):k===1?pick(s===1?[V,B,B,B]:[V,V,V,B]):pick(s===1?[V,V,B]:[S,S,V]);
          block(j,1+k*5,a-1,4,c);
          if(k===0)block(j,0,a-1,2,W);
          if(a>3)block(j+1,1+5*k,ri(1,a-2),1,k===0?W:k===2?V:B);
          j+=a;
        }
      }
    }
    poly(quay,C);
    // Staggered, broken details instead of an explicit tile grid.
    for(let i=0;i<1100;i++){
      const x=ri(50,463),y=ri(90,269);
      if(get(x,y)===C&&get(x-5,y+1)===C&&get(x+6,y-1)===C){
        const c=pick([B,W,W,W,B,C]);let n=ri(1,4);
        for(let j=0;j<n;j++)bar(x-j*2,y+j,ri(2,5),c);
        if(n>2&&ri(0,4)===0)bar(x+3,y+1,2,B);
      }
    }
    for(let i=2;i<quay.length;i++){
      let p=quay[i],q=quay[(i+1)%quay.length],s=(q[1]-p[1])/(q[0]-p[0])*2;
      const f=face(min(p[0],q[0]),s===1?min(p[1],q[1]):max(p[1],q[1]),s);
      f.b(0,-3,abs(p[0]-q[0]),1,B);
      f.b(0,-2,abs(p[0]-q[0]),3,W);
      for(let u=1;u<abs(p[0]-q[0]);u+=9)f.l(u,-2,u+4,0,B);
    }
    for(let i=0;i<6;i++){
      let f=face(286+3*i,265+4*i,-1);
      f.b(0,0,30,5,S);f.b(0,0,30,3,V);f.b(0,-1,30,2,W);
      f.b(2,1,4,1,B);
    }
  }

  function coast(){
    for(const [x,y,r,z] of [[41,173,9,11],[48,191,15,18],[62,200,11,16],[26,183,5,6],[448,165,14,19],[464,185,13,21],[481,193,6,6],[441,215,15,14],[341,265,16,17],[358,258,14,19],[376,248,11,13],[392,248,14,16],[410,240,7,9]])rock(x,y,r,z);
  }
  function nearRocks(){
    for(const a of [[54,206,7,7],[336,275,9,11],[358,269,6,8],[382,258,9,12],[418,237,5,6],[257,292,12,11],[271,288,11,16],[284,293,9,11],[291,298,5,6]])rock(...a)
  }

  function masonry(f,n,height,lit){
    const {b,d}=f;
    b(0,0,n,height+1,K);b(1,1,n-2,height-1,lit?W:C);
    b(1,height-7,n-2,7,lit?C:B);b(1,height-6,n-2,1,W);b(2,height-2,n-2,2,V);
    b(1,0,n-2,8,lit?B:V);b(1,6,n-2,5,lit?C:B);
    for(let i=0;i<n;i+=5){b(i,0,2,7,M);b(i,6,2,2,V)}
    for(let y=10;y<height-6;y+=5){
      let a=y%2===0?5:3;
      for(let u of [0,n-a]){
        b(u,y,a,4,lit?C:B);
        b(u,y,a-1,1,lit?W:C);b(u+a-1,y+3,1,1,V);
      }
      let j=ri(3,n-7);
      b(j,y+ri(0,3),ri(1,3),1,lit?C:B);
      if(!lit)d(j+3,y,W);
    }
    b(1,0,n-1,4,M);b(0,0,n,2,K);
  }
  // A continuous shingle surface. Its sloped edges clip the individual rows.
  function shingles(left,right,baseL,baseR,s,blue=false,lit=false){
    const top=left[1]-left[0]*s/2,bot=baseL[1]-baseL[0]*s/2;
    const depth=bot-top;
    const [dark,dim,mid,shine]=blue?[S,A,A,U]:mode==='night'?[K,M,M,R]:lit?[M,R,O,Y]:[M,R,R,O];
    for(let v=0;v<=depth;v++){
      let q=v/depth, a=round(left[0]+(baseL[0]-left[0])*q),b=round(right[0]+(baseR[0]-right[0])*q);
      for(let x=a;x<=b;x++){
        let y=floor(top+v+x*s/2);
        const u=x+round(v*.46)*s;
        const row=floor(v/8),col=floor((u+row*3)/7);
        const i=mod(u+row*3,7),j=v%8;
        let c=mod(col*7+row*3,11)<2?dim:mid;
        if(i===1||i===0&&j<3)c=shine;
        if(i===6)c=j>3?dark:dim;
        if(j===0 || (j===7&&i>=4))c=dark;
        if(j===1&&i<4)c=shine;
        if(j===2&&i===1&&mod(col+row,3)===1)c=blue?C:mode==='night'?V:Y;
        if(j>2&&j<6&&i===2&&mod(row+col,4)===1)c=shine;
        px(x,y,c);
      }
    }
    const down=([a,b],k)=>[a,b+k];
    for(let i=3;i>=0;i--)line(...down(baseL,i),...down(baseR,i),[shine,dark,dark,K][i]);
    line(...left,...right,dark);
  }
  function ridge(x,y,x2,y2,blue=false){
    const [base,mid,hi]=blue?[S,A,T]:mode==='night'?[M,R,V]:[M,O,Y];
    line(x,y+2,x2,y2+2,base);line(x,y-1,x2,y2-1,base);
    line(x,y,x2,y2,mid);line(x,y+1,x2,y2+1,mid);
    line(x,y-1,x2,y2-1,hi);
    for(let i=0,n=max(abs(x-x2),abs(y-y2));i<n;i+=7){
      let u=x+(x2-x)*i/n,v=y+(y2-y)*i/n;rect(u,v-1,1,3,base);px(u+1,v,hi);
    }
  }
  function blooms(x,y,n,bright=R){
    const hue=bright===R?O:bright===W?Y:C;
    for(let i=0;i<n;i++){
      let a=x+ri(-6,5),b=y+ri(-2,2);
      rect(a,b,3,2,D);bar(a-1,b,2,F);bar(a,b-1,3,L);
      if(i%3!==1){rect(a,b-2,2,2,bright);px(a+1,b-2,hue);px(a,b-1,Y)}
    }
  }
  function windowBox(f,u,v,wid=12,hgt=14,flowers=true,shutters=true){
    let {b,p}=f;
    b(u-2,v-2,wid+5,hgt+6,B);b(u-1,v-2,wid+2,hgt+3,W);
    b(u,v,wid,hgt,K);
    for(let i of [1,1+floor(wid/2)]){
      let ww=floor(wid/2)-2;
      b(u+i,v+2,ww,hgt-3,windowInk);
      b(u+i,v+2,1,hgt-4,mode==='noon'?A:O);
      b(u+i+1,v+2,1,3,mode==='noon'?V:W);
    }
    b(u,v+floor(hgt*.45),wid,1,C);b(u+floor(wid/2)-1,v,1,hgt+1,W);
    if(shutters){
      for(let a of [u-5,u+wid+1]){
        b(a,v-1,4,hgt+2,K);b(a+1,v,3,hgt,A);b(a,v,1,hgt,U);
        for(let j=2;j<hgt;j+=3)b(a+1,v+j,3,1,S);
      }
    }
    b(u-2,v+hgt,wid+4,2,W);b(u-2,v+hgt+2,wid+4,1,V);
    if(flowers){
      b(u,v+hgt,wid,4,M);b(u+1,v+hgt,wid-3,3,O);
      b(u-1,v+hgt-1,wid+2,2,D);
      blooms(...p(u+floor(wid/2),v+hgt-1),14);
    }
  }
  function chimney(x,y){
    const f=face(x,y,1),g=face(x+9,y+4,-1);
    f.b(0,0,10,20,M);f.b(1,0,9,19,C);f.b(2,5,7,11,W);
    g.b(0,0,9,20,M);g.b(0,0,8,19,B);
    f.b(-2,-2,12,5,S);g.b(0,-2,11,5,S);
    f.b(-2,-2,12,4,W);g.b(0,-2,11,4,V);
    diamond(x+9,y-3,11,5,C);diamond(x+9,y-4,7,3,M);diamond(x+9,y-4,4,2,K);
    f.b(3,9,3,2,B);g.b(3,13,4,1,C);
  }
  function clockface(x,y){
    const circle=(r,c)=>oval(x,y,r,round(r*1.1),c);
    oval(x+2,y+2,13,14,B);
    circle(12,K);circle(11,M);circle(10,Y);circle(9,mode==='night'?Y:W);
    for(let i=0;i<12;i++){
      let a=tau*i/12;rect(x+7.5*sin(a),y-8*cos(a),i%3===0?2:1,1,S)
    }
    line(x,y,x-5,y-4,K);line(x+1,y,x-4,y-4,K);
    line(x,y,x+5,y-7,K);rect(x-1,y-1,3,3,K);px(x,y,O);
  }
  function letter(x,y,n=12,c=W,ink=R){
    const b=ceil(n*.66);
    rect(x,y,n,b,c);
    path([[x,y],[x+floor(n/2),y+floor(b*.58)],[x+n-1,y]],ink);
  }
  function lamp(x,y){
    const on=mode!=='noon';
    if(on){oval(x,y,6,7,O);oval(x,y,5,5,Y)}
    rect(x,y-7,1,13,K);rect(x-3,y-4,7,8,K);bar(x-4,y-4,9,K);
    rect(x-2,y-5,5,1,S);rect(x-2,y-2,5,5,Y);rect(x-1,y-2,2,4,W);px(x,y+4,K);
    rect(x-2,y+4,5,1,S);px(x+1,y+2,O);
  }
  function office(){
    seed=7612;
    shadow(180,177,85,23);
    const side=face(100,116,1),front=face(156,144,-1);
    masonry(side,56,64,true); masonry(front,97,64,false);
    side.b(55,6,1,57,B);front.b(0,9,1,52,W);
    windowBox(side,19,15,16,15);windowBox(side,20,40,14,14,false,false);
    windowBox(front,15,14,12,14);windowBox(front,70,14,12,14);
    windowBox(front,14,41,11,13,false,false);
    front.b(11,38,18,3,W);front.b(11,40,18,1,B);
    // Stone arched entry, two blue glazed doors and fanlight.
    const {b,p}=front;
    for(let i=-15;i<=15;i++){
      let rise=round(13*sqrt(max(0,1-(i/15)**2)));
      let x=49+i;
      b(x,43-rise,1,21+rise,V);
      if(abs(i)<15)b(x,43-rise,1,20+rise,abs(i)%4===1?B:W);
      if(abs(i)<11){
        const z=round(10*sqrt(1-(i/11)**2));
        b(x,44-z,1,19+z,K);
      }
    }
    b(47,29,5,6,C);
    for(const k of [-7,0,7])front.l(49,43,49+k,36+abs(k)*.45,A);
    b(38,44,23,1,W);
    for(let x of [39,49]){
      b(x,45,10,18,S);b(x,45,9,17,A);
      b(x+1,46,7,9,K);b(x+2,47,5,7,windowInk);b(x+4,47,1,7,U);
      b(x+1,56,7,5,S);b(x+2,57,6,3,A);
    }
    b(47,55,2,2,Y);b(50,55,2,2,Y);
    for(let i=0;i<3;i++){
      let pt=p(34-i,62);
      let step=face(pt[0]+i*3,pt[1]+i*3,-1);
      step.b(0,0,31+2*i,4,V);step.b(0,0,31+2*i,2,W);
      step.b(5+i,1,5,1,C);step.b(21-i,1,6,1,C);
    }
    for(let x of [30,68])lamp(...p(x,47));
    clockface(...p(49,18));
    // Projecting iron bracket and enamel envelope.
    const [sx,sy]=p(83,37);
    rect(sx-1,sy-4,3,13,K);bar(sx,sy-3,20,K);bar(sx,sy-2,19,S);
    line(sx+1,sy+4,sx+8,sy-3,K);rect(sx+6,sy-3,1,6,K);rect(sx+16,sy-3,1,6,K);
    rect(sx+1,sy+1,21,15,K);rect(sx+2,sy+2,19,13,R);bar(sx+2,sy+2,19,O);
    letter(sx+5,sy+4,13);
    // Red hipped roof and one small gabled dormer.
    const a=[92,113],b0=[156,145],c=[260,93],d=[144,81],e=[208,49];
    poly([a,[196,61],c,b0],M,K);
    shingles(d,d,a,b0,1,false,true);
    shingles(d,e,b0,c,-1);
    poly([a,d,[196,61]],O);
    // Exposed back hip and cap tiles.
    for(let i=0;i<5;i++)line(96+i*7,111-i*3.5,145+i*7,81-i*3.5,R);
    ridge(...a,...d);ridge(...d,...b0);ridge(...e,...c);ridge(...d,...e);
    chimney(127,70);
    const g=face(174,94,-1);
    g.b(0,0,30,17,M);g.b(1,0,28,16,C);
    poly([[174,94],[189,76],[204,79]],C);
    poly([[172,95],[162,81],[177,66],[189,76]],M);
    poly([[172,92],[164,81],[177,69],[189,76]],R);
    ridge(162,81,177,66);ridge(177,66,189,76);
    ridge(170,96,189,76);ridge(189,76,205,79);
    windowBox(g,9,1,12,11,true);
  }

  // Leaf masses are built top to bottom. Dark undergrowth, a flat sunlit
  // plane and a few 2–4 px leaf clusters give a readable silhouette.
  function foliage(x,y,rx,ry,hue=0){
    const [lo,mid,hi,spark]=hue===1?[K,D,F,L]:hue===2?[D,F,L,Y]:[D,F,L,C];
    seed=(x*31222+y*9761)>>>0;
    oval(x,y+1,rx,ry,lo);oval(x-1,y-1,rx-1,ry-1,mid);
    oval(x-floor(rx*.18),y-floor(ry*.4),max(1,floor(rx*.74)),max(1,floor(.58*ry)),hi);
    for(let i=0;i<rx*ry*.57;i++){
      let a=random()*tau,r=sqrt(random());
      let u=round(cos(a)*rx*r),v=round(sin(a)*ry*r);
      let q=.5*u/rx+v/ry+random()*.89;
      let c=q>.98?lo:q>.31?mid:hi;
      let sx=ri(1,3);
      rect(x+u-1,y+v,sx,2,c);bar(x+u,y+v-1,ri(1,2),c);
      if(q<-.44)px(x+u,y+v-1,spark);
      if(q>.15&&q<.6&&i%3===0)bar(x+u-1,y+v,2,hi);
    }
  }
  function bushes(x,y,n,tall=7,flowers=0){
    for(let i=0;i<n;i++){
      let a=x+ri(-8,8),b=y+ri(-4,3);
      foliage(a,b,ri(5,10),ri(4,tall),i%4===0?1:0);
      if(flowers&&i%2===1)blooms(a,b-4,9,flowers);
    }
  }
  function cypress(x,y,n,rx=10){
    seed=x*6947+y;
    rect(x-2,y-14,5,14,K);rect(x-1,y-10,2,9,M);
    const s=n-5;
    for(let j=0;j<s;j++){
      const v=y-n+j;
      const q=j/s;
      let r=round(rx*min(1,sqrt(q)*1.24)*min(1,sqrt((1-q)*5)));
      bar(x-r,v,2*r+1,K);
      bar(x-r,v,round(r*1.62),D);
      bar(x-r,v,round(r*(1.1-q*.5)),F);
      if(q<.75)bar(x-r,v,round(r*(.65-q*.5)),L);
      if(r>=2&&j%2===1){
        for(let i=0;i<3;i++){
          let a=ri(-r,r),h=ri(2,5);
          let c=a<-.5*r?pick([F,L,L]):a<1?pick([F,D,F]):pick([D,D,K]);
          rect(x+a-1,v-h,2,h,c);if(c===F&&a<0)px(x+a,v-h,L);
        }
      }
    }
    rect(x,y-n-1,2,4,F);px(x-1,y-n+1,L);
  }
  function olive(x,y,n=1){
    const put=(a,b)=>[x+round(n*a),y+round(n*b)];
    for(let i=3;i>=-2;i--){
      let c=i<-1?O:i<2?M:K;
      path([put(i,0),put(i+1,-12),put(i-4,-19),put(i-4,-28)],c);
      path([put(i,-10),put(i+11,-17),put(i+14,-26)],c);
      path([put(i,-18),put(i-12,-20),put(i-21,-28)],c);
    }
    for(let [a,b,r] of [[-20,-28,14],[12,-30,15],[0,-33,16],[20,-24,10],[-6,-27,12],[-8,-37,11],[-18,-32,9]]){
      foliage(...put(a,b),round(r*n),round(r*.73*n),b<=-32?2:0);
    }
  }
  function garden(){
    // Distant rim and back garden.
    for(let a of [[75,177,17,21],[87,163,20,26],[114,151,19,28],[129,130,14,17],[422,164,16,20],[447,172,14,21]])rock(...a,false);
    poly([[53,170],[157,110],[200,121],[103,189]],F);
    poly([[282,93],[370,81],[443,155],[423,181],[351,180]],D);
    for(let a of [[142,136,81,11],[125,139,70,11],[98,166,77,12],[114,158,111,13],[78,167,44,8]])cypress(...a);
    olive(70,170,.84);
    bushes(81,172,7,9,W);bushes(102,166,4,10,R);
    cypress(388,133,79,12);cypress(371,124,55,10);cypress(406,141,63,9);
    olive(429,153,1.04);bushes(429,150,8,9,R);
    bushes(398,129,6,9,W);
    // Raised garden. Exposed stone faces on both sides of the staircase.
    const lawn=[[195,93],[271,55],[301,70],[315,63],[403,107],[323,147],[291,131],[270,142]];
    poly(lawn.map(([x,y])=>[x,y+33]),D);
    poly([[195,93],[272,132],[323,147],[403,107],[403,140],[323,180],[268,166],[195,128]],V);
    for(let i=0;i<16;i++){
      let x=216+i*12,y=x<=320?126+round((x-216)*.48):176-round((x-320)*.5);
      rock(x,y,ri(12,19),ri(21,35),false);
    }
    poly(lawn,F);poly(lawn.map(([x,y])=>[x,y-4]),L);
    for(let i=0;i<9;i++)foliage(243+i*17,86+ri(-4,5),16,9,1);
    cypress(249,99,74,12);cypress(268,100,89,13);
    olive(302,88,.8);
    bushes(282,89,8,9,W);bushes(245,103,8,9,R);
    bushes(369,111,5,9,W);
    // Pavilion court.
    const court=[[287,112],[339,86],[383,108],[331,134]];
    poly(court.map(([x,y])=>[x,y+5]),S);
    poly(court.map(([x,y])=>[x,y+3]),B);
    poly(court,C);
    path([court[0],court[3],court[2]],W);
    for(let j=0;j<7;j++){
      let f=face(253+j*9,110-j*4.5,-1);
      f.b(0,0,9,10,V);f.b(0,1,8,7,B);f.b(-1,-2,10,3,W);
    }
    bushes(265,136,10,10,W);bushes(266,158,9,8,R);
    bushes(343,146,9,9,W);bushes(358,129,5,9,R);
    // A flight of 12 steps with low stone cheeks.
    for(let j=0;j<12;j++){
      let x=306-4*j,y=121+5.5*j;
      const f=face(x,y,1);
      f.b(0,0,28,6,V);f.b(0,0,28,3,W);f.b(4+(j*17)%15,1,ri(2,6),1,C);
      f.b(0,0,4,4,B);
      for(let k of [-4,28]){
        f.b(k,-4,4,10,S);f.b(k,-4,4,8,B);f.b(k,-5,4,3,W);
        const [a,b]=f.p(k+4,-4);let side=face(a,b,-1);
        side.b(0,0,5,9,V);side.b(0,-1,5,2,C);
      }
    }
    bushes(316,166,6,7,R);
    foliage(303,185,9,6);blooms(300,183,7,W);
    foliage(255,176,7,6,1);
  }


  function pennant(x,y,n,big=false) {
    rect(x-1,y-2,2,big?16:25,K);
    rect(x,y,1,big?12:20,B);
    oval(x,y-1,2,2,M);px(x,y-2,Y);
    const h=big?8:6;
    for(let i=0;i<n;i++){
      const u=i/n;
      const v=round(1.5*sin(u*tau*1.4-4*t*tau)*(.5+u));
      const b=round(h*min(1,2-u*1.9));
      rect(x+1+i,y+v+1+i*.05,1,b,M);
      rect(x+1+i,y+v+i*.05,1,b-1,R);px(x+1+i,y+v+i*.05,O);
    }
  }
  function tower(){
    const x=337,y=112;
    shadow(x+11,y+3,28,8);oval(x+2,y+2,23,9,V);
    // A tapered cylinder, shaded in discrete vertical bands.
    for(let j=0;j<=62;j++){
      let radius=round(22-5*j/62);
      for(let i=-radius;i<=radius;i++){
        const q=i/radius;
        let a=round(8*sqrt(1-q*q));
        let red=floor(j/15)%2;
        let color=red?(q<-.78?O:q<.38?R:q<.8?M:K):(q<-.12?W:q<.42?C:q<.85?B:V);
        if(j<3)color=q<.45?B:V;
        if(j>=57)color=q<.45?M:S;
        if(i===-radius||i===radius)color=q<0?(red?M:V):K;
        rect(x+i,y+a-j,1,2,color);
      }
    }
    seed=3452;
    for(let i=0;i<12;i++){
      let a=ri(-16,14),b=ri(0,2)*15+ri(0,10);
      if(b>0)bar(x+a,y+3-b,2,b%30<12?C:O);
    }
    const door=face(324,104,1);
    for(let u=-6;u<=6;u++){
      let top=-round(sqrt(36-u*u)*1.15);
      door.b(u,top,1,14-top,V);
      if(abs(u)<6)door.b(u,top+1,1,13-top,K);
      if(abs(u)<5)door.b(u,top+3,1,11-top,u%3===0?S:A);
    }
    door.b(2,6,2,2,Y);door.b(-5,12,12,2,W);
    oval(341,80,4,6,B);rect(337,80,9,6,B);oval(341,80,3,5,K);
    rect(338,80,7,6,K);rect(340,78,4,7,windowInk);rect(342,77,1,7,A);bar(337,86,9,W);
    // Gallery and lantern.
    for(let [yy,r,d,c] of [[53,22,9,K],[51,24,9,V],[49,24,9,C],[48,24,8,W],[48,22,7,S]])oval(x,yy,r,d,c);
    oval(x-3,46,18,5,B);
    oval(x,46,15,5,K);
    rect(x-14,28,29,19,K);rect(x-12,29,25,17,A);
    rect(x-11,30,20,15,mode==='noon'?T:O);
    oval(x-1,38,9,8,Y);oval(x-2,38,6,6,W);
    for(let j of [-12,-6,5,11]){rect(x+j,29,2,19,K);rect(x+j,31,1,13,S)}
    bar(x-11,45,22,Y);bar(x-10,31,19,C);
    for(let q=-1;q<=1;q+=2){
      for(let j=0;j<4;j++){
        let a=j*PI/7;
        const u=x+round(23*cos(a)*q),v=round(48+7*sin(a));
        rect(u-1,v-9,2,10,K);px(u-1,v-8,W);
      }
    }
    for(let i=-23;i<=23;i++){
      const v=round(38+7*sqrt(1-(i/23)**2));
      rect(x+i,v,1,2,K);if(i<0)px(x+i,v-1,V);
    }
    oval(x,29,17,4,K);
    poly([[x-17,27],[x-4,16],[x+4,16],[x+17,27],[x+12,30],[x,31],[x-12,30]],M,K);
    poly([[x-15,27],[x-3,16],[x,16],[x+6,29],[x-9,28]],R);
    poly([[x-14,27],[x-2,16],[x,16],[x-6,28]],O);
    line(x-6,27,x-2,18,Y);line(x+5,28,x+2,18,O);
    rect(x-3,14,7,4,K);bar(x-2,15,5,Y);
    pennant(x,5,31,true);
    rect(x-1,13,3,2,K);
  }
  function shop(){
    seed=384;
    shadow(396,194,46,19);
    const f=face(350,147,1),g=face(398,171,-1);
    masonry(f,48,40,true);masonry(g,41,40,false);
    poly([[398,171],[418,141],[438,151]],C,K);
    g.b(1,-1,39,6,C);
    g.b(17,-10,7,9,B);g.b(18,-9,5,7,S);g.b(19,-8,3,6,windowInk);
    windowBox(g,13,10,14,15,true);
    g.b(3,1,34,2,W);
    const p=[368,116],q=[422,143],a=[344,147],b=[398,174];
    poly([a,p,q,[442,151],b],S);
    poly([[398,173],[422,145],[440,151]],C);
    shingles(p,q,a,b,1,true);
    ridge(...p,...q,true);ridge(...a,...p,true);
    ridge(...q,442,151,true);ridge(...b,...q,true);
    chimney(400,114);
    // Pass-through counter, shelves and wares.
    f.b(4,11,40,24,K);f.b(6,13,36,20,S);f.b(5,23,38,2,M);
    for(let i=0;i<8;i++){
      let a=7+i*4;let c=pick([Y,C,U,W]);
      f.b(a,20,3,3,i%2?M:A);f.b(a,19,2,3,c);f.b(a,18,1,1,W);
      f.b(a,28,4,4,i%3===1?W:Y);f.b(a,27,3,1,O);
    }
    f.b(3,32,42,8,K);f.b(4,32,40,7,M);
    for(let i=4;i<44;i+=4){f.b(i,33,3,6,O);f.b(i,33,1,4,Y)}
    f.b(2,30,44,3,M);f.b(2,30,44,1,Y);
    for(let k of [4,42]){f.b(k,8,3,24,M);f.b(k,8,1,22,O)}
    // Canvas awning, striped and scalloped.
    for(let j=0;j<9;j++){
      const u=j*5+1;
      for(let i=0;i<5;i++){
        const [x,y]=f.p(u+i,6);
        const c=j%2?W:R;
        line(x,y+2,x-7,y+10,K);
        line(x,y,x-7,y+8,c);line(x,y+1,x-7,y+9,c);
        if(i===0)line(x,y,x-7,y+8,j%2?C:O);
        rect(x-7,y+8,1,5+(i===0||i===4?-1:0),j%2?B:M);
        rect(x-7,y+8,1,4+(i===0||i===4?-1:0),j%2?C:R);
        px(x-7,y+8,j%2?W:O);
      }
    }
  }

  function crate(x,y,r=8){
    shadow(x+3,y,10,4);
    let a=face(x-r,y-r,1),b=face(x,y-r/2,-1);
    for(let f of [a,b]){
      f.b(0,0,r+1,r+1,K);f.b(1,0,r-1,r,M);f.b(2,2,r-3,r-4,f===b?B:O);
      f.l(1,r-2,r-2,1,f===b?M:Y);
      f.b(0,0,1,r,Y);f.b(1,1,r-1,1,O);f.b(r-1,1,1,r-1,O);
    }
    diamond(x,y-r,r,r/2,Y);line(x-4,y-r-2,x+3,y-r+2,M);
    bar(x-4,y-r,4,C);
  }
  function barrel(x,y){
    shadow(x+2,y,9,4);
    oval(x,y-1,6,3,K);rect(x-6,y-13,13,13,K);
    rect(x-5,y-13,11,12,M);
    for(let j of [-5,-2,1])rect(x+j,y-12,2,12,j<-2?Y:O);
    for(let d of [-11,-4]){
      oval(x,y+d,6,2,S);bar(x-6,y+d,5,V);
      bar(x-3,y+d-1,8,M);bar(x-3,y+d,5,O);
    }
    oval(x,y-14,6,2,K);oval(x,y-14,5,1,Y);bar(x-3,y-14,7,M);
  }
  function planter(x,y,c=R){
    shadow(x+2,y,8,3);
    rect(x-4,y-7,9,9,M);rect(x-4,y-6,6,7,O);rect(x-3,y-5,2,4,Y);
    rect(x-5,y-7,11,3,M);bar(x-5,y-7,10,O);
    foliage(x,y-10,7,5);blooms(x,y-12,14,c);
  }
  function mailBox(x,y){
    shadow(x+6,y-1,15,5);
    oval(x,y,10,4,V);oval(x,y-1,10,4,K);
    rect(x-10,y-6,21,6,K);rect(x-9,y-6,14,6,S);
    oval(x,y-5,9,3,M);rect(x-9,y-29,19,24,K);rect(x-8,y-28,17,23,M);
    rect(x-8,y-27,13,23,R);rect(x-7,y-25,2,20,O);
    bar(x-7,y-25,13,M);rect(x-6,y-24,11,5,M);rect(x-5,y-23,10,3,K);
    bar(x-6,y-19,11,O);rect(x-6,y-17,12,10,M);
    rect(x-5,y-16,10,8,R);letter(x-4,y-15,8);
    oval(x,y-30,11,4,K);oval(x,y-31,11,4,M);
    oval(x-1,y-32,10,4,R);oval(x-3,y-33,7,2,O);
    bar(x-7,y-33,4,C);rect(x-1,y-37,3,4,M);rect(x-1,y-37,2,3,O);
  }
  function bench(x,y){
    let f=face(x,y,1);
    for(let i of [2,23]){
      f.b(i,-14,2,14,K);f.b(i-5,-6,2,8,K);
      f.l(i,-6,i-5,-1,K);
    }
    for(let j of [-14,-10,-6]){
      f.b(0,j,28,3,M);f.b(0,j,27,2,O);f.b(0,j,27,1,Y);
    }
    f.b(-4,-2,28,3,K);f.b(-4,-3,28,3,M);f.b(-4,-3,28,1,O);
    f.b(-2,-5,28,2,Y);
  }
  function iron(x,y){
    shadow(x+3,y,6,3);oval(x,y,4,2,K);
    rect(x-3,y-7,7,8,K);rect(x-2,y-6,3,6,S);
    rect(x-3,y-4,6,2,Y);oval(x,y-7,4,1,K);bar(x-2,y-8,4,Y);
  }
  function plaza(){
    seed=348;
    bushes(96,178,4,7,W);
    // Climbing rose above the chests.
    for(let [x,y,r] of [[108,176,8],[104,171,9],[110,163,6],[106,158,8],[114,154,6],[118,150,4]]){
      foliage(x,y,r,r-1);blooms(x,y,9,R);
    }
    crate(90,190,10);crate(101,193);barrel(110,196);bench(122,207);
    planter(182,202);planter(230,178,W);mailBox(251,209);
    crate(344,196,12);crate(333,201,10);crate(350,203,10);barrel(397,218);
    planter(432,201);foliage(423,207,6,4);foliage(412,212,6,5);
    iron(155,224);iron(181,239);iron(222,258);iron(256,260);iron(336,235);
    for(let [x,y,r] of [[62,190,6],[76,195,5],[84,198,4],[366,245,8],[356,251,7],[383,240,5],[436,210,4]]){
      foliage(x,y,r,4);
    }
    for(let x of [170,234]){
      let y=round(x/2)+151;
      rect(x-1,y-2,3,5,S);oval(x,y+4,4,5,M);oval(x,y+4,3,4,Y);oval(x,y+4,2,3,S);
      px(x-2,y+2,W);bar(x-2,y+7,3,C);
    }
  }

  function dock(){
    seed=932;
    const a=[187,242],b=[217,257],c=[129,301],d=[99,286];
    for(let p of [a,b,c,d])wake(p[0]+2,p[1]+14,10,5,249);
    for(let i=0;i<14;i++){
      const x=123+i*7,y=313-i*3.5;
      wake(x,y,18,6,i,true);
    }
    poly([[91,302],[180,257],[221,273],[133,321]],A);
    for(let i=0;i<96;i++){
      let x=ri(126,212),y=round(320-(x-126)*.5+ri(-7,1)+sin(t*tau*2+x));
      bar(x,y,ri(1,5),i%3?U:T);
    }
    for(let [x,y] of [[101,286],[145,264],[184,244],[131,300],[171,280],[213,259]]){
      wake(x,y+15,7,3,x);
      rect(x-4,y-4,9,20,K);rect(x-3,y,6,15,M);rect(x-3,y+2,2,13,O);
      bar(x-3,y+14,7,T);bar(x,y+15,5,W);
    }
    let f=face(128,301,-1);
    f.b(0,0,90,6,K);f.b(0,0,89,4,M);
    f=face(99,286,1);f.b(0,0,30,6,K);f.b(0,0,29,4,M);
    poly([a,b,c,d],M);
    for(let i=0;i<18;i++){
      let x=99+5*i,y=286-floor(i*2.5);
      const wood=mode==='night'?pick([S,V,B,V]):pick([O,B,B,O]);
      for(let j=0;j<5;j++){
        const c=j===0?(mode==='night'?K:M):j===1?(mode==='night'?B:Y):wood;
        line(x+j,y-j/2,x+30+j,y+15-j/2,c);
        line(x+j,y-j/2+1,x+30+j,y+16-j/2,c);
      }
      let g=face(x,y,1);
      g.b(ri(2,20),-2,ri(3,9),1,ri(0,1)?B:M);
      for(let n of [3,27])g.d(n,-2,M);
    }
    for(let [x,y] of [[100,285],[142,264],[184,243],[130,300],[171,280],[214,258]]){
      rect(x-4,y-8,9,12,K);rect(x-3,y-7,6,10,M);rect(x-3,y-7,2,10,O);
      oval(x,y-8,4,2,K);oval(x,y-9,3,1,Y);bar(x-1,y-9,3,M);
      if(x!==130){
        rect(x-4,y-4,9,3,Y);bar(x-4,y-4,5,W);bar(x-3,y-2,6,C);
      }
    }
    path([[167,280],[167,286],[170,290],[174,289],[176,281],[174,276]],Y);
  }
  function boatWater(){
    // Wake and broken red reflections.
    for(let i=0;i<12;i++)wake(45+7*i,301-i*3.5,21,7,i+153);
    for(let i=0;i<40;i++){
      let u=round(3*cos(i+t*tau*3)),y=304+(i%12);
      bar(42+i*17%26+u,y,i%7+2,i%9===0?W:i%3===1?O:R);
    }
  }
  function vessel(){
    const v=round(sin(t*tau*2)*1.4);
    // Use a local origin so every part of the hull moves on the same pixel.
    oy+=v;
    const waterline=[[30,273],[41,282],[57,284],[73,282],[139,249],[143,235]];
    for(let i=19;i>=0;i--){
      let n=min(1,i/19);
      let p=waterline.map(([x,y],j)=>[x+round(n*([11,6,2,-2,-5,-8][j])),y+i]);
      path(p,i>15?K:i===15?C:i>12?M:i===2?M:R);
      path(p.slice(3),i>15?K:i===15?C:i>11?M:i===2?M:R);
      if(i<13)path(p.slice(0,2),O);
    }
    poly([[30,273],[37,258],[49,248],[107,219],[143,235],[139,249],[73,282],[57,284],[41,282]],W,K);
    poly([[35,272],[40,259],[51,251],[107,223],[138,237],[135,246],[71,278],[57,280],[43,278]],M);
    poly([[38,272],[51,255],[108,227],[137,240],[134,246],[71,277],[57,279],[44,277]],B);
    for(let i=0;i<8;i++)line(52+i*6,256-i*3,84+i*6,271-i*3,M);
    let f=face(77,229,1),g=face(100,240,-1);
    // Wheelhouse.
    f.b(0,0,24,25,S);f.b(1,0,23,24,W);g.b(0,0,30,25,S);g.b(0,1,29,23,C);
    for(let i of [3,14]){
      f.b(i,4,8,11,B);f.b(i,4,8,10,K);f.b(i+2,5,5,8,windowInk);
      f.l(i+2,11,i+6,6,mode==='noon'?A:W);
      f.b(i+1,4,7,2,S);
    }
    g.b(1,2,28,2,B);g.b(3,5,9,10,K);g.b(4,6,6,8,windowInk);g.b(14,5,7,9,S);
    g.b(15,6,5,7,windowInk);g.b(23,5,4,17,K);g.b(24,6,2,14,A);
    g.b(-1,21,30,2,W);g.b(-1,19,30,1,B);
    oval(118,245,7,8,M);oval(118,244,7,7,R);
    rect(116,237,5,15,W);rect(111,242,15,4,W);oval(118,244,4,4,S);oval(118,244,3,3,B);
    const roof=[[73,228],[105,212],[134,226],[101,242]];
    poly(roof.map(([x,y])=>[x,y+3]),S,K);poly(roof,W);
    diamond(103,227,22,10,C);diamond(103,226,18,9,W);
    rect(106,210,11,15,K);rect(107,211,9,12,R);rect(108,212,3,10,O);
    rect(107,214,9,4,W);oval(111,210,7,3,K);oval(111,209,6,2,S);bar(108,209,6,K);
    // Mast, bunting and cargo.
    rect(92,211,3,19,K);rect(93,212,1,17,O);pennant(93,209,16);
    rect(47,230,3,37,M);rect(47,230,1,37,Y);oval(48,230,2,2,K);px(48,229,W);
    path([[48,232],[62,228],[80,219],[93,210]],K);
    for(let j=0;j<5;j++){
      let u=51+j*8,y=[232,230,227,223,219][j];
      let c=j%2?W:R;
      const flap=round(1.6*sin(4*t*tau+j));
      poly([[u,y],[u+6,y-3],[u+4+flap,y+5]],c);
    }
    crate(63,263,10);crate(74,269,9);crate(54,270,8);
    // Bow rail, enamel insignia and portholes.
    path(waterline,W);path(waterline.map(([x,y])=>[x,y+1]),C);
    for(let i of [93,105,117]){
      let j=round(278-(i-93)/2);oval(i,j,3,3,M);oval(i,j-1,2,2,K);px(i-1,j-2,C);
    }
    rect(53,284,17,12,M);letter(54,285,15);
    bar(46,283,7,O);px(71,287,Y);
    oy-=v;
  }

  // The sprite pivots at the soles. All directions use the same anchor.
  const head=[
    '......######........',
    '...###uuuaaa##......',
    '..#uuaaaaaaaay##....',
    '.#uaaaaaaaaaYwy#....',
    '.#aaaaasssss#yy#....',
    '#uaasss###########..',
    '#aass#######ssssss#.',
    '.#ss##rrbccccc#####.',
    '..##rrmbccwwwwwwc#..',
    '..#rrmmbccwwwwwwc#..',
    '..#rrmccccc#wwww##..',
    '...#rmbccwc#wwww##..',
    '...#mbbccwc#wwww##..',
    '....###bbbooccwwc#..',
    '.......##bcccccw#...',
    '.........#######....'
  ];
  const spriteInk={'#':K,u:U,a:A,s:S,y:Y,Y:Y,w:W,b:B,c:C,o:O,r:M,m:K};
  function carrier(x,y,dir,stride=0,parcel=false,blink=false,citizen=0){
    x=round(x);y=round(y);
    shadow(x+5,y-1,12,4);oval(x+2,y,9,2,V);
    const lift=abs(stride)===2?1:0;
    const X=a=>x+dir*a;
    const box=(a,b,w,h,c)=>rect(X(a+(dir<0?w-1:0)),y+b-lift,w,h,c);
    const dot=(a,b,c)=>px(X(a),y+b-lift,c);
    for(let i of [-1,1]){
      const sx=round((2+abs(stride)*1.8)*i),up=(stride*i>0)?2:0;
      const ax=X(sx),ay=y-up-1;
      for(let n=-2;n<=2;n++)line(X(2*i)+n,y-8-lift,ax+n,ay,n===2||n===-2?K:S);
      rect(ax-2,ay-1,6,3,K);rect(ax-1,ay-1,4,1,M);
    }
    if(parcel){
      const tail=round(sin(t*tau*5));
      box(-12,-20+tail,6,7,K);box(-14,-18+tail,6,6,M);box(-11,-19+tail,3,4,R);
      box(-12,-14+tail,3,3,M);box(-8,-19,3,3,Y);
    }
    box(-6,-14,12,10,K);box(-5,-14,9,8,A);box(-5,-9,3,3,S);
    box(0,-13,2,5,U);box(4,-12,3,4,K);box(5,-12,2,2,C);
    dot(1,-10,Y);dot(1,-7,Y);
    for(let i=0;i<6;i++){
      box(-5+i,-10-i,2,1,M);dot(-4+i,-10-i,O);
    }
    if(!parcel&&!citizen){
      box(-11,-13,9,9,K);box(-10,-12,7,7,M);box(-10,-12,6,5,O);
      box(-9,-12,5,1,Y);box(-7,-9,2,2,K);dot(-7,-9,Y);
      box(-3+round(stride*.65),-12,5,5,K);box(-2+round(stride*.65),-12,3,3,U);
      box(-2+round(stride*.65),-9,3,3,C);
    }
    for(let j=0;j<head.length;j++)for(let i=0;i<head[j].length;i++){
      if(citizen&&j<7)continue;
      let c=head[j][i];
      if(c==='.')continue;
      if(blink&&j>=10&&j<=12&&j!==11&&(i===11||i===16))c='w';
      dot(i-10,j-29,spriteInk[c]);
    }
    if(citizen) {
      // Exposed hair or a woven field hat. Keep the ordinary courier sprite
      // unchanged at the original harbor and in the art reference.
      box(-7,-25,15,4,K);box(-9,-24,17,3,K);
      box(-6,-27,11,3,K);box(-4,-28,6,2,K);
      box(-7,-25,13,3,M);box(-5,-26,8,2,M);
      box(-7,-22,5,3,M);box(-7,-20,2,2,K);
      box(-4,-26,6,1,O);box(0,-25,5,1,O);
      box(-5,-23,2,3,M);box(-2,-23,3,3,M);
      box(-2,-27,4,1,M);dot(-6,-24,O);dot(-3,-24,O);
      if(citizen===2){
        box(-12,-23,24,3,K);box(-9,-25,18,3,K);
        box(-6,-27,12,3,K);box(-3,-29,6,3,K);
        box(-10,-23,20,2,Y);box(-7,-25,14,2,Y);
        box(-5,-26,10,2,Y);box(-2,-28,4,3,C);
        box(-7,-23,14,1,A);box(-3,-26,5,1,C);
        box(8,-22,3,1,O);box(-10,-22,4,1,O);
        box(-9,-14,5,8,K);box(-8,-13,3,5,M);dot(-7,-12,C);
      }else{
        box(-5,-14,9,3,A);box(-4,-14,5,1,U);
        box(1,-27,5,3,K);box(2,-27,2,1,O);
        box(-4,-27,4,1,O);
      }
      // Counter-swing the arms in the five walking phases.
      const swing=round(stride*1.35);
      box(4-swing,-13,4,6,K);box(5-swing,-12,2,3,A);
      box(5-swing,-9,2,2,C);
      box(-7+swing,-13,5,7,K);box(-6+swing,-12,3,4,A);
      box(-5+swing,-9,3,3,K);box(-5+swing,-9,2,2,C);
      box(-4,-8,8,1,M);dot(0,-8,Y);
    }else if(parcel){
      box(-1,-15,15,11,K);box(0,-14,13,9,O);box(1,-14,12,7,Y);
      box(2,-13,6,3,C);box(8,-14,2,9,W);box(0,-11,13,1,M);
      box(-3,-11,4,4,K);box(-2,-11,3,3,C);box(12,-11,3,3,C);
    }else{
      box(6,-15,11,8,K);box(7,-14,9,6,W);
      for(let i=0;i<4;i++){dot(7+i,-14+i,R);dot(15-i,-14+i,R)}
      box(5,-11,4,3,C);dot(5,-9,O);
    }
  }
  function gull(x,y,d,p,r=1){
    const wing=round(sin(t*tau*3+p)*4);
    const point=(a,b)=>[round(x+a*r*d),round(y+b*r)];
    const shape=(pts,c)=>poly(pts.map(a=>point(...a)),c);
    shape([[-4,0],[-14,-5-wing],[-19,-5-wing],[-14,-6-wing],[-6,-5],[2,0]],V);
    shape([[-5,0],[-14,-4-wing],[-18,-5-wing],[-12,-5-wing],[1,-2],[3,1]],W);
    shape([[-6,0],[-4,-2],[3,-2],[6,-4],[8,-3],[9,-1],[4,1],[0,2]],W);
    shape([[-2,0],[4,-6-wing],[10,-10-wing],[14,-9-wing],[9,-7-wing],[4,0]],W);
    line(...point(12,-9-wing),...point(15,-10-wing),K);
    line(...point(7,-1),...point(11,0),Y);px(...point(7,-3),K);
  }

  const sprites=[];
  function record(name,pivot_x,pivot_y,draw,phase=0){
    w=width; h=height; ox=oy=0; t=phase;
    mode='noon'; windowInk=S; seed=7341;
    screen=new Uint8Array(w*h).fill(255);
    draw();
    let x0=w, y0=h, x1=0, y1=0;
    for(let i=0;i<screen.length;i++){
      if(screen[i]===255)continue;
      if(screen[i]>15)throw Error('Invalid ink '+name);
      const x=i%w,y=floor(i/w);
      x0=min(x,x0);x1=max(x,x1);y0=min(y,y0);y1=max(y,y1);
    }
    if(x0>x1||y0>y1||name.length>15)throw Error('Bad sprite '+name);
    const sw=x1-x0+1,sh=y1-y0+1, data=new Uint8Array(sw*sh);
    for(let y=0;y<sh;y++)
      data.set(screen.subarray((y0+y)*w+x0,(y0+y)*w+x0+sw),y*sw);
    sprites.push({name,sw,sh,px:pivot_x-x0,py:pivot_y-y0,data});
  }
  record('ground',256,168,()=>{coast();seawall();garden();nearRocks()});
  record('hall',206,182,office);
  record('stall',398,208,shop);
  record('square',256,168,plaza);
  record('pier',256,168,()=>{boatWater();dock()});
  record('olive',210,210,()=>olive(210,210,1));
  record('pine',210,210,()=>cypress(210,210,67,11));
  record('crate',210,210,()=>crate(210,210));
  record('bush',210,210,()=>bushes(210,210,8,8,R));
  for(let j=0;j<8;j++){
    record('tower'+j,337,112,tower,j/8);
    record('boat'+j,91,259,vessel,j/8);
    record('bird'+j,256,168,()=>gull(256,168,1,0,1),j/8);
  }
  for(let i=0;i<4;i++)for(let j=0;j<5;j++)
    record('walk'+(5*i+j),256,168,()=>carrier(256,168,i&1?-1:1,j-2,i>=2));
  for(let i=0;i<6;i++)record('wave'+i,256,168,()=>{
    const r=i*2+3;
    bar(256-r,168,r,T);bar(257,168,r-2,T);
    bar(257-r,166,2,i%3?T:W);
    if(i>2)bar(257,170,r/2,W);
  });
  record('sail',256,168,()=>{
    oval(256,168,12,3,A);
    poly([[245,165],[267,164],[261,170],[251,170]],M,K);
    line(255,167,255,144,K);bar(255,145,6,R);
    poly([[253,146],[245,162],[254,161]],C);
    poly([[257,149],[257,162],[266,161]],W);
    bar(243,170,10,T);
  });
  record('home',256,168,()=>{
    const left=face(235,148,1),right=face(256,158,-1);
    masonry(left,21,16,true);masonry(right,21,16,false);
    right.b(7,5,6,11,K);right.b(8,6,4,10,M);left.b(6,5,6,7,A);
    poly([[233,147],[256,132],[279,147],[256,159]],M,K);
    poly([[233,147],[253,130],[256,132],[256,158]],O);
    poly([[255,130],[278,147],[256,157]],R);
    line(235,147,254,130,Y);line(256,158,256,133,M);
    rect(267,131,4,10,B);bar(266,131,6,W);
  });
  // Independent building, field and road modules for the surface-streaming lab.
  // Center the ground diamond on the anchor. Geometry uses a 2:1 projection.
  for (let i=0;i<8;i++) record('villa'+i,256,168,()=>{
    seed=1157+i*5309;
    const x=256,y=168,n=[24,26,22,28,24,30,20,26][i];
    const h=[23,33,22,27,36,39,18,30][i], tall=h>=30;
    const [shadow,mid,top,spec]=[
      [M,R,O,Y],[S,A,U,T],[M,O,Y,C],[D,F,L,C],
      [K,S,V,B],[M,R,R,O],[M,B,C,W],[D,A,U,T]
    ][i];
    diamond(x+5,y+2,n+6,n/2+3,D);
    diamond(x+3,y+1,n+5,n/2+2,F);
    const left=face(x-n,y-h,1),right=face(x,y-h+n/2,-1);
    for (const side of [left,right]){
      const lit=side===left;
      masonry(side,n,h,lit);
      if (tall) {
        side.b(0,h-16,n,2,M);
        side.b(0,h-15,n,1,B);
      }
      for (let j=0;j<2;j++){
        const u=4+j*(n-12);
        if (tall) {
          side.b(u,6,6,8,K);side.b(u+1,7,4,6,A);side.b(u+1,7,1,3,T);
          side.b(u+2,7,1,6,B);side.b(u-1,14,8,1,W);
        }
        side.b(u,h-11,6,7,S);side.b(u+1,h-10,4,5,lit?A:K);
        side.b(u+1,h-10,2,1,lit?T:A);side.b(u-1,h-5,8,1,W);
      }
    }
    const door=i%2?left:right;
    door.b(n/2-4,h-13,8,13,K);
    door.b(n/2-3,h-12,6,11,M);door.b(n/2-3,h-12,1,11,O);
    door.d(n/2+1,h-6,Y);door.b(n/2-5,h,10,2,B);
    const roof=y-h;
    const peak=roof-n/2-10-(i%3)*3;
    const l=[x-n-3,roof-1],r=[x+n+3,roof-1],
          s=[x,roof+n/2],a=[x-5,peak+4],b=[x+5,peak];
    poly([l,a,b,r,s],shadow,K);
    poly([l,a,b,s],top,shadow);
    poly([s,b,r],mid,shadow);
    for (let j=1;j<7;j++) {
      const p=j/7;
      const start=[round(l[0]*(1-p)+a[0]*p), round(l[1]*(1-p)+a[1]*p)];
      const end=[round(s[0]*(1-p)+b[0]*p),round(s[1]*(1-p)+b[1]*p)];
      let far=[round(r[0]*(1-p)+b[0]*p),round(r[1]*(1-p)+b[1]*p)];
      line(...start,...end,mid);line(...end,...far,shadow);
      for(let k=.1;k<.95;k+=.18){
        px(round(start[0]*(1-k)+end[0]*k),round(start[1]*(1-k)+end[1]*k)-1,spec);
        px(round(end[0]*(1-k)+far[0]*k),round(end[1]*(1-k)+far[1]*k),mid);
      }
    }
    path([l,a,b,s],spec);path([b,r],shadow);path([l,s,r],K);
    line(l[0]+1,l[1]-1,s[0],s[1]-1,mid);
    if (i%3!==2) {
      rect(x-15,peak+1,6,12,M);rect(x-14,peak+2,3,10,C);
      rect(x-16,peak,8,3,B);bar(x-16,peak,8,W);
      bar(x-15,peak+1,5,S);
    }
    if (i===5 || i===1) {
      line(x+4,peak+2,x+4,peak-17,K);
      poly([[x+5,peak-16],[x+14,peak-15],[x+19,peak-11],[x+5,peak-10]],R,M);
      bar(x+5,peak-16,7,Y);
    }
    if (i%2===0) bushes(x-15,y+6,7,6,R);
    else {crate(x+17,y); bushes(x-16,y+1,5,5,Y)}
  });
  for(let i=0;i<3;i++) record('field'+i,256,168,()=>{
    const x=256,y=168;
    const colors=[[F,L,Y],[M,O,Y],[D,F,L]][i];
    diamond(x+2,y+1,61,30,D);
    diamond(x,y,60,30,colors[0]);
    for (let j=-27;j<=27;j+=6) {
      const dx=i===1?-1:1;
      for(let u=-27;u<=27;u++) {
        const xx=x+(u-j)*dx,yy=y+floor((u+j)/2);
        px(xx,yy,colors[1]); px(xx,yy-1,colors[1]);
        px(xx,yy-2,ri(0,5)?colors[2]:W);
        if (ri(0,3)==0) px(xx,yy-3,colors[2]);
      }
    }
    for(const [a,b] of [[-57,0],[0,28],[57,0]]) {
      rect(x+a-1,y+b-5,3,7,M);bar(x+a-1,y+b-5,3,C);
    }
  });
  record('well',256,168,()=>{
    diamond(256,168,25,12,D);diamond(256,166,24,12,B);
    oval(256,164,14,7,S);rect(242,157,29,8,V);oval(256,157,14,7,C);
    oval(256,157,10,4,S);oval(256,158,8,3,U);bar(253,157,6,T);
    for (const x of [245,265]) {
      rect(x,137,3,21,M);rect(x,137,1,20,Y);
    }
    poly([[238,137],[255,127],[274,137],[256,146]],R,K);
    poly([[238,137],[255,127],[255,145]],O);line(238,137,255,127,Y);
  });
  for(let i=0;i<3;i++) record('road'+i,256,168,()=>{
    diamond(256,168,17,9,i===1?B:i===2?F:C);
    for (let j=0;j<13;j++){
      let u=ri(-7,7),v=ri(-7,7);
      bar(256+u-v,168+floor((u+v)/2),ri(1,3),i===2?L:pick(i===1?[B,V,C]:[C,B,W]));
    }
  });
  record('dot',256,168,()=>{rect(255,165,3,4,K);rect(255,166,2,2,Y);bar(255,164,2,W)});
  record('marker',256,168,()=>{
    for(let i=0;i<3;i++) {
      let x=247+i*8,y=164-(i%2)*5;
      rect(x-3,y-3,7,9,K);rect(x-2,y-2,5,7,C);
      poly([[x-4,y-3],[x,y-9],[x+4,y-3]],R,K);px(x,y+1,A);
    }
    line(255,147,255,155,K);bar(255,147,6,Y);bar(255,148,5,O);
  });
  record('pixel',256,168,()=>px(256,168,W));
  record('shade',256,168,()=>{
    diamond(259,170,40,20,K);
    for(let i=1;i<16;i++) diamond(259+i,170,40-i,20-floor(i/2),K);
  });
  record('grove',256,168,()=>{
    oval(262,170,21,7,K);oval(274,169,17,6,K);
    oval(254,167,14,5,K);
  });
  record('forecourt',256,168,()=>{
    diamond(256,168,120,60,D);diamond(256,166,119,59,V);
    diamond(256,164,118,59,W);diamond(256,164,115,57,B);
    diamond(256,164,112,56,C);
    for(let i=-13;i<=13;i++)for(let j=-13;j<=13;j++){
      let x=256+(i-j)*4,y=164+(i+j)*2;
      if((i+j)%2===0)diamond(x,y,4,2,ri(0,5)?W:B);
    }
    diamond(256,164,103,51,M);diamond(256,164,100,50,W);
    diamond(256,164,95,47,V);diamond(256,164,93,46,C);
    for(let k=0;k<4;k++){
      const sign=k&1?-1:1;
      const x=256+(k<2?sign*83:0),y=164+(k<2?0:sign*41);
      diamond(x,y,14,7,B);diamond(x,y,11,5,W);diamond(x,y,7,3,A);
    }
    for(const x of [190,322]) {
      diamond(x,184,14,7,V);diamond(x,181,14,7,W);diamond(x,181,11,5,D);
      bushes(x,181,9,5,R);
    }
  });
  // Smaller ground masks can overlap the next tile by a single pixel.
  // Trimmed footprints keep roof ids and alpha picking independent.
  for(let k=0;k<3;k++) record('lot'+k,256,168,()=>{
    const x=256,y=168;
    diamond(x,y,48,24,k===1?D:B);
    diamond(x,y-1,47,23,k===0?C:k===1?F:B);
    for (let i=0;i<58;++i) {
      const a=ri(-21,21),b=ri(-21,21);
      bar(x+a-b,y-1+floor((a+b)/2),ri(1,3),k===1?pick([L,D]):pick([W,C,B,V]));
    }
    if(k===1) {
      for (let t=0;t<=23;t++)bar(x+t-4,y+floor(t/2),9,C);
      for (let t=0;t<12;t++) bar(x+2*t-3,y+t,8,B);
    }
    for(let s of [-1,1]){
      const f=face(s<0?x-48:x,y+(s<0?0:24),s<0?1:-1);
      for(let j=s<0?0:32;j<(s<0?17:47);j+=4){
        f.b(j,-4,4,5,k===1?D:V); f.b(j,-4,3,3,k===1?F:B);
        f.b(j,-5,4,1,k===1?L:W);
      }
    }
    if(k!==2) bushes(x-34,y+6,6,4,k===1?Y:R);
  });
  // Static city modules. All offsets are in native ink pixels. New pieces
  // use the port's 16 inks, including the cold shadows under warm cornices.
  // The pivot is always the midpoint of the footprint on the ground.
  function block(x,y,u,v,h,lit,shade,cap,outline=K) {
    const a=[x-u-v,y-u/2+v/2-h],c=[x+u-v,y+u/2+v/2-h],
          b=[x+u+v,y+u/2-v/2-h],d=[x-u+v,y-u/2-v/2-h];
    const down=([x,y])=>[x,y+h];
    poly([a,c,down(c),down(a)],lit,outline);
    poly([c,b,down(b),down(c)],shade,outline);
    poly([a,d,b,c],cap,outline);
    return [face(...a,1),face(...c,-1)];
  }
  function stairs(x,y,u,v,n) {
    for(let i=0;i<n;i++){
      block(x,y-2*i,u-2*i,v-2*i,3,B,V,C,S);
      const a=u-2*i,b=v-2*i;
      line(x-a-b+1,y-2*i-(a-b)/2-3,x+a-b,y-2*i+(a+b)/2-3,W);
    }
  }
  function banner(x,y,blue=false) {
    line(x,y+3,x,y-22,K);line(x+1,y,x+1,y-21,B);
    poly([[x+2,y-20],[x+13,y-22],[x+21,y-18],[x+17,y-14],[x+22,y-11],
      [x+12,y-11],[x+9,y-13],[x+2,y-11]],blue?A:R,blue?S:M);
    path([[x+2,y-19],[x+12,y-21],[x+18,y-18]],blue?T:O);
    diamond(x+8,y-16,3,2,W);
    oval(x,y-22,2,2,M);oval(x,y-23,1,1,Y);px(x,y-24,W);
  }
  function hip(x,y,u,v,h,blue=false) {
    const a=[x-u-v,y-(u-v)/2], b=[x+u-v,y+(u+v)/2], c=[x+u+v,y+(u-v)/2];
    const l=[x-u+v,y-h-(u-v)/2],r=[x+u-v,y-h+(u-v)/2];
    const p=blue?[K,S,A,U,T]:[K,M,R,O,Y];
    const mix=(a,b,t)=>[round(a[0]+(b[0]-a[0])*t),round(a[1]+(b[1]-a[1])*t)];
    const side=(a,b,l,r,tint)=>{
      poly([a,l,r,b],p[tint],p[0]);
      for(let i=3;i<h;i+=3){
        const f=mix(a,l,i/h),t=mix(b,r,i/h);
        line(...f,...t,p[tint-1]);
        for(let j=ri(1,3);j<abs(t[0]-f[0]);j+=5) {
          const [u,v]=mix(f,t,j/(t[0]-f[0]));
          bar(u,v-1,ri(1,3),p[tint+1]);
        }
      }
      path([a,l,r,b,a],p[0]);
    };
    if (u>=v) {side(a,b,l,r,3);side(b,c,r,r,2);}
    else {side(a,b,r,r,3);side(b,c,r,l,2);}
    path([a,b,c],p[0]);
    for(let j=-2;j<=0;++j)
      line(l[0],l[1]+j,r[0],r[1]+j,j===-2?p[4]:j===-1?p[3]:p[1]);
    for (const [u,v] of [l,r]) {rect(u-1,v-4,3,5,p[1]);bar(u-1,v-4,3,Y);px(u,v-5,W)}
  }
  function arcade(f,n,h,count,lit) {
    let w=floor(n/count);
    for(let i=0;i<count;i++) {
      const u=i*w+1;
      f.b(u,5,w-2,h-6,lit?S:K); f.b(u+1,4,w-4,2,lit?S:K);
      if(lit) {f.b(u+1,7,w-4,h-9,A);f.b(u+2,9,1,h-12,U);}
      f.b(u-1,6,3,h-7,lit?B:V); f.b(u-1,6,1,h-7,lit?W:C);
      f.b(u-2,4,5,2,lit?W:C); f.b(u-2,h-3,5,2,lit?C:B);
    }
    f.b(0,0,n,2,lit?W:B);f.b(0,2,n,1,M);f.b(0,h-1,n,1,B);
  }
  function dome(x,y,r,h,blue) {
    const p=blue?[K,S,A,U,T,W]:[M,R,O,Y,C,W];
    oval(x,y,r+2,round(r*.44),p[0]);
    oval(x,y-2,r+2,round(r*.44),p[3]);
    oval(x,y-4,r+1,round(r*.44),p[0]);
    for(let u=-r;u<=r;u++){
      const q=u/r, span=sqrt(max(0,1-q*q)), top=round(-h*span),lo=round(r*.38*span);
      for(let v=top;v<=lo;v++){
        const shine=span*.73-q*.55-v/h*.51+sin(q*24)*.08;
        const k=clampInk(floor(shine*3)+1);
        px(x+u,y-5+v,v===top||v===lo?p[0]:p[k]);
      }
    }
    function clampInk(i){return max(1,min(4,i))}
    for(const a of [-.79,-.4,.08,.51,.85]){
      let lx=x,ly=y-h-5;
      for(let k=1;k<=h;k++){
        const z=k/h,d=sqrt(1-(1-z)**2);
        const xx=x+round(a*r*d),yy=round(y-5-h+k+r*.38*d*sqrt(1-a*a));
        line(lx,ly,xx,yy,a<0?p[4]:p[1]); lx=xx;ly=yy;
      }
    }
    bar(x-r/2,y-h+1,4,W);bar(x-r/2-2,y-h+3,2,W);
    rect(x-1,y-h-14,3,10,M);line(x,y-h-13,x,y-h-5,Y);
    oval(x,y-h-8,3,2,Y);bar(x-1,y-h-9,2,W);px(x,y-h-15,W);
  }
  // A two-cell curtain section. The open ends meet on exactly the
  // projected 16-by-8 step and are covered by the next section.
  for(let k=0;k<2;k++) record('wall'+k,256,168,()=>{
    const x=256,y=168,u=k?8:16,v=k?16:8;
    const faces=block(x,y,u,v,28,C,V,B,S);
    const f=faces[k],g=faces[1-k];
    for(let j=4;j<28;j+=4) {
      f.b(0,j,32,1,k?S:B);g.b(0,j,16,1,V);
      for(let i=(j%8?4:0);i<32;i+=8) f.b(i,j,1,4,k?S:B);
      f.b(ri(1,28),j+1,3,1,k?B:W);
    }
    f.b(0,1,32,2,k?V:W);f.b(0,22,32,2,k?K:V);
    f.b(0,24,32,3,k?S:B); f.b(13,7,3,8,K);f.b(14,8,1,6,S);
    f.b(12,15,5,1,k?B:W);
    for(let u=0;u<32;u+=8) {
      f.b(u,-6,5,7,k?V:C);f.b(u,-6,5,1,k?C:W);
      f.b(u+5,-6,2,6,k?S:B);f.b(u,-5,1,5,k?B:W);
      const [a,b]=f.p(u,-6);
      poly([[a,b],[a+(k?-3:3),b-2],[a+4+(k?-3:3),b-2+(k?-2:2)],
          [a+4,b+(k?-2:2)]],W);
    }
    if (!k) bushes(242,166,3,4);
  });
  for(let k=0;k<2;k++) record('gate'+k,256,168,()=>{
    const [x,y,u,v]=[256,168,k?14:32,k?32:14];
    const sides=block(x,y,u,v,41,C,B,W);
    const f=sides[k];
    for(let j=4;j<40;j+=5) f.b(1,j,62,1,k?V:B);
    for(let i=-14;i<=14;i++) {
      const z=round(sqrt(196-i*i));
      f.b(32+i,22-z,1,20+z,k?B:W);
      if(abs(i)<12) {
        const h=round(sqrt(144-i*i));
        f.b(32+i,22-h,1,20+h,K);
        if(abs(i)<10)f.b(32+i,25-h,1,17+h,S);
        f.b(32+i,41-floor(h*.45),1,1+floor(h*.45),B);
        if(i%3===0)f.b(32+i,22-h,1,3,M);
      }
    }
    for(const u of [9,55]){
      f.b(u-4,2,8,23,M); f.b(u-3,3,6,21,k?A:R);
      f.b(u-3,4,6,1,Y); f.b(u-1,8,2,10,W); f.b(u-2,12,4,2,W);
      f.b(u-5,26,11,2,B); f.b(u-4,28,8,12,k?V:C);
    }
    const top=block(x,y-41,u+1,v+1,14,B,V,C);
    arcade(top[k],64,14,6,!k);arcade(top[1-k],28,14,3,!!k);
    hip(x,y-55,u+4,v+4,20,true);
    banner(x,y-76,false);
  });
  record('bastion',256,168,()=>{
    const x=256,y=168;
    stairs(x,y,24,24,3);
    const walls=block(x,y-6,19,19,42,C,B,W);
    for(let k=0;k<2;k++){
      masonry(walls[k],38,42,!k);
      for(let i of [9,25]) {
        walls[k].b(i,12,4,14,K);walls[k].b(i+1,13,2,12,S);
        walls[k].b(i-1,26,6,1,V);
      }
      walls[k].b(17,3,5,28,M);walls[k].b(18,3,3,25,R);walls[k].b(18,8,3,2,Y);
    }
    const upper=block(x,y-48,23,23,17,B,V,W);
    arcade(upper[0],46,17,4,true);arcade(upper[1],46,17,4,false);
    hip(x,y-65,26,26,34,true);banner(x,y-103);
  });
  for(let k=0;k<4;k++) record('row'+k,256,168,()=>{
    const x=256,y=168,u=k%2?14:28,v=k%2?28:14,h=k<2?27:38;
    diamond(x+4,y+2,u+v+5,(u+v)/2+3,D);
    const sides=block(x,y,u,v,h,C,B,W);
    for(let i=0;i<2;i++){
      const f=sides[i],n=i?2*v:2*u;
      masonry(f,n,h,!i);
      for(let j=4;j<n-4;j+=12) {
        f.b(j,h-16,7,10,K);f.b(j+1,h-15,5,8,A);f.b(j+2,h-14,1,6,T);
        f.b(j-1,h-6,9,2,i?C:W);
        if(h>30){ f.b(j,7,7,9,S);f.b(j+1,8,4,7,i?A:U);f.b(j-1,16,9,1,B); }
      }
      if (i===k%2) {
        f.b(23,h-14,10,14,M); f.b(24,h-13,7,13,K);
        for(let j=0;j<6;j++) f.b(16+4*j,h-19,4,7,j%2?W:k>=2?A:R);
        f.b(16,h-12,24,2,M); f.b(15,h-12,1,12,B); f.b(40,h-12,1,12,M);
      }
    }
    hip(x,y-h,30-(k%2)*14,16+(k%2)*14,19,k>=2);
    chimney(x+(k%2?10:-12),y-h-12);
    if (k%2) bushes(x+14,y+7,6,6,R);
    else crate(x-26,y+2,6);
  });
  record('court',256,168,()=>{
    const x=256,y=168;
    diamond(x,y,94,47,D);diamond(x,y-1,93,46,B);
    diamond(x,y-2,90,45,C);diamond(x,y-2,85,42,F);
    for(const a of [-1,1])for(const b of [-1,1]){
      const dx=22*(a-b),dy=11*(a+b);
      diamond(x+dx,y+dy,35,17,D);diamond(x+dx,y+dy-2,33,16,L);
      diamond(x+dx,y+dy-3,29,14,F);
    }
    for(let i=-6;i<=6;i++) for(const s of [-1,1])
      line(x-44+i,y-22*s,x+44+i,y+22*s,i===-6?B:i===6?W:C);
    for(const [dx,dy] of [[0,-32],[-54,-5],[58,-3],[-36,11],[41,10]]){
      cypress(x+dx,y+dy,ri(21,36),6);bushes(x+dx,y+dy,5,5,Y);
    }
    oval(x,y,19,10,V);oval(x,y-3,19,10,W);oval(x,y-3,15,8,A);
    oval(x,y-2,14,7,U);bar(x-9,y+1,8,T);
    oval(x,y-6,6,3,C);rect(x-2,y-21,5,15,B);rect(x-2,y-21,2,15,W);
    oval(x,y-22,8,4,V);oval(x,y-24,9,4,C);oval(x,y-25,7,3,T);
    for(const a of [-1,1]) for(let j=0;j<=11;j++) {
      const t=j/11;px(x+a*j,y-27-16*t+35*t*t,j%3===0?T:W);
    }
    bushes(x,y+37,8,5,R);
  });
  record('crown',256,185,()=>{
    const x=256,y=185;
    stairs(x,y,60,60,5);
    // Four public galleries and an octagonal copper lantern.
    for(let i=0;i<2;i++) {
      const col=block(x,y-10-i*32,49-12*i,49-12*i,28,i?B:W,V,C);
      col.forEach((f,k)=>{
        arcade(f,98-24*i,28,i?6:8,!k);
        for(let j=10;j<92-24*i;j+=24) {
          f.b(j,1,5,16,M);f.b(j,2,4,12,i?R:A);f.b(j+1,5,2,5,Y);
        }
      });
      block(x,y-38-i*32,52-12*i,52-12*i,5,Y,M,W);
    }
    const top=block(x,y-75,24,24,18,C,B,W);
    top.forEach((f,k)=>arcade(f,48,18,5,!k));
    dome(x,y-93,37,33,true);
    for(const side of [-1,1]) {
      const xx=x+side*81,yy=y+6;
      const col=block(xx,yy,12,12,46,C,B,W);
      col.forEach((f,k)=>{masonry(f,24,46,!k);f.b(10,16,4,16,S);f.b(11,17,2,14,U)});
      block(xx,yy-46,13,13,4,Y,M,C);
      dome(xx,yy-51,19,20,false);
    }
    for(const dx of [-41,41]) {cypress(x+dx,y+32,45,8);bushes(x+dx,y+33,8,7,R)}
    for(let j=0;j<6;j++) diamond(x,y+30+5*j,14,7,j%2?C:W);
    for(let j=0;j<5;j++) diamond(x,y+30+5*j,6,3,M);
    banner(x,y-141,true);
  });
  for(let i=0;i<4;i++)for(let j=0;j<5;j++)
    record('town'+(5*i+j),256,168,()=>carrier(256,168,i&1?-1:1,j-2,false,false,i<2?1:2));
  // Four 4 m addresses between abutments. Deck, near rail and the two
  // temporary gates have exactly the same world pivot and depth is explicit.
  function rail(side) {
    const f=face(256-32-side*10,168-16+side*5,1);
    for(let i=1;i<64;i+=4) {
      f.b(i,-5,2,6,M); f.b(i,-5,1,5,side>0?B:V);
    }
    f.b(0,-6,65,3,K); f.b(0,-6,65,1,side>0?C:B); f.b(0,-5,65,1,M);
    for(let i=0;i<=64;i+=16) {
      const [x,y]=f.p(i,0);
      rect(x-2,y-8,5,10,K);rect(x-1,y-7,3,8,V);rect(x-1,y-7,2,7,B);
      diamond(x,y-8,3,2,K);diamond(x,y-9,3,1,W);
      if(i===0 || i===64){
        rect(x-1,y-15,3,6,K);rect(x-2,y-17,5,6,M);
        rect(x-1,y-16,3,4,side>0?Y:O);rect(x-1,y-15,2,2,W);
        diamond(x,y-17,4,2,K);diamond(x,y-18,3,1,A);px(x,y-20,Y);
      }
    }
  }
  record('span',256,168,()=>{
    const f=face(214,157,1);
    for(let u=0;u<=64;u++) {
      const rise=round(sqrt(max(0,1-((u-32)/24)**2))*9);
      f.b(u,0,1,13-rise,K);f.b(u,1,1,10-rise,S);
      f.b(u,5-rise/2,1,5-rise/2,u%6===0?S:V);
      f.d(u,10-rise,B);
      if(u<10 || u>54){f.d(u,7,B);f.d(u,9,V);}
    }
    f.b(0,0,65,3,M);f.b(0,0,65,1,W);
    const bank=face(278,189,-1);
    bank.b(0,0,21,5,B);bank.b(0,3,21,1,V);
    poly([[214,157],[234,147],[298,179],[278,189]],C,B);
    for(let i=0;i<=64;i++) {
      const plank=face(214+i,157+floor(i/2),-1);
      plank.b(0,0,21,1,i%5===0?B:i%5===1?W:C);
      if (i%5===2) {plank.d(3,V);plank.d(17,V);}
      plank.b(18,0,3,1,B);
      if(i%8===0)plank.b(8,0,5,1,B);
    }
    rail(-1);
  });
  record('rail',256,168,()=>rail(1));
  record('barrier',256,168,()=>{
    for (let s of [-1,1]) {
      const f=face(246+s*29,173+s*14,-1);
      for(let i of [2,17]){f.b(i,-12,3,13,K);f.b(i,-11,1,11,O);}
      f.b(1,-11,20,7,M);f.b(1,-10,20,5,R);
      for (let i=2;i<20;i+=6) for(let j=0;j<4;j++)f.b(i+j,-10+j,2,1,W);
    }
  });
  // A 4 m street is 32 x 16 native pixels. New citizens fit below the
  // eaves and use the same integer pixels as the roofs, including at 2x.
  function commuter(x,y,dir,style,stride) {
    const raise=abs(stride)===2?1:0;
    const b=(a,z,l,h,c)=>rect(x+dir*(a+(dir<0?l-1:0)),y+z-raise,l,h,c);
    const q=(a,z,c)=>px(x+dir*a,y+z-raise,c);
    oval(x+1,y,5,1,V);bar(x-2,y,5,S);
    for(let s of [-1,1]) {
      const col=round((1+abs(stride))*s),leg=dir*s;
      const lift=stride*s>0?1:0;
      line(x+leg,y-5-raise,x+dir*col,y-1-lift,K);
      line(x+leg+1,y-5-raise,x+dir*col+1,y-1-lift,S);
      rect(x+dir*col-1,y-1-lift,3,2,K);px(x+dir*col,y-1-lift,M);
    }
    const arm=round(stride*.72);
    b(2+arm,-8,3,4,K);b(3+arm,-7,2,2,C);
    b(-3,-9,7,7,K);b(-2,-8,5,5,A);b(0,-8,2,4,U);
    b(-2,-5,4,1,M);q(1,-5,Y);
    b(-4-arm,-8,3,5,K);b(-3-arm,-7,2,2,U);q(-3-arm,-5,C);
    if (style===3) {
      b(-6,-10,4,7,K);b(-5,-9,3,5,M);b(-5,-9,3,1,Y);
      b(-4,-7,1,3,O);b(-2,-9,4,1,C);
    }
    b(-3,-14,7,7,K);b(-4,-13,9,5,K);b(-2,-13,6,5,B);
    b(-1,-12,5,4,C);b(2,-12,1,2,K);q(0,-10,O);
    b(-4,-13,3,4,M);q(-2,-10,C);q(-2,-9,M);
    b(-3,-15,6,3,K);b(-3,-14,6,2,M);b(-2,-14,3,1,O);
    if (style===0) {
      b(-3,-17,4,3,K);b(-2,-17,2,2,M);b(-4,-14,7,1,A);
      q(-3,-14,T);q(1,-13,O);b(-2,-8,5,1,R);
    } else if (style===1) {
      b(-5,-14,11,3,K);b(-4,-16,8,3,K);b(-3,-17,6,3,K);
      b(-5,-13,11,1,Y);b(-4,-14,9,1,O);b(-3,-15,7,2,Y);
      b(-2,-16,4,2,C);b(-3,-14,3,1,W);q(5,-13,W);
    } else if (style===2) {
      b(-4,-14,8,2,K);b(-3,-16,5,2,K);b(-3,-15,6,3,A);
      b(-3,-14,7,2,U);b(-2,-15,4,1,T);b(-4,-12,2,4,S);
      b(-3,-10,2,5,A);q(-3,-12,T);b(-1,-8,4,1,W);
    } else {
      b(-4,-14,8,2,K);b(-3,-14,6,2,R);b(-2,-14,5,1,O);q(-2,-14,W);
    }
  }
  for(let s=0;s<4;s++) for(let d=0;d<2;d++) for(let i=0;i<5;i++)
    record('step'+(s*10+d*5+i),256,168,()=>commuter(256,168,d?-1:1,s,i-2));
  return {sprites,palettes};
})();

const fs = require('node:fs');
const path = require('node:path');
const sprites = Tidepost.sprites.sort((a,b)=>b.sh-a.sh||b.sw-a.sw||a.name.localeCompare(b.name,'en'));
const w=1024;
let x=0,y=0,row=0;
for(const s of sprites){
  if(x+s.sw>w){x=0;y+=row;row=0}
  s.x=x;s.y=y;x+=s.sw;row=Math.max(row,s.sh);
}
const h=y+row;
const colors=Object.values(Tidepost.palettes);
const header=Buffer.alloc(20+colors.length*64+sprites.length*40);
let pos=0;
function word(n){ header.writeUInt32LE(n>>>0,pos);pos+=4 }
for(const n of [0x3141524d,w,h,colors.length,sprites.length])word(n);
for(const palette of colors)for(const hex of palette.split(' '))word(parseInt(hex,16));
const pixels=Buffer.alloc(w*h,255);
for(const s of sprites){
  header.write(s.name,pos);pos+=16;
  for(const n of [s.x,s.y,s.sw,s.sh,s.px,s.py])word(n);
  for(let j=0;j<s.sh;j++)pixels.set(s.data.subarray(j*s.sw,(j+1)*s.sw),(s.y+j)*w+s.x);
}
if(pos!==header.length)throw Error('bad header');
const binary=Buffer.concat([header,pixels]);
if(require.main===module) {
  const file=process.argv[2]||path.join(__dirname,'coast.atlas');
  fs.writeFileSync(file,binary);
  console.log({file,width:w,height:h,regions:sprites.length,palettes:colors.length});
}
module.exports=binary;
