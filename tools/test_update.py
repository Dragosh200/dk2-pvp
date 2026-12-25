# End-to-end test of the automatic update against a local server, with throwaway keys. It never starts the game.
# python tools/test_update.py <work dir>
import http.server, os, shutil, socket, subprocess as sp, sys, threading, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); work = os.path.abspath(sys.argv[1]); os.chdir(root)
shutil.rmtree(os.path.join(work, 'run'), ignore_errors=True); w = os.path.join(work, 'run'); os.makedirs(w)
def ps(*a): sp.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', *a], check=True, capture_output=True)
for k in 'good', 'evil': ps('tools/new_key.ps1', '-Key', f'{w}/{k}/k.key', '-Header', f'{w}/{k}/key.h')
state = {'hang': False, 'root': ''}
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        if state['hang']: time.sleep(8); return
        p = state['root'] + s.path
        if '..' in s.path or not os.path.isfile(p): s.send_error(404); return
        d = open(p, 'rb').read(); s.send_response(200); s.send_header('Content-Length', str(len(d))); s.end_headers(); s.wfile.write(d)
    def log_message(s, *a): pass
srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H); srv.daemon_threads = True; port = srv.server_port
threading.Thread(target=srv.serve_forever, daemon=True).start()
def build(ver, port=port, tag=''):
    inc = f'{w}/inc{ver}{tag}'; os.makedirs(inc); shutil.copy('src/loader.cpp', inc); shutil.copy('src/update.h', inc); shutil.copy('src/icon.ico', inc); shutil.copy('src/loader.rc', inc)
    shutil.copy(f'{w}/good/key.h', inc + '/update_key.h'); open(inc + '/version.h', 'w').write(f'#define DK2PVP_VERSION "{ver}"\n')
    open(inc + '/update_config.h', 'w').write(f'#define UPDATE_BASE L"http://127.0.0.1:{port}/"\n#include "update_key.h"\n')
    return inc, sp.Popen([r'.venv\Scripts\python.exe', '-m', 'ziglang', 'c++', '-target', 'x86_64-windows-gnu', '-std=c++17', '-static', '-fno-sanitize=all', '-s', '-DLOADER_TEST',
                     inc + '/loader.cpp', inc + '/loader.rc', '-Wl,--subsystem,windows', '-lgdi32', '-lwinhttp', '-lbcrypt', '-lole32', '-luuid', '-lshell32', '-o', inc + '/loader.exe'])
with socket.socket() as s: s.bind(('127.0.0.1', 0)); dead = s.getsockname()[1]
b = [build('0.1.0'), build('0.2.0'), build('0.1.0', dead, 'dead')]
assert all(p.wait() == 0 for _, p in b); old, new, nosrv = [d + '/loader.exe' for d, _ in b]
def rd(p): return open(p, 'rb').read()
NAMES = 'dk2pvp.dll', 'README.txt', 'dk2pvp.ini', 'loader.exe'
bad = 0
def case(name, want, ver='0.2.0', key='good', loader=old, tamper=None, files=NAMES, hang=False, lock=False, exe='loader.exe', maxt=4):
    global bad
    d = f'{w}/{name}'; inst = d + '/inst'; site = d + '/site'; rel = f'{site}/download/v{ver}'; os.makedirs(inst); os.makedirs(rel); os.makedirs(site + '/latest/download')
    shutil.copy(loader, f'{inst}/{exe}'); open(inst + '/dk2pvp.dll', 'w').write('old dll'); open(inst + '/dk2pvp.ini', 'w').write('my settings'); open(inst + '/CITESTE.txt', 'w').write('old text')
    shutil.copy(new, rel + '/loader.exe')
    for n in 'dk2pvp.dll', 'dk2pvp.ini', 'README.txt': open(f'{rel}/{n}', 'w').write('new ' + n)
    if '..\\evil.txt' in files: open(f'{rel}/../evil.txt', 'w').write('x')
    q = ','.join("'" + f + "'" for f in files)
    sp.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-Command', f"& tools/sign_update.ps1 -Dir '{rel}' -Version {ver} -Key '{w}/{key}/k.key' -Files {q}"], check=True)
    t = rd(rel + '/update.txt')
    if tamper == 'dll': open(rel + '/dk2pvp.dll', 'w').write('virus')
    if tamper == 'manifest': t = t.replace(b'version=0.2.0', b'version=0.3.0')
    open(site + '/latest/download/update.txt', 'wb').write(t); state.update(root=site, hang=hang)
    f = open(inst + '/dk2pvp.dll') if lock else None                     # Python opens without delete sharing: cannot be renamed
    t0 = time.time(); r = sp.run([f'{inst}/{exe}'], timeout=30).returncode; el = time.time() - t0
    log = ''
    for _ in range(50):
        log = open(inst + '/loader.log').read() if os.path.exists(inst + '/loader.log') else ''
        if 'TEST:' in log: break
        time.sleep(.1)
    time.sleep(.2)
    if f: f.close()
    updated = want is None; doc = 'README.txt' if updated else 'CITESTE.txt'      # renamed after v0.1.1
    ok = r == 0 and el < maxt and 'TEST:' in log and rd(inst + '/dk2pvp.ini') == b'my settings' and rd(inst + '/dk2pvp.dll') == (b'new dk2pvp.dll' if updated else b'old dll') \
        and rd(inst + '/' + doc) == (b'new README.txt' if updated else b'old text') and rd(f'{inst}/{exe}') == rd(new if updated else loader) \
        and (want or 'v0.2.0 started after an update') in log and sorted(os.listdir(inst)) == sorted([doc, 'dk2pvp.dll', 'dk2pvp.ini', exe, 'loader.log'])
    bad += not ok; print(('ok  ' if ok else 'FAIL'), f'{el:4.1f}s', name)
    if not ok: print(log, os.listdir(inst))
