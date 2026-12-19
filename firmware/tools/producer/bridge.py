"""Guition P4 USB Producer. Python 3.12 + numpy + av + pyserial + Node 22+."""
import argparse,base64,json,math,os,re,secrets,struct,subprocess,time,wave,zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
import av
os.chdir(Path(__file__).resolve().parent)
pack=struct.pack
def packet(kind,payload=b''):
    h=pack('<IBBHI',0x53564732,7,kind,0,len(payload))
    crc=zlib.crc32(h+bytes(4)+payload)
    out=bytearray(1)
    for p in (h+pack('<I',crc)+payload).split(b'\0'):
        while len(p)>=254:
            out.extend(b'\xff'+p[:254]);p=p[254:]
        out.extend(bytes([len(p)+1])+p)
    return bytes(out)+b'\0',crc

def screen(cue):
    mood,energy,title=cue
    result=json.loads(subprocess.check_output(['node','--no-warnings','scene.mjs',title,str(mood),str(energy if mood!=4 else min(0,energy))],timeout=6))
    assert result['version']==7 and len(result['ids'])==2
    blob=base64.b64decode(result['scene'])
    if len(blob)>65536:raise ValueError('oversize scene')
    p,id=packet(1,blob)
    return p+packet(4)[0],id,result['ids']

def tick(ids,seconds,e):
    def move(node,s,x,y):
        return packet(2,pack('<HH6i',node,0,round(s*65536),0,0,round(s*65536),round(x*65536),round(y*65536)))[0]
    beat=seconds*2
    # A pickup on the last beat, strongest accent on beat one. Rest on the fourth bar.
    pos=int(beat)%16
    s=1+e*(.017 if pos%4==0 else .008 if pos<12 else 0)*math.exp(-6*(beat%1))
    return move(ids[0],s,400*(1-s),218*(1-s))+move(ids[1],1,45*pos,0)+packet(4)[0]

def bank():
    loops=[]
    for name in ['D1','D2','B1','B2','K1','K2']:
        with wave.open(name+'solo.wav','rb') as f:
            assert f.getparams()[:4]==(1,2,48000,384000)
            loops.append(np.frombuffer(f.readframes(384000),'<i2').astype('f').reshape(400,960))
    return np.array(loops)
def weights(cue):
    m,e,_=cue
    w=np.zeros(6,'f')
    if m!=4:
        for i in ((1,3,5),(0,2,4),(0,3,5),(1,3,4))[m][3-e:]:w[i]=.44
    return w
class Mixer:
    def __init__(self,loops,cue):
        self.enc=av.CodecContext.create('libopus','w')
        self.enc.sample_rate=48000;self.enc.format='s16';self.enc.layout='mono';self.enc.bit_rate=96000
        self.enc.options={'vbr':'off','frame_duration':'20'}
        self.enc.open()
        self.loops=loops;self.w=weights(cue);self.idx=0
    def part(self,cue):
        w=weights(cue)
        y=w@self.loops[:,self.idx%400]
        if not np.array_equal(w,self.w):
            y+=(self.w-w)@self.loops[:,self.idx%400]*np.linspace(1,0,960,dtype='f')
        self.w=w
        a=av.AudioFrame.from_ndarray(np.clip(y,-32767,32767).astype('int16')[None,:],format='s16',layout='mono')
        a.sample_rate=48000;a.pts=self.idx*960
        self.idx+=1
        pkt,=self.enc.encode(a)
        return pack('<H',pkt.size)+bytes(pkt)

def port(sn):
    import serial,serial.tools.list_ports
    p,=[p for p in serial.tools.list_ports.comports() if p.vid==0x303a and (p.serial_number or '').replace(':','').upper()==sn]
    s=serial.Serial(None,115200,timeout=0,write_timeout=2)
    s.port,s.dtr,s.rts=p.device,False,False
    s.open()
    print(sn,p.device,flush=True)
    return s

def lines(p):
    left=b''
    def read():
        nonlocal left
        if not p.in_waiting:return []
        *a,left=(left+p.read(p.in_waiting)).split(b'\n')
        left=left[-4096:]
        return [l.decode('utf8','replace').strip() for l in a]
    return read

