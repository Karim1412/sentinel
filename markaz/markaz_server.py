"""Local gateway/dashboard: records and displays results computed on the Markaz ESP32."""
from __future__ import annotations
import argparse
import csv
from copy import deepcopy
from datetime import datetime,timezone
from http.server import BaseHTTPRequestHandler,ThreadingHTTPServer
import hashlib
import io
import json
import math
from pathlib import Path
import secrets
import sqlite3
import ssl
import threading
import time
from urllib.parse import urlsplit
import paho.mqtt.client as mqtt
from configure import ROOT,load,finite,config_id

ALERTS={'UNKNOWN','MONITORING','WARNING','HIGH_WARNING','URGENT','OVERFLOW'}
WATER_STATUSES={'waiting_for_raqib','raqib_stale','water_units_required','mounting_datum_required',
 'invalid_water_measurement','overflow_threshold_required','threshold_reached','collecting_history',
 'unstable_trend','falling_level','no_sustained_rise','beyond_30_minute_projection','conditional_projection'}
def utc():return datetime.now(timezone.utc).isoformat()
def bounded(v,lo,hi,nullable=False):return (v is None and nullable) or (finite(v) and lo<=v<=hi)
def integer(v,lo=0,hi=2**53-1):return type(v) is int and lo<=v<=hi
def fail_if(condition,reason):
    if condition:raise ValueError(reason)
