import os
from pathlib import Path
import subprocess
import sys
import json
import pytest

ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT))
from configure import DEFAULTS,config_id
@pytest.fixture
def cfg():
    c={**DEFAULTS,'humidity_unit':'percent','raindrop_unit':'percent','water_unit':'depth_cm','rain_sound_unit':'index',
       'rain_dry':0,'rain_wet':100,'sound_quiet':10,'sound_strong':90,
       'warning_cm':20,'high_warning_cm':30,'urgent_cm':40,'overflow_cm':50}
    c['config_id']=config_id(c);return c
@pytest.fixture(scope='session')
def native(tmp_path_factory):
    output=tmp_path_factory.mktemp('native')/'markaz'
    include=ROOT/'firmware/.pio/libdeps/markaz/ArduinoJson/src'
    if not include.exists():pytest.fail('Run python -m platformio pkg install -d firmware before native tests.')
    command=['g++','-std=c++17','-Wall','-Wextra','-Werror','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer',
             '-DOUED_NATIVE','-I'+str(ROOT/'firmware/include'),'-I'+str(include),str(ROOT/'tests/native.cpp'),'-lcrypto','-o',str(output)]
    subprocess.run(command,check=True,capture_output=True,text=True)
    return output
@pytest.fixture
def packet(native,cfg):
    env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'}
    raw=subprocess.check_output([str(native),'snapshot'],env=env,text=True)
    p=json.loads(raw);p['config_id']=config_id(cfg);return p
