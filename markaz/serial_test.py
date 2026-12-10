"""Send synthetic Raqib samples over USB to Markaz's explicitly enabled test firmware."""
import argparse
import json
import math
import secrets
import time
import serial
from configure import load

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--port',required=True)
    p.add_argument('--seconds',type=int,default=300);p.add_argument('--scenario',choices=['rising','stable','overflow','invalid'],default='rising')
    a=p.parse_args();c,_=load()
    if not c['test_mode']:raise ValueError('Run configure_markaz.bat --demo and flash Markaz first. Live firmware refuses USB test injection.')
    if not 5<=a.seconds<=3600:raise ValueError('Duration must be 5–3600 seconds.')
    boot=secrets.token_hex(4)
    print('TEST FIXTURE: simulated sensor values; no LoRa/Haris transmissions. Ctrl+C stops.')
    with serial.Serial(a.port,115200,timeout=.1) as ser:
        time.sleep(2);start=time.monotonic();seq=0;next_sample=0.
        while (elapsed:=time.monotonic()-start)<a.seconds:
            if elapsed>=next_sample:
                seq+=1;level=10+elapsed*.15 if a.scenario=='rising' else 10 if a.scenario=='stable' else 52 if a.scenario=='overflow' else None
                data={'humidity':65,'raindrop':70 if a.scenario!='stable' else 0,'water_level':round(level,2) if level is not None else None,
                      'rain_sound':72 if a.scenario!='stable' else 10,'boot':boot,'seq':seq,'ms':int(elapsed*1000),'age_ms':0}
                ser.write(('TEST '+json.dumps(data,separators=(',',':'))+'\n').encode());next_sample=elapsed+5
                print(f'{int(elapsed):3}s | TEST water_level={data["water_level"]}',flush=True)
            line=ser.readline().decode(errors='replace').strip()
            if line:print(line,flush=True)
            time.sleep(.02)
if __name__=='__main__':
    try:main()
    except KeyboardInterrupt:print('Test stopped. Source becomes stale after the configured timeout.')
    except (OSError,ValueError) as e:print('Test not started:',e);raise SystemExit(1)