def validate_packet(p,c):
    fail_if(not isinstance(p,dict),'not_an_object')
    fail_if(p.get('schema_version')!=3 or p.get('station_id')!='markaz','wrong_schema_or_station')
    fail_if(p.get('config_id')!=config_id(c),'configuration_mismatch_reflash_markaz')
    fail_if(type(p.get('test_fixture')) is not bool or p['test_fixture']!=c['test_mode'],'test_live_mismatch')
    for key in ('boot_id','report_seq','uptime_ms','computed_uptime_ms'):fail_if(not integer(p.get(key)),'invalid_'+key)
    fail_if(p['boot_id']==0 or not 0<=p['uptime_ms']-p['computed_uptime_ms']<=2000,'stalled_snapshot')
    for key in ('link','raw','units','rain','water','alert','haris'):fail_if(not isinstance(p.get(key),dict),'missing_'+key)
    l,raw,r,w,a,h=(p[k] for k in ('link','raw','rain','water','alert','haris'))
    fail_if(type(l.get('fresh')) is not bool or type(l.get('radio_ready')) is not bool,'invalid_link')
    fail_if(l.get('transport')!=('USB_TEST' if c['test_mode'] else 'LoRa'),'wrong_transport')
    fail_if(l.get('integrity') not in {'aes128_gcm_authenticated','serial_test_json_unverified','legacy_json_unverified'},'unknown_input_integrity')
    for k in ('accepted','rejected'):fail_if(not integer(l.get(k)),'invalid_packet_counter')
    for k in ('last_epoch','last_counter','missing_packets'):
        if k in l:fail_if(not integer(l.get(k)),'invalid_'+k)
    for k in ('key_fingerprint_raqib','key_fingerprint_haris'):
        if k in l:
            v=l.get(k);fail_if(not (isinstance(v,str) and len(v)==8 and all(ch in '0123456789abcdef' for ch in v)),'invalid_'+k)
    for k in ('tamper_markaz','tamper_raqib'):
        if k in l:fail_if(type(l.get(k)) is not bool,'invalid_'+k)
    fail_if(not bounded(l.get('sensor_age_ms'),0,2**53-1,True),'invalid_source_age')
    fail_if(l['fresh'] and (l['sensor_age_ms'] is None or l['sensor_age_ms']>c['stale_seconds']*1000),'inconsistent_freshness')
    for field,setting in [('humidity','humidity_unit'),('raindrop','raindrop_unit'),('water_level','water_unit'),('rain_sound','rain_sound_unit')]:
        fail_if(p['units'].get(field)!=c[setting],'unit_mismatch')
        unit=c[setting];lo,hi=(-120,0) if unit=='dbfs' else (0,4095) if unit=='adc' else (0,100) if unit in ('percent','index') else (0,400) if unit in ('depth_cm','distance_cm') else (-1e6,1e6)
        fail_if(not bounded(raw.get(field),lo,hi,True),'invalid_'+field)
        fail_if(not l['fresh'] and raw.get(field) is not None,'stale_raw_value')
    fail_if(r.get('plate_state') not in {'unknown','dry_like','wet_like'},'invalid_rain_state')
    fail_if(r.get('rainfall_mm_h') is not None or r.get('intensity_class') is not None or r.get('calibrated_rain_intensity') is not False,'unsupported_rain_intensity')
    for k in ('wetness_index','sound_activity_index'):fail_if(not bounded(r.get(k),0,100,True),'invalid_relative_index')
    fail_if(r.get('activity') not in {'unavailable','dry_plate','low','elevated','strong'},'invalid_sound_activity')
    fail_if(w.get('status') not in WATER_STATUSES or w.get('computed_on')!='markaz_esp32' or
            w.get('method')!='robust_constant_rise_projection' or w.get('uses_rainfall_intensity') is not False,'invalid_water_method')
    for k in ('level_cm','freeboard_cm','rise_cm_per_min','eta_minutes','fit_rmse_cm','overflow_cm'):
        fail_if(w.get(k) is not None and not finite(w[k]),'invalid_'+k)
    fail_if(w.get('overflow_cm')!=c['overflow_cm'],'overflow_threshold_mismatch')
    if w.get('level_cm') is not None:
        fail_if(not l['fresh'] or raw['water_level'] is None or c['water_unit']=='unknown','level_without_measurement')
        expected=raw['water_level'] if c['water_unit']=='depth_cm' else (c['sensor_datum_cm']-raw['water_level']) if c['sensor_datum_cm'] is not None else math.nan
        fail_if(not bounded(w['level_cm'],0,400) or not finite(expected) or abs(w['level_cm']-expected)>.05,'invalid_level_conversion')
        if c['overflow_cm'] is not None:
            fail_if(not finite(w.get('freeboard_cm')) or abs(w['freeboard_cm']-(c['overflow_cm']-w['level_cm']))>.05,'invalid_freeboard')
    if w.get('eta_minutes') is not None:
        fail_if(not bounded(w['eta_minutes'],0,30) or not finite(w.get('level_cm')),'invalid_eta')
        if w['status']=='threshold_reached':fail_if(w['eta_minutes']!=0 or w['freeboard_cm']>0,'false_overflow')
        elif w['status']=='conditional_projection':
            fail_if(not finite(w.get('rise_cm_per_min')) or w['rise_cm_per_min']<=.2 or w['freeboard_cm']<=0 or
                abs(w['eta_minutes']-w['freeboard_cm']/w['rise_cm_per_min'])>.05,'invalid_projection')
        else:raise ValueError('eta_status_mismatch')
    else:fail_if(w['status'] in {'threshold_reached','conditional_projection'},'missing_eta')
    fail_if(a.get('status') not in ALERTS or a.get('observed_status') not in ALERTS,'invalid_alert')
    for k in ('held','fresh'):fail_if(type(a.get(k)) is not bool,'invalid_alert_flag')
    fail_if(a.get('road_relay_command') is not None,'unexpected_relay_command')
    fail_if(a['fresh'] and (not l['fresh'] or w.get('level_cm') is None),'alert_without_valid_water')
    if a['observed_status']=='OVERFLOW':fail_if(w['status']!='threshold_reached','alert_without_measured_overflow')
    if w['status']=='threshold_reached':fail_if(a['status']!='OVERFLOW' or a['observed_status']!='OVERFLOW','overflow_was_downgraded')
    fail_if(h.get('enabled')!=c['haris_enabled'] or type(h.get('receipt_confirmed')) is not bool,'invalid_haris_state')
    for k in ('sent_sequence','acknowledged_sequence'):fail_if(not integer(h.get(k)),'invalid_haris_sequence')
    if h['receipt_confirmed']:fail_if(not h['sent_sequence'] or h['sent_sequence']!=h['acknowledged_sequence'],'wrong_haris_ack')
    for k in ('display_confirmed','voice_confirmed'):
        fail_if(h.get(k) is not None and type(h[k]) is not bool,'invalid_haris_confirmation')
        fail_if(h.get(k) is True and not h['receipt_confirmed'],'execution_without_receipt')
    return p

