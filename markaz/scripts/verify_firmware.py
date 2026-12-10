"""Build complete live and USB-test branches with synthetic settings, without uploading."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT))
from configure import DEFAULTS,render

def main():
    c={**DEFAULTS,'radio_confirmed':True,'frequency_mhz':868,'haris_enabled':True,
       'humidity_unit':'percent','raindrop_unit':'percent','water_unit':'depth_cm','rain_sound_unit':'index',
       'rain_dry':0,'rain_wet':100,'sound_quiet':10,'sound_strong':90,
       'warning_cm':20,'high_warning_cm':30,'urgent_cm':40,'overflow_cm':50}
    p={'wifi_ssid':'COMPILE_FIXTURE','wifi_password':'COMPILE_FIXTURE','mqtt_host':'192.0.2.1','mqtt_password':'COMPILE_FIXTURE','haris_key_hex':'12'*32}
    reports=ROOT/'reports';reports.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='oued_markaz_compile_') as tmp:
        fw=Path(tmp)/'firmware';shutil.copytree(ROOT/'firmware',fw,ignore=shutil.ignore_patterns('.pio','local_config.h'))
        if (ROOT/'firmware/.pio/libdeps').exists():shutil.copytree(ROOT/'firmware/.pio/libdeps',fw/'.pio/libdeps')
        for role,profile in [('markaz','live'),('haris_link_test','live'),('markaz','usb_test')]:
            configuration=c if profile=='live' else {**c,'test_mode':True,'haris_enabled':False,'radio_confirmed':False,'topic_prefix':'oued/demo/markaz'}
            (fw/'include/local_config.h').write_text(render(configuration,p))
            log=reports/f'{role}_{profile}_build.log'
            with log.open('w') as output:
                output.write('Synthetic compile fixture only. No upload and no regulatory channel authorization implied.\n');output.flush()
                result=subprocess.run([sys.executable,'-m','platformio','run','-d',str(fw),'-e',role,'-j','2'],stdout=output,stderr=subprocess.STDOUT)
            print(role,profile,'PASS' if result.returncode==0 else 'FAIL',flush=True)
            if result.returncode:return result.returncode
    return 0
if __name__=='__main__':raise SystemExit(main())
