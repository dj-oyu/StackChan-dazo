import path from 'node:path'
import {pathToFileURL} from 'node:url'
import fs from 'node:fs'
const {render,png}=await import(pathToFileURL(path.resolve(process.env.GUITION_ROOT||import.meta.dirname,'signage/tool/draw.mjs')))
const [title,mood,energy,preview]=process.argv.slice(2)
const escape=s=>s.replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;')
const [paper,ink,accent]=[['#fe552d','#191515','#fff1c3'],['#cee4d6','#0e3439','#fa6831'],['#ffe343','#181531','#e94770'],['#231947','#ede6ff','#7fb4ff'],['#202027','#eeeef2','#939399']][+mood]
const offline=mood==='4' && energy==='-1'
const label=offline?'USB OFF':['FUNK','CHILL','POP','DREAM','PAUSE'][+mood]
const txt=(x,y,size,word,color=ink,anchor='start',extra='')=>'<text x="'+x+'" y="'+y+'" font-size="'+size+'" fill="'+color+'" text-anchor="'+anchor+'" '+extra+'>'+escape(word)+'</text>'
const rect=(x,y,w,h,c)=>'<rect x="'+x+'" y="'+y+'" width="'+w+'" height="'+h+'" fill="'+c+'"/>'
const motion=body=>'<g><animateTransform attributeName="transform" type="translate" values="0 0;1 0;0 0" dur="1s" repeatCount="indefinite"/>'+body+'</g>'
let size=Math.min(179,Math.floor(675/Array.from(title).reduce((v,ch)=>v+(/[ -~]/.test(ch)?0.69:1),0)))
let svg='<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 800 480">'+rect(0,0,800,480,paper)
svg+=txt(40,54,24,'MOSAICO   /   PRODUCER')+txt(760,54,24,label+'    120 BPM',ink,'end')+rect(40,76,720,3,ink)
svg+=motion(txt(400,218+size*.36,size,title,ink,'middle','font-weight="bold"'))
for(let i=0;i<16;i++) svg+=rect(40+i*45,359,38,i%4?6:14,ink)
svg+=motion(rect(40,337,38,15,accent))
svg+=txt(40,430,22,offline?'PC  /  start.cmd':'TAP  /  テキスト入力')+txt(625,430,21,'MIX',ink,'end')
for(let i=0;i<3;i++)svg+=rect(648+i*26,415-i*6,17,16+i*6,i<energy?ink:accent)
svg+='</svg>'
const r=await render({tool:'robot_draw',input:{svg}},[0])
if(!r.info.ok) throw Error(r.info.why)
let blob=r.blob, n=blob.readUInt32LE(0), start=16+((n+3)&~3)
if(preview) fs.writeFileSync(preview,png(800,480,r.frame(0,0)))
let ids=Array.from({length:blob.readUInt32LE(4)},(_,i)=>blob.readUInt16LE(start+i*r.info.sizes[1]))
console.log(JSON.stringify({ids,version:r.info.sizes[0],scene:blob.subarray(16,n+16).toString('base64')}))
