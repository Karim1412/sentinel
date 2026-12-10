"""Configure Markaz only. Raqib remains your teammate's JSON transmitter."""
from __future__ import annotations
import argparse
import getpass
import hashlib
import ipaddress
import json
import math
import os
from pathlib import Path
import secrets
from datetime import datetime, timezone

ROOT=Path(__file__).resolve().parent
DEFAULTS={
    'version':3,'board':'heltec_wifi_lora_32_V3','test_mode':False,
    'radio_confirmed':False,'frequency_mhz':None,'spreading_factor':7,'bandwidth_khz':125,
    'coding_rate':5,'sync_word':18,'preamble_symbols':8,'crc':True,'invert_iq':False,
    'tx_dbm':5,'tx_airtime_percent':1.0,'allow_legacy_json':True,
    'stale_seconds':90,'expected_interval_seconds':None,
    'humidity_unit':'unknown','raindrop_unit':'unknown','water_unit':'unknown','rain_sound_unit':'unknown',
    'rain_dry':None,'rain_wet':None,'sound_quiet':None,'sound_strong':None,
    'sensor_datum_cm':None,'distance_min_cm':2,'distance_max_cm':400,
    'warning_cm':None,'high_warning_cm':None,'urgent_cm':None,'overflow_cm':None,
    'hysteresis_cm':2,'recovery_seconds':60,'history_seconds':120,
    'eta_warning_minutes':10,'eta_high_minutes':5,'eta_urgent_minutes':2,
    'haris_enabled':False,'haris_heartbeat_seconds':60,'tamper_gpio':-1,
    'broker_host':'127.0.0.1','broker_port':1883,'mqtt_username':'oued_markaz','mqtt_username_ui':'oued_ui',
    'mqtt_tls':False,'mqtt_ca_file':'',
    'topic_prefix':'oued/v3/markaz','http_port':8765,
}
UNITS={'humidity_unit':('unknown','adc','percent'),'raindrop_unit':('unknown','adc','percent'),
       'water_unit':('unknown','depth_cm','distance_cm'),'rain_sound_unit':('unknown','dbfs','index')}
def finite(v):return type(v) in (int,float) and math.isfinite(v)
def airtime_seconds(c,length=255):
    # RadioLib 7.1.2 SX126x::getTimeOnAir, explicit-header LoRa, same SF5/6 and LDRO adjustments.
    sf=c['spreading_factor'];symbol=(2**sf)/(c['bandwidth_khz']*1000)
    divisor=4*(sf-2 if symbol>=.016 else sf)
    bits=max(0,8*length+(16 if c['crc'] else 0)-4*sf+(0 if sf in (5,6) else 8)+20)
    symbols=c['preamble_symbols']+8+(6.25 if sf in (5,6) else 4.25)+math.ceil(bits/divisor)*c['coding_rate']
    return symbol*symbols