case('update', None)
case('renamed-loader', None, exe='DK2 PvP.exe')
case('same-version', 'up to date', ver='0.1.0')
case('older-version', 'up to date', ver='0.0.9')
case('wrong-key', 'bad signature', key='evil')
case('changed-manifest', 'bad signature', tamper='manifest')
case('changed-dll', 'download failed or damaged', tamper='dll')
case('path-outside-folder', 'file name not allowed', files=('dk2pvp.dll', '..\\evil.txt', 'loader.exe'))
case('locked-dll', 'cannot replace the files', lock=True)
case('server-down', 'update check failed', loader=nosrv, maxt=6)
case('server-hangs', 'update check failed', hang=True, maxt=6)
# Without a second update in a row: the release claims 0.3.0 but contains a 0.2.0 loader.
case('no-loop', None, ver='0.3.0')
# The single-file download: no DLL next to it, so it installs into <appdata>/DK2-PvP and makes a desktop shortcut.
def setup(name, want=None, key='good', tamper=None, again=False, loader=old, maxt=4):
    global bad
    d = f'{w}/{name}'; site = d + '/site'; rel = f'{site}/download/v0.2.0'; inst = d + '/appdata/DK2-PvP'
    for x in rel, site + '/latest/download', d + '/dl', d + '/appdata', d + '/desk': os.makedirs(x)
    if again: os.makedirs(inst); open(inst + '/dk2pvp.ini', 'w').write('my settings'); open(inst + '/dk2pvp.dll', 'w').write('old dll'); shutil.copy(old, inst + '/loader.exe')
    shutil.copy(loader, d + '/dl/DK2-PvP-Setup.exe'); shutil.copy(new, rel + '/loader.exe')
    for n in 'dk2pvp.dll', 'dk2pvp.ini', 'README.txt': open(f'{rel}/{n}', 'w').write('new ' + n)
    ps('tools/sign_update.ps1', '-Dir', rel, '-Version', '0.2.0', '-Key', f'{w}/{key}/k.key')
    shutil.move(rel + '/update.txt', site + '/latest/download/update.txt')
    if tamper: open(rel + '/dk2pvp.dll', 'w').write('virus')
    state.update(root=site, hang=False); t0 = time.time()
    r = sp.run([d + '/dl/DK2-PvP-Setup.exe'], timeout=30, env={**os.environ, 'DK2PVP_TEST_APPDATA': os.path.abspath(d + '/appdata'), 'DK2PVP_TEST_DESKTOP': os.path.abspath(d + '/desk')}).returncode; el = time.time() - t0
    log = ''
    for _ in range(50):
        log = open(inst + '/loader.log').read() if os.path.exists(inst + '/loader.log') else ''
        if want or 'TEST:' in log: break
        time.sleep(.1)
    time.sleep(.2); lnk = d + '/desk/Door Kickers 2 PvP.lnk'; have = sorted(os.listdir(inst))
    if want: ok = r == 1 and want in log and have == ['loader.log'] and not os.path.exists(lnk)
    else:
        q = sp.run(['powershell', '-NoProfile', '-Command', f"(New-Object -ComObject WScript.Shell).CreateShortcut('{os.path.abspath(lnk)}').TargetPath"], capture_output=True, text=True).stdout.strip()
        ok = r == 0 and 'installed v0.2.0' in log and 'no shortcut' not in log and 'v0.2.0 started after an update' in log and 'TEST:' in log and rd(inst + '/dk2pvp.dll') == b'new dk2pvp.dll' and rd(inst + '/loader.exe') == rd(new) \
            and rd(inst + '/dk2pvp.ini') == (b'my settings' if again else b'new dk2pvp.ini') and have == sorted([*NAMES, 'loader.log']) and os.path.exists(lnk) and os.path.samefile(q, inst + '/loader.exe')
    ok = ok and el < maxt and os.listdir(d + '/dl') == ['DK2-PvP-Setup.exe']
    bad += not ok; print(('ok  ' if ok else 'FAIL'), f'{el:4.1f}s', name)
    if not ok: print(r, log, have, os.listdir(d + '/desk'))
setup('setup')
setup('setup-repair', again=True)
setup('setup-wrong-key', 'bad signature', key='evil')
setup('setup-changed-dll', 'download failed or damaged', tamper='dll')
setup('setup-server-down', 'cannot reach the download page', loader=nosrv, maxt=17)
print('UPDATE TEST', 'FAILED' if bad else 'OK'); sys.exit(bad != 0)