GENESIS_HASH='0'*64

def _chain_hash(prev,base):
    return hashlib.sha256((prev+json.dumps(base,sort_keys=True,ensure_ascii=False)).encode()).hexdigest()

def _tail_chain_hash(path):
    try:
        lines=[line for line in Path(path).read_text(encoding='utf-8').splitlines() if line.strip()]
        if lines:
            last=json.loads(lines[-1]);value=last.get('hash')
            if isinstance(value,str) and len(value)==64:return value
    except (OSError,ValueError,TypeError):
        pass
    return GENESIS_HASH

def verify_chain_file(path,public_key=None):
    """Verify a hash-chained JSONL record file (audit log or trust receipts)."""
    path=Path(path);result={'valid':True,'count':0,'signed':False,'error':None}
    if not path.is_file():return result
    prev=GENESIS_HASH
    try:
        for line in path.read_text(encoding='utf-8').splitlines():
            if not line.strip():continue
            record=json.loads(line);result['count']+=1
            base={k:v for k,v in record.items() if k not in ('prev_hash','hash','signature','signer_fingerprint')}
            if record.get('prev_hash')!=prev or record.get('hash')!=_chain_hash(prev,base):
                result.update(valid=False,error=f"hash_mismatch_at_record_{result['count']}");return result
            signature=record.get('signature')
            if signature:
                result['signed']=True
                if public_key is None:
                    result.update(valid=False,error=f"signature_without_public_key_at_record_{result['count']}");return result
                from cryptography.exceptions import InvalidSignature
                public_key.verify(bytes.fromhex(signature),bytes.fromhex(record['hash']))
            prev=record['hash']
    except Exception as e:
        result.update(valid=False,error=str(e))
    return result

def verify_audit_chain(path):
    return verify_chain_file(path)

class AuditLog:
    """Append-only, hash-chained JSON-lines security audit trail (never passwords)."""
    def __init__(self,path):
        self.path=Path(path) if path else None;self.lock=threading.Lock()
        self.last_hash=_tail_chain_hash(self.path) if self.path else GENESIS_HASH
    def write(self,event,**fields):
        if not self.path:return
        record={'at_utc':utc(),'event':event,**fields}
        try:
            with self.lock:
                record_hash=_chain_hash(self.last_hash,record)
                full={'prev_hash':self.last_hash,**record,'hash':record_hash}
                self.path.parent.mkdir(parents=True,exist_ok=True)
                with self.path.open('a',encoding='utf-8') as stream:stream.write(json.dumps(full)+'\n')
                self.last_hash=record_hash
        except OSError as e:
            print(f'Security audit write failed: {e}',flush=True)