def validate(c):
    # Backfill settings added after this config file was written (TLS, tamper,
    # UI account). Explicit values in the file always win.
    for k,v in DEFAULTS.items():c.setdefault(k,v)
    if set(DEFAULTS)-set(c):raise ValueError('Configuration is incomplete; run configure_markaz.bat.')
    if c['board']!=DEFAULTS['board'] or c['version']!=3:raise ValueError('This firmware targets Heltec WiFi LoRa32 V3.')
    for k in ('test_mode','radio_confirmed','crc','invert_iq','allow_legacy_json','haris_enabled','mqtt_tls'):
        if type(c[k]) is not bool:raise ValueError('Expected true/false: '+k)
    if type(c['tamper_gpio']) is not int or not -1<=c['tamper_gpio']<=48:raise ValueError('Invalid tamper_gpio (-1 disables it).')
    if c['mqtt_tls'] and c['broker_port']==1883:raise ValueError('MQTT over TLS must not use the plaintext 1883 port; use the broker TLS port (8883).')
    for k in ('mqtt_ca_file','mqtt_username_ui'):
        if not isinstance(c[k],str) or any(ch in c[k] for ch in '\r\n\0'):raise ValueError('Invalid '+k)
    if c['mqtt_tls'] and not c['mqtt_username_ui'].strip():raise ValueError('Dashboard MQTT username is required.')
    for k,allowed in UNITS.items():
        if c[k] not in allowed:raise ValueError('Invalid '+k)
    if c['frequency_mhz'] is not None and not (finite(c['frequency_mhz']) and
            (433<=c['frequency_mhz']<=510 or 863<=c['frequency_mhz']<=928)):
        raise ValueError('Frequency must match the physical Heltec variant: 433–510 or 863–928 MHz.')
    if c['radio_confirmed'] and c['frequency_mhz'] is None:raise ValueError('Confirmed radio requires a frequency.')
    for k,lo,hi in [('spreading_factor',5,12),('coding_rate',5,8),('sync_word',0,255),('preamble_symbols',6,65535),
                    ('tx_dbm',-9,14),('broker_port',1,65535),('http_port',1024,65535)]:
        if type(c[k]) is not int or not lo<=c[k]<=hi:raise ValueError('Invalid '+k)
    if c['bandwidth_khz'] not in (125,250,500):raise ValueError('Supported bandwidth: 125, 250 or 500 kHz.')
    for k,lo,hi in [('stale_seconds',5,180),('tx_airtime_percent',.1,1),('haris_heartbeat_seconds',30,180),
                    ('distance_min_cm',2,100),('distance_max_cm',3,400),('hysteresis_cm',.1,20),
                    ('recovery_seconds',30,600),('history_seconds',60,240)]:
        if not finite(c[k]) or not lo<=c[k]<=hi:raise ValueError('Invalid '+k)
    if c['distance_min_cm']>=c['distance_max_cm']:raise ValueError('Invalid ultrasonic range.')
    if c['expected_interval_seconds'] is not None:
        if not finite(c['expected_interval_seconds']) or not 1<=c['expected_interval_seconds']<=60 or c['stale_seconds']<3*c['expected_interval_seconds']:
            raise ValueError('Stale timeout must cover at least three expected packets (up to 180 s).')
    levels=[c[k] for k in ('warning_cm','high_warning_cm','urgent_cm','overflow_cm')]
    if any(x is not None for x in levels):
        if not all(finite(x) for x in levels) or not 0<levels[0]<levels[1]<levels[2]<levels[3]<=400:
            raise ValueError('Enter all four ordered level thresholds in cm, or leave all null.')
        if c['water_unit']=='unknown':raise ValueError('Confirm water units before enabling warning thresholds.')
        if c['hysteresis_cm']>=min(levels[0],*(levels[i]-levels[i-1] for i in range(1,4))):
            raise ValueError('Hysteresis must be smaller than each level threshold gap.')
    datum=c['sensor_datum_cm']
    if datum is not None and (not finite(datum) or not 0<datum<=c['distance_max_cm']):raise ValueError('Invalid mounting datum.')
    if c['water_unit']=='distance_cm' and levels[3] is not None:
        if datum is None or datum-levels[3]<c['distance_min_cm']+2:raise ValueError('At overflow, retain at least minimum range + 2 cm clearance.')
    for a,b,u in [('rain_dry','rain_wet','raindrop_unit'),('sound_quiet','sound_strong','rain_sound_unit')]:
        x,y=c[a],c[b]
        if x is None and y is None:continue
        if not finite(x) or not finite(y) or x==y or c[u]=='unknown':raise ValueError('Confirm units and both references: '+a+', '+b)
        lo,hi=(-120,0) if c[u]=='dbfs' else (0,4095) if c[u]=='adc' else (0,100)
        if not lo<=x<=hi or not lo<=y<=hi or (a=='sound_quiet' and x>=y):raise ValueError('Invalid reference range: '+a)
    if not 0<c['eta_urgent_minutes']<c['eta_high_minutes']<c['eta_warning_minutes']<=30:
        raise ValueError('ETA warning thresholds must be ordered and within 30 minutes.')
    if c['test_mode'] and c['haris_enabled']:raise ValueError('Serial test mode cannot transmit to Haris.')
    if c['haris_enabled'] and not c['radio_confirmed']:raise ValueError('Confirm the shared radio settings before enabling Haris.')
    if c['haris_enabled'] and airtime_seconds(c)*100/c['tx_airtime_percent']>120:
        raise ValueError('Harris status airtime exceeds this protocol timing budget. Keep Harris disabled for receive-only work, or agree a faster shared radio profile.')
    if c['topic_prefix']!=('oued/demo/markaz' if c['test_mode'] else 'oued/v3/markaz'):raise ValueError('Keep test and live MQTT topics separate.')
    for k in ('broker_host','mqtt_username'):
        if not isinstance(c[k],str) or not c[k].strip() or any(ch in c[k] for ch in '\r\n\0'):raise ValueError('Invalid '+k)
    return c

