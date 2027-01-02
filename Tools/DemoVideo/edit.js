// node edit.js <folder> [pictures a second]   Captions, track bars, engine sound -> <folder>.mp4 and <folder>_small.mp4 in Saved/DemoVideo.
// Needs ffmpeg and film.sh sounds. Notes: Docs/claude/demo-video.md
process.chdir(require('path').join(__dirname,'../../Saved/DemoVideo'));
const fs=require('fs');const D=process.argv[2]||'full',HZ=+(process.argv[3]||60);const T=JSON.parse(fs.readFileSync(D+'/tel.json'));
// name, caption, top of the bar scale (0 = show revs instead)
const C=[['pivot','1st gear: the right track stops, the left track swings the tank round',8],['pivot_high','The same turn from above',8],['turn3','3rd gear: the right track runs slower, so the tank curves right',20],['close','Close-up of the slower right track',16],['road','Braking hard from 43 km/h',48],['stop','Switching the engine off',0]];
const ts=f=>{const c=Math.floor(f/HZ*100+1e-6);return `${Math.floor(c/360000)}:${String(Math.floor(c/6000)%60).padStart(2,'0')}:${String(Math.floor(c/100)%60).padStart(2,'0')}.${String(c%100).padStart(2,'0')}`};
let base=0,ev=[],list=[],miss=0,rpm=[];const say=(a,b,s,t,l=1)=>ev.push(`Dialogue: ${l},${ts(a)},${ts(b)},${s},,0,0,0,,${t}`);
const box=(x,y,w,h,col,al)=>`{\\an7\\pos(${x},${y})\\bord0\\shad0\\1c&H${col}&\\1a&H${al}&\\p1}m 0 0 l ${w} 0 l ${w} ${h} l 0 ${h}{\\p0}`;
const COL=['30A8FF','FFB45A'],s10=Math.round(HZ/10),st3=Math.max(1,Math.round(HZ/20));
for(const [n,cap,max] of C){const r=T.filter(q=>q[0]===n).slice(0,-1);if(!r.length){console.log('NO',n);continue}
 for(const q of r){const p=`${D}/${n}_${String(q[1]).padStart(4,'0')}_00000.png`;if(fs.existsSync(p))list.push(p);else{miss++;list.push(list[list.length-1])}rpm.push(q[8])}
 const N=r.length,E=base+N,h=Math.round(HZ/10);const sm=(i,k)=>{let s=0,c=0;for(let j=Math.max(0,i-h);j<=Math.min(N-1,i+h);j++){s+=r[j][k];c++}return Math.max(0,s/c)};
 say(base,E,'G',box(0,966,1920,114,'000000','78'),0);say(base,E,'L',`{\\an4\\pos(60,1023)}${cap}`);
 if(max)for(const s of [0,1]){const x=1290+s*300,k=3+s;say(base,E,'T',`{\\an7\\pos(${x},982)\\1c&H${COL[s]}&}${s?'RIGHT':'LEFT'} TRACK`);say(base,E,'G',box(x,1036,260,14,'FFFFFF','B0'),0);
  for(let f=0;f<N;f+=st3){const w=Math.round(260*Math.min(1,sm(f,k)/max));if(w>0)say(base+f,base+Math.min(f+st3,N),'G',box(x,1036,w,14,COL[s],'00'),1)}
  for(let f=0;f<N;f+=s10*2){const v=sm(f,k);say(base+f,base+Math.min(f+s10*2,N),'T',`{\\an9\\pos(${x+260},982)}${Math.round(v)} km/h`)}}
 else for(let f=0;f<N;f+=s10*2)say(base+f,base+Math.min(f+s10*2,N),'T',`{\\an6\\pos(1850,1023)}${Math.round(r[f][8]/10)*10} rpm`);
 console.log(n.padEnd(11),ts(base),'to',ts(E),'L',Math.max(...r.map(q=>q[3])).toFixed(1),'R min',Math.min(...r.map(q=>q[4])).toFixed(1),'max',Math.max(...r.map(q=>q[4])).toFixed(1),'gears',[...new Set(r.map(q=>q[5]))].join(','),'hull rock mm',(Math.max(...r.map(q=>Math.abs(q[11])))*10).toFixed(1));base=E}