class Store:
    def __init__(self,c,db,audit_path=None,receipts_path=None):
        self.config=c;self.lock=threading.RLock();self.pending={};self.latest=None
        base=Path(db).parent
        self.audit=AuditLog(audit_path if audit_path is not None else base/'security_audit.jsonl')
        self.receipts_path=Path(receipts_path) if receipts_path is not None else base/'trust_receipts.jsonl'
        self.receipts=[];self._receipt_prev=GENESIS_HASH;self._last_alert_key=None
        self._signing_key,self._public_key,self._signer_fp=self._load_or_create_signer(base)
        self._load_receipts()
        self.received_at=0.;self.rtt=0.;self.mqtt_connected=False
        self.accepted=0;self.rejected=0;self.reason=None;self.identity=None;self.retired_boots=[]
        self.db=sqlite3.connect(str(db),check_same_thread=False)
        self.db.execute('PRAGMA journal_mode=WAL')
        self.db.execute('CREATE TABLE IF NOT EXISTS readings(config TEXT,boot INTEGER,packet INTEGER,at_utc TEXT,payload TEXT,PRIMARY KEY(config,boot,packet))')
        self.db.commit()
    @staticmethod
    def _load_or_create_signer(parent):
        """Ed25519 checkpoint signer kept beside the runtime DB (never in git)."""
        try:
            from cryptography.hazmat.primitives import serialization
            from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
        except Exception:
            return None,None,None
        try:
            parent=Path(parent);parent.mkdir(parents=True,exist_ok=True)
            key_path=parent/'receipt_signing_key.pem';pub_path=parent/'receipt_signing_public.pem'
            if key_path.is_file():
                private=serialization.load_pem_private_key(key_path.read_bytes(),password=None)
            else:
                private=Ed25519PrivateKey.generate()
                key_path.write_bytes(private.private_bytes(serialization.Encoding.PEM,serialization.PrivateFormat.PKCS8,serialization.NoEncryption()))
                try:key_path.chmod(0o600)
                except OSError:pass
            public=private.public_key()
            pub_pem=public.public_bytes(serialization.Encoding.PEM,serialization.PublicFormat.SubjectPublicKeyInfo)
            pub_path.write_bytes(pub_pem)
            return private,public,hashlib.sha256(pub_pem).hexdigest()[:16]
        except Exception:
            return None,None,None
    def _load_receipts(self):
        self._receipt_prev=_tail_chain_hash(self.receipts_path)
        try:
            for line in self.receipts_path.read_text(encoding='utf-8').splitlines():
                if line.strip():self.receipts.append(json.loads(line))
            self.receipts=self.receipts[-100:]
        except (OSError,ValueError):
            self.receipts=[]
    def _maybe_receipt(self,p):
        a=p['alert'];l=p['link'];h=p['haris']
        key=(p['boot_id'],a['status'],a['observed_status'],a['held'],a['fresh'])
        if key==self._last_alert_key:return
        self._last_alert_key=key
        base={'event':'alert_decision','at_utc':utc(),'boot_id':p['boot_id'],'report_seq':p['report_seq'],
              'config_id':p['config_id'],'firmware_version':p.get('firmware_version'),
              'source':{'node_id':1,'epoch':l.get('last_epoch'),'counter':l.get('last_counter')},
              'verification':{'integrity':l.get('integrity'),'accepted':l.get('accepted'),'rejected':l.get('rejected'),
                               'missing_packets':l.get('missing_packets'),'last_error':l.get('last_error'),
                               'fresh':l.get('fresh'),'tamper_raqib':l.get('tamper_raqib'),'tamper_markaz':l.get('tamper_markaz')},
              'decision':{'status':a['status'],'observed_status':a['observed_status'],'held':a['held'],'fresh':a['fresh'],
                          'reason':a.get('reason'),'voice_id':a.get('voice_id')},
              'delivery':{'status':h.get('status'),'sent_sequence':h.get('sent_sequence'),
                          'acknowledged_sequence':h.get('acknowledged_sequence'),'receipt_confirmed':h.get('receipt_confirmed')}}
        record_hash=_chain_hash(self._receipt_prev,base)
        signature=self._signing_key.sign(bytes.fromhex(record_hash)).hex() if self._signing_key else None
        record={'prev_hash':self._receipt_prev,'hash':record_hash,'signature':signature,'signer_fingerprint':self._signer_fp,**base}
        try:
            self.receipts_path.parent.mkdir(parents=True,exist_ok=True)
            with self.receipts_path.open('a',encoding='utf-8') as stream:stream.write(json.dumps(record)+'\n')
        except OSError as e:
            print(f'Trust receipt write failed: {e}',flush=True);return
        self._receipt_prev=record_hash;self.receipts.append(record);self.receipts=self.receipts[-100:]
        self.audit.write('trust_receipt_created',receipt_hash=record_hash,signed=bool(signature))
    def verify_receipt_chain(self):
        return verify_chain_file(self.receipts_path,public_key=self._public_key)
    def _trust_state(self,p,connected,live):
        if not p:return {'state':'UNKNOWN','reasons':['no_data'],'integrity':None,'tamper_raqib':False,'tamper_markaz':False}
        l=p['link'];reasons=[]
        tamper=bool(l.get('tamper_markaz') or l.get('tamper_raqib'))
        bad_integrity=l.get('integrity')!='aes128_gcm_authenticated' and not self.config['test_mode']
        if tamper:reasons.append('tamper_detected')
        if bad_integrity:reasons.append('integrity_not_aes_gcm')
        if tamper or bad_integrity:state='UNTRUSTED'
        elif self.config['test_mode']:state='DEGRADED';reasons.append('serial_test_fixture')
        elif not connected:state='DEGRADED';reasons.append('markaz_disconnected')
        elif not live:state='DEGRADED';reasons.append('stale_or_unfresh_measurements')
        else:state='NORMAL'
        err=l.get('last_error')
        if err and err!='none' and state=='NORMAL':state='DEGRADED';reasons.append(err)
        return {'state':state,'reasons':reasons,'integrity':l.get('integrity'),
                'tamper_raqib':bool(l.get('tamper_raqib')),'tamper_markaz':bool(l.get('tamper_markaz'))}
    def security(self,at=None):
        st=self.status(at=at)
        with self.lock:receipts=deepcopy(self.receipts[-20:])
        return {'trust':st['trust'],'live':st['live'],'mqtt_connected':st['mqtt_connected'],
                'markaz_connected':st['markaz_connected'],'accepted_reports':st['accepted_reports'],
                'rejected_reports':st['rejected_reports'],'last_rejection':st['last_rejection'],
                'audit_chain':verify_audit_chain(self.audit.path) if self.audit.path else {'valid':True,'count':0,'signed':False,'error':None},
                'receipt_chain':self.verify_receipt_chain(),'receipts':receipts,'signer_fingerprint':self._signer_fp}
    def issue(self,at=None):
        now=time.monotonic() if at is None else at
        with self.lock:
            self.pending={k:v for k,v in self.pending.items() if 0<=now-v<=8}
            key=secrets.token_hex(16);self.pending[key]=now;return key
    def ingest(self,raw,retained=False,at=None,topic='unknown'):
        now=time.monotonic() if at is None else at
        with self.lock:
            try:
                fail_if(retained or len(raw)>8192,'retained_or_oversized')
                p=json.loads(raw);request=p.get('request_id') if isinstance(p,dict) else None
                issued=self.pending.get(request) if isinstance(request,str) else None
                fail_if(issued is None or not 0<=now-issued<=8,'not_a_fresh_response')
                validate_packet(p,self.config)
                identity=(p['boot_id'],p['report_seq'],p['uptime_ms'])
                if self.identity:
                    fail_if(identity[0] in self.retired_boots,'retired_markaz_boot')
                    if identity[0]==self.identity[0]:fail_if(identity[1]<=self.identity[1] or identity[2]<self.identity[2],'repeated_report')
                    else:self.retired_boots=(self.retired_boots+[self.identity[0]])[-16:]
                del self.pending[request];self.identity=identity;self.latest=p;self.received_at=now;self.rtt=now-issued
                self.accepted+=1;self.reason=None
                self._maybe_receipt(p)
                if p['link']['fresh'] and p['link']['accepted']>0:
                    self.db.execute('INSERT OR IGNORE INTO readings VALUES(?,?,?,?,?)',
                        (config_id(self.config),p['boot_id'],p['link']['accepted'],utc(),json.dumps(p,allow_nan=False)))
                    self.db.commit()
                return True
            except (ValueError,TypeError,KeyError,OverflowError) as e:
                self.rejected+=1;self.reason=str(e)
                self.audit.write('mqtt_packet_rejected',reason=str(e),topic=topic,retained=bool(retained))
                return False
    def status(self,at=None):
        now=time.monotonic() if at is None else at
        with self.lock:
            age=now-self.received_at if self.latest else None
            connected=bool(self.mqtt_connected and age is not None and 0<=age<=15)
            p=deepcopy(self.latest);source_age=None
            if p and p['link']['sensor_age_ms'] is not None:
                source_age=(p['link']['sensor_age_ms']+p['uptime_ms']-p['computed_uptime_ms'])/1000+max(0,age)+self.rtt
            live=bool(connected and p['link']['fresh'] and source_age is not None and source_age<=self.config['stale_seconds'])
            if p and not live:
                p['link']['fresh']=False
                for k in p['raw']:p['raw'][k]=None
                p['rain'].update(plate_state='unknown',wetness_index=None,sound_activity_index=None,activity='unavailable',status='disconnected')
                for k in ('level_cm','freeboard_cm','rise_cm_per_min','eta_minutes','fit_rmse_cm'):p['water'][k]=None
                p['water']['status']='raqib_stale' if connected else 'markaz_disconnected'
                a=p['alert'];a['observed_status']='UNKNOWN';a['fresh']=False;a['voice_id']='sensor_fault'
                a['held']=a['status'] in {'WARNING','HIGH_WARNING','URGENT','OVERFLOW'}
                if not a['held']:a['status']='UNKNOWN'
                a['reason']='last_warning_unconfirmed' if a['held'] else p['water']['status']
            if p and not connected:
                p['haris'].update(receipt_confirmed=False,display_confirmed=None,voice_confirmed=None,status='markaz_disconnected')
            public={k:self.config[k] for k in (*('warning_cm','high_warning_cm','urgent_cm','overflow_cm','stale_seconds','history_seconds'),
                                              'humidity_unit','raindrop_unit','water_unit','rain_sound_unit','radio_confirmed','test_mode')}
            return {'version':'3.0.0','server_time_utc':utc(),'live':live,'markaz_connected':connected,
                    'mqtt_connected':self.mqtt_connected,'source_age_seconds':round(source_age,1) if source_age is not None else None,
                    'accepted_reports':self.accepted,'rejected_reports':self.rejected,'last_rejection':self.reason,
                    'trust':self._trust_state(p,connected,live),
                    'config':public,'data':p}
    def records(self,limit=180):
        with self.lock:
            return [(t,json.loads(body)) for t,body in reversed(self.db.execute(
              'SELECT at_utc,payload FROM readings WHERE config=? ORDER BY rowid DESC LIMIT ?',
              (config_id(self.config),limit)).fetchall())]
    def history(self):
        return [{'at_utc':t,'level_cm':p['water']['level_cm'],'status':p['alert']['status'],
                 'raindrop':p['raw']['raindrop'],'rain_sound':p['raw']['rain_sound']} for t,p in self.records()]
    def csv(self):
        output=io.StringIO();w=csv.writer(output)
        w.writerow(['received_utc','humidity','raindrop','water_input','rain_sound','level_cm','rise_cm_min','eta_min','status','test_fixture'])
        for t,p in self.records(10000):w.writerow([t,*[p['raw'][k] for k in ('humidity','raindrop','water_level','rain_sound')],
            *[p['water'][k] for k in ('level_cm','rise_cm_per_min','eta_minutes')],p['alert']['status'],p['test_fixture']])
        return output.getvalue()
    def close(self):
        with self.lock:self.db.close()