def config_id(c):
    # Network-only edits preserve the data identity; measurement/policy edits separate history.
    ignore={'config_id','broker_host','broker_port','mqtt_username','mqtt_username_ui','mqtt_tls','mqtt_ca_file','http_port'}
    return hashlib.sha256(json.dumps({k:v for k,v in c.items() if k not in ignore},sort_keys=True).encode()).hexdigest()[:16]

def _link_key(p,name):
    value=p.get(name)
    if not isinstance(value,str):raise ValueError('Missing private '+name+'; run configure_link.py to generate the AES-128 link keys.')
    try:key=bytes.fromhex(value)
    except ValueError:raise ValueError(name+' must be 32 hexadecimal characters (AES-128).')
    if len(key)!=16 or not any(key):raise ValueError(name+' must be 16 nonzero bytes (AES-128). Regenerate with configure_link.py.')
    return key

def validate_private(p):
    for k in ('wifi_ssid','wifi_password','mqtt_host','mqtt_password','mqtt_password_ui'):
        if not isinstance(p.get(k),str) or any(ch in p[k] for ch in '\r\n\0'):raise ValueError('Missing/invalid private '+k+'; run configure_link.py.')
    if not p['wifi_ssid'] or not p['mqtt_host'] or not p['mqtt_password'] or not p['mqtt_password_ui']:raise ValueError('Wi-Fi SSID, computer LAN address, device MQTT password and dashboard MQTT password are required.')
    if p['mqtt_host'].lower() in ('localhost','127.0.0.1','0.0.0.0','::1'):raise ValueError('Markaz needs the computer LAN IP, not localhost.')
    _link_key(p,'link_key_hex')   # Raqib <-> Markaz AES-128 key
    _link_key(p,'haris_key_hex')  # Markaz <-> Harris AES-128 key
    return p

def ensure_link_keys(p,rotate=False):
    """Generate missing (or, with rotate=True, fresh) pairwise AES-128 keys."""
    p=dict(p)
    for name in ('link_key_hex','haris_key_hex'):
        try:_link_key(p,name);valid=True
        except ValueError:valid=False
        if rotate or not valid:p[name]=secrets.token_hex(16)
    return p

def ca_pem(c):
    """Broker CA PEM text for the ESP32 TLS client ('' when TLS is off)."""
    if not c.get('mqtt_tls'):return ''
    rel=c.get('mqtt_ca_file','')
    if not rel:raise ValueError('MQTT TLS is on but no CA file is configured (mqtt_ca_file). Run broker_setup.py, then configure.')
    path=Path(rel)
    if not path.is_absolute():path=ROOT/path
    if not path.is_file():raise ValueError(f'Broker CA file not found: {path}. Run broker_setup.py first.')
    return path.read_text(encoding='utf-8').strip()