def run(duration,demo):
    cue=(0,2,'GROOVE')
    loops=bank()
    sc,id,ids=screen(cue)
    offline=screen((4,-1,'STANDBY'))[0]
    with port(os.environ['GUITION_SERIAL'].replace(':','').upper()) as g,port(os.environ['MOSAICO_SERIAL'].replace(':','').upper()) as m,ThreadPoolExecutor(1) as pool:
        gui,mc=lines(g),lines(m)
        t=time.monotonic()
        while not any(re.search(r'svglink \d+ 800 480 music',l) for l in gui()):
            if time.monotonic()-t>6:raise RuntimeError('Guition: open Drawing on USB')
            time.sleep(.02)
        m.write(b'\nproducer on\n')
        t=time.monotonic()
        while not any('@producer 1' in l for l in mc()):
            if time.monotonic()-t>5:raise RuntimeError('Mosaico: producer firmware needed')
            time.sleep(.02)
        print('linked',flush=True)
        heart=shown=t=time.monotonic()
        lastg=lastm=t
        tick_at=lasttap=0
        pending=job=swap=None
        stages=[(3,(0,3,'GROOVE')),(7,(1,3,'NIGHT')),(11,(3,1,'夢'))] if demo else []
        def start():
            return secrets.randbelow(0xfffffffe)+1,Mixer(loops,cue),bytearray(),0,0,None,time.monotonic()
        song,mix,data,sent,have,origin,moved=start()
        g.write(sc)
        seen=False
        try:
            while True:
                now=time.monotonic()
                if duration and now-t>=duration:break
                if now-heart>1:
                    m.write(b'producer on\n');heart=now
                for l in mc():
                    if '@producer 1' in l:lastm=now
                    if a:=re.fullmatch(r'@produce ([0-4]) ([1-3]) ([0-9a-f]{2,96})',l):
                        pending=(int(a[1]),int(a[2]),bytes.fromhex(a[3]).decode())
                        stages.clear()
                for l in gui():
                    if a:=re.search(r'svglink (\d+) 800 480 music',l):
                        lastg=now
                        if int(a[1])==id:
                            if not seen:print('shown',id,flush=True)
                            seen=True
                        elif now-shown>1:g.write(sc);shown=now
                    if re.search(r'svgpick '+str(id)+r'(?: |$)',l) and now-lasttap>.5:
                        m.write(b'producer tap\n');lasttap=now;print('tap',flush=True)
                    if 'packet rejected' in l:print('rejected',flush=True)
                    if a:=re.search(r'svgmusic (\d+) (\d+) (\d+) (\d+)',l):
                        if int(a[1])!=song:continue
                        count,state,ms=map(int,a.groups()[1:])
                        if count>have:have=count;moved=now
                        if state==1:
                            target=now-ms/1000+.09
                            if origin is None:print('playing',round(now-t,2),'s',flush=True)
                            origin=target if origin is None else .8*origin+.2*target
                            if demo:print('ack',count,ms,flush=True)
                        if state==2 and cue[0]!=4:
                            if len(data)<3950000:raise RuntimeError('playback stopped')
                            song,mix,data,sent,have,origin,moved=start()
                if now-min(lastm,lastg)>6:raise RuntimeError('USB heartbeat lost')
                if stages and now-t>stages[0][0]:pending=stages.pop(0)[1]
                if pending and not job and not swap:
                    item=pending;pending=None;job=pool.submit(screen,item)
                if job and job.done():
                    result=job.result();job=None
                    if item[0]==4 or cue[0]==4:
                        if item[0]==4:g.write(packet(65,bytes(8))[0])
                        cue=item;sc,id,ids=result;g.write(sc);shown=now;seen=False
                        song,mix,data,sent,have,origin,moved=start()
                    else:swap=((mix.idx+99)//100*100,item,result,False)
                if cue[0]!=4:
                    clock=max(0,now-origin) if origin is not None else 0
                    until=min(16400, max(72,int(clock*50)+26))
                    while mix.idx<until:
                        if swap and mix.idx==swap[0]:
                            cue=swap[1];swap=(*swap[:3],True)
                        data.extend(mix.part(cue))
                    if swap and swap[3] and clock>=swap[0]/50-.04:
                        sc,id,ids=swap[2];swap=None;seen=False;shown=now;g.write(sc)
                        print('bar switch',round(clock,2),flush=True)
                    if sent>have and now-moved>.8:
                        sent=have;moved=now
                    if sent<len(data):
                        chunk=data[sent:sent+1024]
                        g.write(packet(65,pack('<II',song,sent)+chunk)[0]);sent+=len(chunk)
                    if mix.idx==16400 and have==len(data) and now-moved>.15:
                        g.write(packet(65,pack('<II',song,have))[0]);moved=now
                    if origin is None and now-moved>8:raise RuntimeError('audio did not start')
                    if now>=tick_at and seen:
                        g.write(tick(ids,clock,cue[1]));tick_at=now+.05
                time.sleep(.003)
        finally:
            try:
                g.write(packet(65,bytes(8))[0]+offline)
            finally:
                m.write(b'producer off\n')
            print('closed',flush=True)
if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--seconds',type=float,default=0)
    parser.add_argument('--demo',action='store_true')
    args=parser.parse_args()
    try:run(args.seconds,args.demo)
    except KeyboardInterrupt:pass
