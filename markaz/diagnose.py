"""Read-only Markaz startup diagnostics; prints no passwords or radio keys."""
import json
import socket
from urllib.request import urlopen
from serial.tools import list_ports
from configure import load,airtime_seconds

def main():
    print('USB/serial ports:')
    for d in list_ports.comports():print(f'  {d.device}: {d.description} | {d.hwid}')
    c,p=load();print('Mode:', 'SERIAL TEST' if c['test_mode'] else 'LIVE')
    print('LoRa:', 'configured' if c['radio_confirmed'] else 'disabled pending teammate settings')
    if c['radio_confirmed']:print('Worst-case Markaz TX spacing at configured airtime cap: %.1f seconds' % (airtime_seconds(c)*100/c['tx_airtime_percent']))
    print('Markaz broker LAN address:',p['mqtt_host']);print('Dashboard broker address:',c['broker_host'])
    for label,host in [('PC broker',c['broker_host']),('LAN broker',p['mqtt_host'])]:
        try:
            with socket.create_connection((host,c['broker_port']),timeout=3):print(label+': TCP reachable (not an MQTT login test)')
        except OSError as e:print(label+': unreachable:',e)
    try:
        with urlopen(f'http://127.0.0.1:{c["http_port"]}/api/status',timeout=3) as response:d=json.load(response)
        print(json.dumps({k:d.get(k) for k in ('live','markaz_connected','mqtt_connected','last_rejection')},indent=2))
    except OSError as e:print('Dashboard not reachable:',e)
if __name__=='__main__':
    try:main()
    except (ValueError,OSError) as e:print(e);raise SystemExit(1)
