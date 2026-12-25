"""Writes the deploy slots of every map of the game for src/test_zones.cpp:
   python tools/deploy_maps.py > build/maps.txt ; build/test_zones.exe < build/maps.txt"""
import os,re,sys,zipfile
D=os.environ.get('DK2_DIR','D:/SteamLibrary/steamapps/common/DoorKickers2')+'/data'   # DK2_DIR: the game's folder
SLOT=re.compile(rb'<Entity template="(Deploy Slot[^"]*)" id="(\d+)" pos="([-\d.e]+) [-\d.e]+ ([-\d.e]+)"')
def files():
    for r,_,fs in os.walk(D):
        for f in fs:
            p=os.path.join(r,f)
            if f.endswith('.xml'): yield p,open(p,'rb').read()
            elif f.endswith('.zip'):
                z=zipfile.ZipFile(p)
                for n in z.namelist():
                    if n.endswith('.xml'): yield p+'/'+n,z.read(n)
n=0
for name,b in files():
    if b'<Entity template="Deploy Slot' not in b: continue
    m=SLOT.findall(b)
    if len(m)<2 or len({i for _,i,_,_ in m})<len(m): continue       # repeated ids: pieces for the map generator, not a map
    n+=1; print('map'); print('\n'.join('%s %s %s %d'%(i.decode(),x.decode(),z.decode(),t in(b'Deploy Slot',b'Deploy Slot - Mandatory')) for t,i,x,z in m)); print('end')
print(n,'maps',file=sys.stderr)
