"""Upload one explicitly selected Heltec V3 role; never flashes Raqib."""
import argparse
from pathlib import Path
import subprocess
import sys
from configure import ROOT,load,render,render_haris

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--port',required=True)
    p.add_argument('--role',choices=['markaz','haris_link_test','haris'],default='markaz')
    p.add_argument('--signed',action='store_true',help='Flash the Secure Boot signed image (build first; see security/flash_signed.py).')
    a=p.parse_args();c,private=load()
    header=ROOT/'firmware/include/local_config.h'
    if not header.exists() or header.read_text()!=render(c,private):raise ValueError('Regenerate the configuration before uploading.')
    if a.role.startswith('haris'):
        haris_header=ROOT/'firmware/include/haris_local_config.h'
        if not haris_header.exists() or haris_header.read_text()!=render_haris(c,private):raise ValueError('Regenerate the Harris configuration before uploading.')
    if a.role.startswith('haris') and (c['test_mode'] or not c['radio_confirmed']):raise ValueError('Harris requires confirmed live radio settings.')
    from serial.tools import list_ports
    devices={d.device.lower():d for d in list_ports.comports()}
    device=devices.get(a.port.lower())
    if device is None:raise ValueError('Port not found. Run diagnose.bat to list connected devices.')
    if 'BTHENUM' in device.hwid.upper() or 'BLUETOOTH' in device.description.upper():raise ValueError('This is a Bluetooth serial port, not the USB-connected board.')
    if a.signed:
        print(f'Flashing SIGNED {a.role} image to {a.port}. Close any monitor using this port.',flush=True)
        return subprocess.call([sys.executable,str(ROOT.parent/'security/flash_signed.py'),'--role',a.role,'--port',a.port])
    print(f'Uploading {a.role} to {a.port}. Close any monitor using this port.',flush=True)
    return subprocess.call([sys.executable,'-m','platformio','run','-d',str(ROOT/'firmware'),'-e',a.role,'-t','upload','--upload-port',a.port])
if __name__=='__main__':
    try:raise SystemExit(main())
    except (ValueError,OSError) as e:print('Upload not started:',e);raise SystemExit(1)