def render(c,p):
    validate(c);validate_private(p)
    unit={'unknown':'Unknown','adc':'Adc','percent':'Percent','depth_cm':'DepthCm','distance_cm':'DistanceCm','dbfs':'Dbfs','index':'Index'}
    fields={'soil':'humidity_unit','rain':'raindrop_unit','water':'water_unit','sound':'rain_sound_unit'}
    numeric={'rainDry':'rain_dry','rainWet':'rain_wet','soundQuiet':'sound_quiet','soundStrong':'sound_strong',
             'datum':'sensor_datum_cm','distanceMin':'distance_min_cm','distanceMax':'distance_max_cm',
             'warning':'warning_cm','high':'high_warning_cm','urgent':'urgent_cm','overflow':'overflow_cm',
             'hysteresis':'hysteresis_cm','etaWarning':'eta_warning_minutes','etaHigh':'eta_high_minutes','etaUrgent':'eta_urgent_minutes'}
    lines=['#pragma once','#include "engine.h"','namespace config {','inline oued::Settings settings() { oued::Settings s;']
    lines += [f's.{f}=oued::Unit::{unit[c[k]]};' for f,k in fields.items()]
    lines += [f's.{f}={c[k] if c[k] is not None else "NAN"};' for f,k in numeric.items()]
    lines += [f's.{f}={round(c[k]*1000)}u;' for f,k in {'staleMs':'stale_seconds','recoveryMs':'recovery_seconds','historyMs':'history_seconds'}.items()]
    lines+=['return s; }']
    for f,v in {'RADIO_ENABLED':c['radio_confirmed'] and not c['test_mode'],'TEST_MODE':c['test_mode'],'HARIS_ENABLED':c['haris_enabled'],
                'CRC':c['crc'],'INVERT_IQ':c['invert_iq'],'ALLOW_SERIAL_TEST_JSON':c['test_mode'],'MQTT_TLS':c['mqtt_tls']}.items():lines.append(f'constexpr bool {f}={str(v).lower()};')
    lines.append(f"constexpr int TAMPER_GPIO={c['tamper_gpio']};")
    lines.append('constexpr uint16_t NODE_ID=0x0002; // oued_sec::NODE_MARKAZ')
    for f,v in {'FREQUENCY':c['frequency_mhz'] or 868,'BANDWIDTH':c['bandwidth_khz'],'AIRTIME_PERCENT':c['tx_airtime_percent']}.items():lines.append(f'constexpr float {f}={v};')
    for f,v in {'SF':c['spreading_factor'],'CR':c['coding_rate'],'SYNC':c['sync_word'],'PREAMBLE':c['preamble_symbols'],
                'TX_DBM':c['tx_dbm'],'MQTT_PORT':c['broker_port'],'HARIS_HEARTBEAT_MS':round(c['haris_heartbeat_seconds']*1000)}.items():lines.append(f'constexpr int {f}={v};')
    for f,v in {'CONFIG_ID':config_id(c),'WIFI_SSID':p['wifi_ssid'],'WIFI_PASSWORD':p['wifi_password'],
                'MQTT_HOST':p['mqtt_host'],'MQTT_USER':c['mqtt_username'],'MQTT_PASSWORD':p['mqtt_password'],
                'TOPIC_PREFIX':c['topic_prefix'],'HUMIDITY_UNIT':c['humidity_unit'],'RAIN_UNIT':c['raindrop_unit'],
                'WATER_UNIT':c['water_unit'],'SOUND_UNIT':c['rain_sound_unit']}.items():lines.append(f'constexpr char {f}[]={json.dumps(v,ensure_ascii=True)};')
    lines.append(f'constexpr char MQTT_CA_PEM[]={json.dumps(ca_pem(c),ensure_ascii=True)};')
    lines.append('constexpr uint8_t LINK_KEY_WITH_RAQIB[16]={'+','.join(str(v) for v in _link_key(p,'link_key_hex'))+'};')
    lines.append('constexpr uint8_t LINK_KEY_WITH_HARRIS[16]={'+','.join(str(v) for v in _link_key(p,'haris_key_hex'))+'};')
    lines.append('}')
    return '\n'.join(lines)+'\n'