def tls_context(c):
    """TLS context for the dashboard MQTT connection (server-authenticated)."""
    if not c.get('mqtt_tls'):return None
    ca=Path(c.get('mqtt_ca_file') or '')
    if not ca.is_absolute():ca=ROOT/ca
    if not ca.is_file():raise ValueError(f'MQTT TLS is on but the broker CA file was not found: {ca}. Run broker_setup.py.')
    context=ssl.create_default_context(cafile=str(ca))
    context.check_hostname=True;context.verify_mode=ssl.CERT_REQUIRED
    return context

class Bridge:
    def __init__(self,store,password):
        self.store=store;self.stop=threading.Event();self.subscribed=threading.Event()
        self.client=mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,client_id='oued_ui_'+secrets.token_hex(6))
        # The dashboard uses its own least-privilege account (oued_ui), never
        # the Markaz device account or its password.
        ui_user=store.config.get('mqtt_username_ui') or store.config['mqtt_username']
        self.client.username_pw_set(ui_user,password)
        context=tls_context(store.config)
        if context is not None:self.client.tls_set_context(context)
        self.client.on_connect=self.on_connect;self.client.on_disconnect=self.on_disconnect
        self.client.on_message=self.on_message;self.client.on_subscribe=self.on_subscribe
        self.thread=threading.Thread(target=self.loop,daemon=True)
    def on_connect(self,c,u,flags,reason,properties):
        with self.store.lock:self.store.mqtt_connected=not reason.is_failure
        if reason.is_failure:
            self.store.audit.write('mqtt_connect_failed',reason=str(reason),tls=bool(self.store.config.get('mqtt_tls')))
        if not reason.is_failure:c.subscribe(self.store.config['topic_prefix']+'/state',qos=0)
    def on_subscribe(self,c,u,mid,reasons,properties):
        if reasons and not any(r.is_failure for r in reasons):self.subscribed.set()
    def on_disconnect(self,c,u,flags,reason,properties):
        self.subscribed.clear()
        with self.store.lock:self.store.mqtt_connected=False;self.store.pending.clear()
    def on_message(self,c,u,m):
        if m.topic==self.store.config['topic_prefix']+'/state':self.store.ingest(m.payload,m.retain,topic=m.topic)
    def loop(self):
        while not self.stop.is_set():
            if self.subscribed.is_set() and self.client.is_connected():
                self.client.publish(self.store.config['topic_prefix']+'/request',json.dumps({'request_id':self.store.issue()}),qos=0,retain=False)
            self.stop.wait(2)
    def start(self):
        self.client.connect_async(self.store.config['broker_host'],self.store.config['broker_port'],keepalive=15)
        self.client.loop_start();self.thread.start()
    def close(self):
        self.stop.set();self.thread.join(3);self.client.disconnect();self.client.loop_stop()

