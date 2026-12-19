"""Offline integration test. Never opens USB ports."""
import bridge as b
from unittest.mock import patch
from contextlib import nullcontext
class Wire:
    def __init__(self,data=b''):
        self.data=data
        self.sent=[]
    @property
    def in_waiting(self):return len(self.data)
    def read(self,n):
        data,self.data=self.data[:n],self.data[n:]
        return data
    def write(self,x):
        self.sent.append(x)
        if self is g and len(self.sent)==1:self.data+=self.picks
        if b'producer on' in x:self.data+=b'@producer 1\n'
        if b'producer tap' in x:self.data+=b'@produce 4 1 e5a49c\n'
g=Wire(b'svglink 0 800 480 music\n')
m=Wire()
real=b.screen
def scene(cue):
    result=real(cue)
    if cue[0]==0:
        g.picks=f'svgpick 111 1 1\nsvgpick {result[1]} 1 1\nsvgpick {result[1]} 1 1\n'.encode()
    return result
with patch.dict(b.os.environ, GUITION_SERIAL='A', MOSAICO_SERIAL='B'), patch.object(b,'port',side_effect=[nullcontext(g),nullcontext(m)]),patch.object(b,'screen',scene):
    b.run(2,False)
assert m.sent.count(b'producer tap\n')==1
assert real((4,1,'夜'))[0] in g.sent
assert m.sent[-1]==b'producer off\n'
print('tap, debounce, stop, Japanese title, shutdown OK')