say(base-4*HZ,base,'C','{\\an8\\pos(960,14)}T72M1 model by DustyMojito (CC BY 4.0). Terrain: Copernicus DEM (c) DLR / Airbus, EU and ESA; modified Copernicus Sentinel data 2025; (c) OpenStreetMap contributors');
fs.rmSync('seq',{recursive:true,force:true});fs.mkdirSync('seq');list.forEach((p,i)=>fs.linkSync(p,'seq/'+String(i).padStart(5,'0')+'.png'));console.log('frames',list.length,'missing',miss,'seconds',(list.length/HZ).toFixed(1));
const st=(n,sz,o=1)=>`Style: ${n},Segoe UI Semibold,${sz},&H00FFFFFF,&H00FFFFFF,&H96000000,&H96000000,0,0,0,0,100,100,0,0,1,${o},0,7,0,0,0,1`;
fs.writeFileSync('o.ass',`[Script Info]\nScriptType: v4.00+\nPlayResX: 1920\nPlayResY: 1080\n[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n${st('L',40)}\n${st('T',34)}\n${st('G',20,0)}\n${st('C',21,1)}\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n${ev.join('\n')}\n`);
const wav=f=>{const b=fs.readFileSync(f);let o=12;while(b.toString('latin1',o,o+4)!=='data')o+=8+b.readUInt32LE(o+4);const n=b.readUInt32LE(o+4)>>1,a=new Float32Array(n);for(let i=0;i<n&&o+9+i*2<b.length;i++)a[i]=b.readInt16LE(o+8+i*2)/32768;return a};
const I=wav('snd/SFX_Tank_Idle.wav'),A=wav('snd/SFX_Tank_Active.wav'),SR=44100,n=Math.floor(rpm.length/HZ*SR),out=Buffer.alloc(44+n*2);let pi=0,pa=0,R=rpm[0],pk=0;const rd=(a,p)=>{const i=Math.floor(p),f=p-i;return a[i%a.length]*(1-f)+a[(i+1)%a.length]*f};const S=new Float32Array(n);
for(let i=0;i<n;i++){const x=i/SR*HZ,j=Math.floor(x);const w=rpm[j]+((rpm[j+1]??rpm[j])-rpm[j])*(x-j);R+=(w-R)*(1-Math.exp(-1/(SR*.1)));const m=Math.min(1,Math.max(0,(R-850)/700)),g=Math.min(1,R/500);pi=(pi+Math.max(.35,R/800))%I.length;pa=(pa+Math.max(.5,R/1700))%A.length;S[i]=g*Math.min(1,i/(SR*.3))*(rd(I,pi)*Math.sqrt(1-m)*.7+rd(A,pa)*Math.sqrt(m)*1.15);pk=Math.max(pk,Math.abs(S[i]))}
out.write('RIFF',0);out.writeUInt32LE(36+n*2,4);out.write('WAVEfmt ',8);out.writeUInt32LE(16,16);out.writeUInt16LE(1,20);out.writeUInt16LE(1,22);out.writeUInt32LE(SR,24);out.writeUInt32LE(SR*2,28);out.writeUInt16LE(2,32);out.writeUInt16LE(16,34);out.write('data',36);out.writeUInt32LE(n*2,40);for(let i=0;i<n;i++)out.writeInt16LE(Math.round(S[i]/Math.max(pk,1)*.8*32767),44+i*2);fs.writeFileSync('engine.wav',out);
const ff=a=>require('child_process').execFileSync('ffmpeg',['-v','error','-y',...a],{stdio:'inherit'});
ff(['-framerate',''+HZ,'-i','seq/%05d.png','-i','engine.wav','-vf','scale=1920:1080,ass=o.ass,scale=out_color_matrix=bt709:out_range=tv,format=yuv420p','-color_primaries','bt709','-color_trc','bt709','-colorspace','bt709','-c:v','h264_nvenc','-preset','p5','-cq','19','-b:v','0','-c:a','aac','-b:a','160k','-shortest','-movflags','+faststart',D+'.mp4']);
ff(['-i',D+'.mp4','-c:v','h264_nvenc','-preset','p7','-rc','vbr','-b:v','9M','-maxrate','14M','-bufsize','20M','-c:a','aac','-b:a','128k','-movflags','+faststart',D+'_small.mp4']);