def handler(store,assets):
    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            path=urlsplit(self.path).path
            if path=='/api/status':body=json.dumps(store.status(),allow_nan=False).encode();kind='application/json'
            elif path=='/api/security':body=json.dumps(store.security(),allow_nan=False).encode();kind='application/json'
            elif path=='/api/history':body=json.dumps(store.history(),allow_nan=False).encode();kind='application/json'
            elif path=='/api/export.csv':body=store.csv().encode();kind='text/csv'
            elif path in ('/','/app.js','/style.css'):
                file=assets/({'/':'index.html','/app.js':'app.js','/style.css':'style.css'}[path])
                body=file.read_bytes();kind={'.html':'text/html','.js':'text/javascript','.css':'text/css'}[file.suffix]
            else:self.send_error(404);return
            self.send_response(200);self.send_header('Content-Type',kind+'; charset=utf-8')
            self.send_header('Cache-Control','no-store');self.send_header('X-Content-Type-Options','nosniff')
            self.send_header('Content-Security-Policy',"default-src 'self'; style-src 'self'; script-src 'self'; connect-src 'self'; frame-ancestors 'none'")
            if path.endswith('.csv'):self.send_header('Content-Disposition','attachment; filename="markaz_readings.csv"')
            self.send_header('Content-Length',str(len(body)));self.end_headers();self.wfile.write(body)
        def log_message(self,*args):pass
    return Handler

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('--root',type=Path,default=ROOT)
    args=parser.parse_args();root=args.root.resolve();c,p=load(root)
    runs=root/'runs';runs.mkdir(exist_ok=True)
    store=Store(c,runs/('test.sqlite' if c['test_mode'] else 'markaz.sqlite'));bridge=Bridge(store,p.get('mqtt_password_ui') or p['mqtt_password'])
    server=ThreadingHTTPServer(('127.0.0.1',c['http_port']),handler(store,root/'dashboard'))
    print(f"Markaz dashboard: http://127.0.0.1:{c['http_port']} | {'SERIAL TEST' if c['test_mode'] else 'LIVE'}",flush=True)
    print('Markaz calculates the results. This server records/displays them. Keep this window open.',flush=True)
    try:bridge.start();server.serve_forever()
    except KeyboardInterrupt:pass
    finally:server.server_close();bridge.close();store.close()

if __name__=='__main__':
    try:main()
    except (OSError,ValueError) as e:print('Cannot start Markaz:',e);raise SystemExit(1)