def render_haris(c,p):
    """Harris-role header: radio profile + its pairwise key only. No Wi-Fi/MQTT secrets."""
    validate(c);validate_private(p)
    lines=['#pragma once','#include <stdint.h>','// Generated by configure.py for ROLE_HARIS builds. No network credentials.','namespace config {']
    for f,v in {'RADIO_ENABLED':c['radio_confirmed'] and not c['test_mode'],'TEST_MODE':False,'HARIS_ENABLED':True,
                'CRC':c['crc'],'INVERT_IQ':c['invert_iq']}.items():lines.append(f'constexpr bool {f}={str(v).lower()};')
    for f,v in {'FREQUENCY':c['frequency_mhz'] or 868,'BANDWIDTH':c['bandwidth_khz'],'AIRTIME_PERCENT':c['tx_airtime_percent']}.items():lines.append(f'constexpr float {f}={v};')
    for f,v in {'SF':c['spreading_factor'],'CR':c['coding_rate'],'SYNC':c['sync_word'],'PREAMBLE':c['preamble_symbols'],
                'TX_DBM':c['tx_dbm'],'HARIS_HEARTBEAT_MS':round(c['haris_heartbeat_seconds']*1000)}.items():lines.append(f'constexpr int {f}={v};')
    lines.append(f"constexpr int TAMPER_GPIO={c['tamper_gpio']};")
    lines.append(f'constexpr char CONFIG_ID[]={json.dumps(config_id(c))};')
    lines.append('constexpr uint16_t NODE_ID=0x0003; // oued_sec::NODE_HARRIS')
    lines.append('constexpr uint8_t LINK_KEY_WITH_HARRIS[16]={'+','.join(str(v) for v in _link_key(p,'haris_key_hex'))+'};')
    lines.append('}')
    return '\n'.join(lines)+'\n'

def save(root,c,p):
    header=render(c,p);haris_header=render_haris(c,p); c={**c,'config_id':config_id(c)}
    stamp=datetime.now(timezone.utc).strftime('%Y%m%d_%H%M%S_%f')
    files={root/'config/local.json':json.dumps(c,indent=2)+'\n',root/'config/private.json':json.dumps(p,indent=2)+'\n',
           root/'firmware/include/local_config.h':header,root/'firmware/include/haris_local_config.h':haris_header}
    for path,text in files.items():
        path.parent.mkdir(parents=True,exist_ok=True)
        if path.exists():path.with_name(path.name+'.'+stamp+'.bak').write_bytes(path.read_bytes())
        tmp=path.with_suffix('.tmp');tmp.write_text(text,encoding='utf-8');os.replace(tmp,path);path.chmod(0o600)
    return c

def load(root=ROOT):
    c={**DEFAULTS,**json.loads((root/'config/local.json').read_text())}
    p={'mqtt_password_ui':'',**json.loads((root/'config/private.json').read_text())}
    validate(c);validate_private(p)
    if c.get('config_id')!=config_id(c):raise ValueError('Configuration edited: run configure.py --regenerate before flashing.')
    return c,p

