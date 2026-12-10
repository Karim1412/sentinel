import os
from pathlib import Path
import subprocess
import sys
import json
import pytest

ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT))
from configure import DEFAULTS,config_id

def _select_compiler(workdir):
    candidates=[]
    if os.environ.get('OUED_CXX'):candidates.append(os.environ['OUED_CXX'])
    for name in ('g++','x86_64-w64-mingw32-g++','clang++'):
        import shutil
        found=shutil.which(name)
        if found and found not in candidates:candidates.append(found)
    probe=workdir/'probe.cpp';out=workdir/'probe'
    probe.write_text('#include <algorithm>\nint main(){return std::clamp(1,0,2)-1;}\n')
    for cxx in candidates:
        if subprocess.run([cxx,'-std=c++17',str(probe),'-o',str(out)],capture_output=True,text=True).returncode==0:
            return cxx
    pytest.fail('No C++17 host compiler found (set OUED_CXX).')

@pytest.fixture
def cfg():
    c={**DEFAULTS,'humidity_unit':'percent','raindrop_unit':'percent','water_unit':'depth_cm','rain_sound_unit':'index',
       'rain_dry':0,'rain_wet':100,'sound_quiet':10,'sound_strong':90,
       'warning_cm':20,'high_warning_cm':30,'urgent_cm':40,'overflow_cm':50}
    c['config_id']=config_id(c);return c

@pytest.fixture(scope='session')
def native(tmp_path_factory):
    workdir=tmp_path_factory.mktemp('native')
    output=workdir/'markaz'
    include=ROOT/'firmware/.pio/libdeps/markaz/ArduinoJson/src'
    if not include.exists():pytest.fail('Run python -m platformio pkg install -d firmware before native tests.')
    cxx=_select_compiler(workdir)
    sources=[ROOT/'tests/native.cpp',ROOT.parent/'tests/secure_crypto_host.cpp']
    base=[cxx,'-std=c++17','-Wall','-Wextra','-Werror','-g','-I'+str(ROOT/'firmware/include'),'-I'+str(include)]+[str(s) for s in sources]+['-o',str(output)]
    flag_sets=[['-fsanitize=address,undefined','-fno-omit-frame-pointer'],[]]
    if os.environ.get('OUED_NO_SANITIZE'):
        flag_sets=[[]]
    errors=[]
    for flags in flag_sets:
        result=subprocess.run(base+flags,capture_output=True,text=True)
        if result.returncode==0:return output
        errors.append(result.stderr)
    pytest.fail(f'Native compilation failed with {cxx}:\n{errors[-1]}')

@pytest.fixture
def packet(native,cfg):
    env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'}
    raw=subprocess.check_output([str(native),'snapshot'],env=env,text=True)
    p=json.loads(raw);p['config_id']=config_id(cfg);return p
