# Minimal MSF/PDB reader: publics + TPI types
import struct,sys,re,pickle
class PDB:
    def __init__(s,p):
        d=s.d=open(p,'rb').read()
        s.bs,_,nb,dsz,_,mp=struct.unpack_from('<6I',d,32)
        n=-(-dsz//s.bs); bl=struct.unpack_from('<%dI'%n,d,mp*s.bs)
        dr=b''.join(d[b*s.bs:(b+1)*s.bs] for b in bl)[:dsz]
        ns=struct.unpack_from('<I',dr)[0]; sz=struct.unpack_from('<%dI'%ns,dr,4); o=4+4*ns; s.st=[]
        for z in sz:
            z=0 if z==0xffffffff else z; k=-(-z//s.bs)
            s.st.append((z,struct.unpack_from('<%dI'%k,dr,o))); o+=4*k
    def s_(s,i):
        z,b=s.st[i]; return b''.join(s.d[x*s.bs:(x+1)*s.bs] for x in b)[:z]
def cstr(b,o):
    e=b.index(0,o); return b[o:e].decode('latin1'),e+1
def num(b,o):
    v=struct.unpack_from('<H',b,o)[0]
    if v<0x8000: return v,o+2
    f={0x8000:'b',0x8001:'h',0x8002:'H',0x8003:'i',0x8004:'I',0x8009:'q',0x800a:'Q'}[v]
    return struct.unpack_from('<'+f,b,o+2)[0],o+2+struct.calcsize(f)
def load(p):
    P=PDB(p); dbi=P.s_(3); h=struct.unpack_from('<iIIHHHHHHiiiiiIiiHHI',dbi)
    symrec=h[7]
    off=64+h[9]+h[10]+h[11]+h[12]+h[13]+h[15]+0
    # optional dbg header is last: section headers stream idx 5
    dbg=struct.unpack_from('<%dH'%(h[15]//2),dbi,64+h[9]+h[10]+h[11]+h[12]+h[13]+h[16])
    sh=P.s_(dbg[5]); secs=[struct.unpack_from('<I',sh,i*40+12)[0] for i in range(len(sh)//40)]
    S=P.s_(symrec); o=0; pub={}; g=[]
    while o<len(S)-4:
        l,k=struct.unpack_from('<HH',S,o)
        if k==0x110e:
            _,a,sec=struct.unpack_from('<IIH',S,o+4); nm,_=cstr(S,o+14)
            if 0<sec<=len(secs): pub[nm]=secs[sec-1]+a
        o+=l+2
    t=P.s_(2); ver,hs,b,e,rb=struct.unpack_from('<5I',t); T={}; o=hs; i=b
    while o<hs+rb:
        l,k=struct.unpack_from('<HH',t,o); T[i]=(k,t[o+4:o+2+l]); o+=l+2; i+=1
    return P,pub,T