def main():
    a=argparse.ArgumentParser(description=__doc__)
    a.add_argument('--root',type=Path,default=ROOT);a.add_argument('--network-only',action='store_true')
    a.add_argument('--regenerate',action='store_true');a.add_argument('--demo',action='store_true');a.add_argument('--live',action='store_true')
    args=a.parse_args();root=args.root.resolve()
    c={**DEFAULTS};p={'wifi_ssid':'','wifi_password':'','mqtt_host':'','mqtt_password':'','mqtt_password_ui':''}
    if (root/'config/local.json').exists():c.update(json.loads((root/'config/local.json').read_text()))
    if (root/'config/private.json').exists():p.update(json.loads((root/'config/private.json').read_text()))
    validate(c)  # backfills post-v3 settings before any prompt defaults are read
    p=ensure_link_keys(p)
    if args.regenerate:
        save(root,c,p);print('Header regenerated. Flash Markaz/Harris and restart the server.');return
    def ask(label,default=''):
        answer=input(f'{label} [{"" if default is None else default}]: ').strip()
        return str(default) if not answer and default is not None else answer
    def num(label,key,integer=False):
        text=ask(label,c[key]);c[key]=(int(text,0) if integer else float(text)) if text else None
    def yes(label,old):return ask(label+' (yes/no)','yes' if old else 'no').lower()=='yes'
    print('MARKAZ | Heltec WiFi LoRa32 V3 | Raqib is a separate AES-GCM transmitter')
    if args.demo:
        c.update(test_mode=True,radio_confirmed=False,haris_enabled=False,topic_prefix='oued/demo/markaz',
                 humidity_unit='percent',raindrop_unit='percent',water_unit='depth_cm',rain_sound_unit='index',
                 rain_dry=0,rain_wet=100,sound_quiet=10,sound_strong=90,
                 warning_cm=20,high_warning_cm=30,urgent_cm=40,overflow_cm=50)
        print('SERIAL TEST ONLY: synthetic 20/30/40/50 cm thresholds; LoRa TX/RX disabled.')
    elif not args.network_only:
        if c['test_mode'] or args.live:
            # Never carry synthetic demo thresholds into real operation.
            c.update({k:DEFAULTS[k] for k in (*UNITS,'rain_dry','rain_wet','sound_quiet','sound_strong',
                'warning_cm','high_warning_cm','urgent_cm','overflow_cm','sensor_datum_cm')})
        c.update(test_mode=False,topic_prefix='oued/v3/markaz')
        c['radio_confirmed']=yes('Do you have the complete radio settings from Raqib',c['radio_confirmed'])
        if c['radio_confirmed']:
            for label,key,integer in [('Permitted frequency MHz','frequency_mhz',False),('Spreading factor','spreading_factor',True),
                ('Bandwidth kHz','bandwidth_khz',False),('Coding rate denominator (5 = 4/5)','coding_rate',True),
                ('8-bit sync word (0x12 or decimal 18)','sync_word',True),('Preamble symbols','preamble_symbols',True)]:num(label,key,integer)
            c['crc']=yes('CRC enabled',c['crc']);c['invert_iq']=yes('Inverted IQ',c['invert_iq'])
            num('Raqib send interval in seconds, blank if unknown','expected_interval_seconds')
        for key,allowed in UNITS.items():c[key]=ask(key+' ('+'/'.join(allowed)+')',c[key])
        if c['raindrop_unit']!='unknown':num('Observed dry raindrop value','rain_dry');num('Observed wet raindrop value','rain_wet')
        if c['rain_sound_unit']!='unknown':num('Quiet sound reference, blank if unknown','sound_quiet');num('Strong sound reference, blank if unknown','sound_strong')
        if c['water_unit']=='distance_cm':num('Sensor face height above water zero in cm','sensor_datum_cm')
        if c['water_unit']!='unknown':
            for key in ('warning_cm','high_warning_cm','urgent_cm','overflow_cm'):num(key+' (all four required; blank disables alerts)',key)
        num('Raqib stale timeout seconds (at least 3 packet intervals)','stale_seconds')
        c['haris_enabled']=c['radio_confirmed'] and yes('Enable Markaz status transmission to Haris',c['haris_enabled'])
    num('Enclosure tamper-switch GPIO on Markaz (-1 = none wired)','tamper_gpio',True)
    if c['tamper_gpio'] is None:c['tamper_gpio']=-1
    p['wifi_ssid']=ask('Wi-Fi name (SSID)',p['wifi_ssid'])
    value=getpass.getpass('Wi-Fi password (Enter keeps saved password): ')
    if value:p['wifi_password']=value
    p['mqtt_host']=ask('Computer IPv4 on the same LAN (for Markaz)',p['mqtt_host'])
    c['broker_host']=ask('Broker host for the dashboard on this PC',c['broker_host'])
    c['mqtt_username']=ask('Markaz device MQTT username',c['mqtt_username'])
    c['mqtt_username_ui']=ask('Dashboard MQTT username',c['mqtt_username_ui'])
    c['mqtt_tls']=yes('Use MQTT over TLS (broker_setup.py must have generated certificates)',c['mqtt_tls'])
    if c['mqtt_tls']:
        c['mqtt_ca_file']=ask('Broker CA file (relative to the markaz folder)',c['mqtt_ca_file'] or 'broker/certs/ca.crt')
        if c['broker_port']==1883:c['broker_port']=8883
    num('MQTT port','broker_port',True)
    value=getpass.getpass('Markaz device MQTT password (Enter keeps saved password): ')
    if value:p['mqtt_password']=value
    value=getpass.getpass('Dashboard MQTT password (Enter keeps saved password): ')
    if value:p['mqtt_password_ui']=value
    save(root,c,p)
    print('Saved. Flash ONLY Markaz, then run start_markaz.bat. Raqib firmware is not changed.')
    if not c['radio_confirmed'] and not c['test_mode']:print('Radio disabled pending teammate settings. Raw units are intentionally unconfirmed.')

if __name__=='__main__':
    try:main()
    except (OSError,ValueError,KeyboardInterrupt) as e:print('Configuration not completed:',e);raise SystemExit(1)
