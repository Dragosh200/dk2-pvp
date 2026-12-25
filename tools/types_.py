import sys,os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from pdb_ import *
_D=os.path.dirname(os.path.abspath(__file__)); _C=os.path.join(_D,'db.pkl')
if not os.path.exists(_C): pickle.dump(load(os.environ.get('DK2_DIR','D:/SteamLibrary/steamapps/common/DoorKickers2')+'/DoorKickers2.pdb')[1:],open(_C,'wb'))
pub,T=pickle.load(open(_C,'rb'))
PR={0x10:'char',0x20:'uchar',0x70:'char',0x71:'wchar',0x11:'short',0x21:'ushort',0x72:'short',0x73:'ushort',0x74:'int',0x75:'uint',0x12:'long',0x22:'ulong',0x13:'i64',0x23:'u64',0x76:'i64',0x77:'u64',0x40:'float',0x41:'double',0x30:'bool',3:'void',0x68:'i8',0x69:'u8'}
def tn(i,d=0):
    if i<0x1000: return PR.get(i&0xff,hex(i))+('*' if i>>8 else '')
    if i not in T or d>5: return '?'
    k,b=T[i]
    if k in(0x1504,0x1505): return cstr(b,num(b,16)[1])[0]
    if k==0x1506: return cstr(b,num(b,8)[1])[0]
    if k==0x1507: return cstr(b,12)[0]
    if k==0x1002: return tn(struct.unpack_from('<I',b)[0],d+1)+'*'
    if k==0x1001: return tn(struct.unpack_from('<I',b)[0],d+1)
    if k==0x1503:
        e=struct.unpack_from('<I',b)[0]; return tn(e,d+1)+'[bytes %d]'%num(b,8)[0]
    if k==0x1205:
        t,l,p=struct.unpack_from('<IBB',b); return tn(t,d+1)+':%d@%d'%(l,p)
    if k in(0x1008,0x1009): return 'fn'
    return hex(k)
def fields(fl):
    k,b=T[fl]; o=0
    while o<len(b):
        if b[o]>=0xf0: o+=b[o]&15; continue
        k=struct.unpack_from('<H',b,o)[0]; o+=2
        if k==0x150d: t=struct.unpack_from('<I',b,o+2)[0]; v,o=num(b,o+6); n,o=cstr(b,o); yield('m',v,n,t)
        elif k==0x1502: v,o=num(b,o+2); n,o=cstr(b,o); yield('e',v,n,0)
        elif k==0x1400: t=struct.unpack_from('<I',b,o+2)[0]; v,o=num(b,o+6); yield('base',v,tn(t),t)
        elif k in(0x1401,0x1402): o+=10; _,o=num(b,o); _,o=num(b,o)
        elif k==0x150e: t=struct.unpack_from('<I',b,o+2)[0]; n,o=cstr(b,o+6); yield('s',0,n,t)
        elif k==0x150f: n,o=cstr(b,o+6)
        elif k==0x1510: n,o=cstr(b,o+6)
        elif k==0x1511:
            a=struct.unpack_from('<H',b,o)[0]; o+=6; vo=None
            if (a>>2)&7 in(4,6): vo=struct.unpack_from('<I',b,o)[0]; o+=4
            n,o=cstr(b,o)
            if vo is not None: yield('v',vo,n,0)
        elif k==0x1409: o+=6
        elif k==0x1404: yield from fields(struct.unpack_from('<I',b,o+2)[0]); o+=6
        else: yield('??',k,hex(k),0); return
IDX={}
for i,(k,b) in T.items():
    if k in(0x1504,0x1505):
        if struct.unpack_from('<H',b,2)[0]&0x80: continue
        z,o=num(b,16); IDX[cstr(b,o)[0]]=(i,struct.unpack_from('<I',b,4)[0],z)
    elif k==0x1507:
        if struct.unpack_from('<H',b,2)[0]&0x80: continue
        IDX[cstr(b,12)[0]]=(i,struct.unpack_from('<I',b,8)[0],0)
def show(n,virt=False):
    if n not in IDX: print('!! no',n); return
    i,f,z=IDX[n]; print('=== %s size %#x'%(n,z))
    for a,v,m,t in fields(f):
        if a=='m': print('  +%#x %s : %s'%(v,m,tn(t)))
        elif a=='e': print('  %s = %d'%(m,v))
        elif a=='base': print('  <%s @%#x>'%(m,v))
        elif a=='v' and virt: print('  virt %#x %s'%(v,m))
