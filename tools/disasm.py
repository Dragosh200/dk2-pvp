"""Disassemble game functions by (partial) mangled name: disasm.py [-n MAXINSN] NAME..."""
import sys,os,bisect,struct
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from types_ import pub
import pefile,capstone
pe=pefile.PE(os.environ.get('DK2_DIR','D:/SteamLibrary/steamapps/common/DoorKickers2')+'/DoorKickers2.exe',fast_load=True)
img=pe.get_memory_mapped_image(); B=pe.OPTIONAL_HEADER.ImageBase
pe.parse_data_directories([pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
rf={e.struct.BeginAddress:e.struct.EndAddress for e in pe.DIRECTORY_ENTRY_EXCEPTION}
by={}
for n,a in pub.items(): by.setdefault(a,n)
ad=sorted(by)
def sym(r):
    i=bisect.bisect_right(ad,r)-1; a=ad[i]
    return by[a][:75]+('+%#x'%(r-a) if r!=a else '')
md=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_64); md.detail=True
def dis(r,mx=100000):
    e=rf.get(r) or ad[bisect.bisect_right(ad,r)]
    nx=ad[bisect.bisect_right(ad,r)]
    e=max(e,nx) if nx-r<0x8000 else e
    print('\n#### %s rva=%#x len=%#x'%(by.get(r,'?'),r,e-r))
    for k,i in enumerate(md.disasm(bytes(img[r:e]),r)):
        if k>=mx: break
        c=''
        for o in i.operands:
            if o.type==2 and i.mnemonic in('call','jmp'): c=sym(o.imm) if not r<=o.imm<e else ''
            elif o.type==3 and o.mem.base==capstone.x86.X86_REG_RIP: c=sym(i.address+i.size+o.mem.disp)
        print('%x %s %s%s'%(i.address,i.mnemonic,i.op_str,'  ; '+c if c else ''))
if __name__=='__main__':
    a=sys.argv[1:]; mx=100000
    if a[0]=='-n': mx=int(a[1]); a=a[2:]
    for q in a:
        for n in pub:
            if q in n and n.startswith('?'): dis(pub[n],mx)
