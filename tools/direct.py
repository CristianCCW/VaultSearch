"""MinGW Release build, run from the clone with python tools/direct.py."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess as sp
import os, re, json

root = Path(__file__).resolve().parents[1]
os.chdir(root)
out = Path("build-direct")
out.mkdir(exist_ok=True)
os.environ.update(TMP=str(out.resolve()), TEMP=str(out.resolve()))
cm = Path("CMakeLists.txt").read_text()
version = re.search(r'project\(VaultSearch VERSION ([\d.]+)',cm)[1]
assets = out/'web_assets.cpp'
rows, arrays = [], []
for file, url, mime in [('index.html','/','html'),('app.js','/app.js','javascript'),('style.css','/style.css','css')]:
    data = Path('web',file).read_bytes()
    var = 'k_'+file.replace('.','_')
    body = '\n'.join(','.join(map(str,data[i:i+16]))+',' for i in range(0,len(data),16))
    arrays.append('const unsigned char '+var+'[]={\n'+body+'\n};')
    rows.append('{"'+url+'","text/'+mime+'; charset=utf-8",reinterpret_cast<const char*>('+var+'),'+str(len(data))+'},')
source = '#include "web_assets.hpp"\nnamespace vs {\n'+'\n'.join(arrays)+'\nconst std::vector<WebAsset>& webAssets(){static const std::vector<WebAsset> a={\n'+'\n'.join(rows)+'\n};return a;}\n}'
if not assets.exists() or assets.read_text()!=source:
    assets.write_text(source)
core = re.search(r'add_library\(vault_core STATIC(.*?)\)',cm,re.S)[1].replace('$'+'{ASSETS}',str(assets)).split()
tests = re.search(r'add_executable\(vault_tests(.*?)\)',cm,re.S)[1].split()
common = ['third_party/monocypher/monocypher.c']+core
flags = ['-O3','-DNDEBUG','-D_WIN32_WINNT=0x0A00','-fstack-protector-strong','-Wa,-muse-unaligned-vector-move']
# simd.cpp supplies GCC target attributes per function, preserving scalar fallback.
headers = [p for d in ['src','tests','third_party'] for p in Path(d).rglob('*') if p.suffix in ('.inc','.hpp','.h')]
stamp = max(p.stat().st_mtime for p in headers+[Path(__file__),Path('CMakeLists.txt')])
commands=[]
def run(cmd):
    commands.append(cmd)
    print(sp.list2cmdline(cmd),flush=True)
    sp.run(cmd,check=True)
def obj(f): return out/(Path(f).name+'.o')
def compile_one(f):
    if f=='desktop':
        dest=out/'desktop.o'
        if not dest.exists() or dest.stat().st_mtime<=max(stamp,Path('src/main.cpp').stat().st_mtime):
            run(['g++','-std=c++20','-Isrc','-pthread','-isystem','third_party/monocypher','-isystem','third_party/json','-isystem','third_party/httplib',
                 '-Wall','-Wextra','-DVS_DESKTOP','-DVS_VERSION="'+version+'"']+flags+['-c','src/main.cpp','-o',str(dest)])
        return
    if obj(f).exists() and obj(f).stat().st_mtime>max(stamp,Path(f).stat().st_mtime): return
    args=['gcc'] if f.endswith('.c') else ['g++','-std=c++20','-Isrc','-pthread']
    for part in ['monocypher','json','httplib']+(['doctest'] if f in tests else []):
        args+=['-isystem','third_party/'+part]
    if f in core: args+=['-Wall','-Wextra','-Wpedantic','-Wshadow','-Wconversion','-Wno-restrict']
    if f in tests: args+=['-DVS_SOURCE_DIR="'+root.as_posix()+'"']
    if f in ('src/main.cpp','src/mcp.cpp'): args+=['-DVS_VERSION="'+version+'"']
    run(args+flags+['-c',f,'-o',str(obj(f))])
with ThreadPoolExecutor(8) as pool:
    list(pool.map(compile_one,common+['src/main.cpp','desktop']+tests))
for name,files in [('vaultsearch',['src/main.cpp']),('vault_tests',tests)]:
    run(['g++','-static','-pthread','-o',str(out/(name+'.exe'))]+[str(obj(f)) for f in common+files]+['-lbcrypt','-lws2_32','-lshell32','-lole32','-luuid'])
res=out/'desktop.res.o'
# The compiler path must not contain spaces for windres, so the resource is compiled from its own folder.
cmd=['windres','-O','coff','-DVS_NUMBERS='+version.replace('.',',')+',0','-DVS_TEXT=\\"'+version+'\\"','desktop.rc',str(res.resolve())]
print(sp.list2cmdline(cmd),flush=True)
sp.run(cmd,check=True,cwd='packaging')
run(['g++','-static','-pthread','-mwindows','-o',str(out/'VaultSearch Desktop.exe')]+[str(obj(f)) for f in common]+[str(out/'desktop.o'),str(res)]+['-lbcrypt','-lws2_32','-lshell32','-lole32','-luuid'])
print('Direct MinGW build complete:', version)
