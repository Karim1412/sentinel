import json
import os
import subprocess
from copy import deepcopy
import pytest
from configure import DEFAULTS,validate,render,save,load,config_id,airtime_seconds
from markaz_server import Store,validate_packet

def test_native_logic(native):
    r=subprocess.run([str(native)],env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'},capture_output=True,text=True)
    assert r.returncode==0,r.stderr;assert 'PASS' in r.stdout
def test_firmware_snapshot_contract(packet,cfg):
    validate_packet(packet,cfg);assert packet['water']['eta_minutes']==17
    assert packet['rain']['rainfall_mm_h'] is None
    assert packet['alert']['road_relay_command'] is None
@pytest.mark.parametrize('patch',[
    {'water_unit':'unknown'},{'overflow_cm':None},{'warning_cm':40},{'humidity_unit':'vwc'},
    {'radio_confirmed':True,'frequency_mhz':None},{'frequency_mhz':600},
    {'water_unit':'distance_cm','sensor_datum_cm':51},{'rain_sound_unit':'dbfs'},
    {'test_mode':True},{'expected_interval_seconds':60,'stale_seconds':90},
    {'test_mode':True,'haris_enabled':True,'topic_prefix':'oued/demo/markaz'},
    {'mqtt_tls':True,'broker_port':1883},{'tamper_gpio':99},{'tamper_gpio':True},
])
def test_invalid_configuration(cfg,patch):
    with pytest.raises(ValueError):validate({**cfg,**patch})
def test_default_unknown_units_valid():
    assert validate(DEFAULTS)['water_unit']=='unknown'
def test_radio_timing_budget(cfg):
    c={**cfg,'radio_confirmed':True,'frequency_mhz':868,'haris_enabled':True}
    assert abs(airtime_seconds(c)-.399616)<1e-6
    validate(c)
    with pytest.raises(ValueError):validate({**c,'spreading_factor':12})
    validate({**c,'spreading_factor':12,'haris_enabled':False})
def test_save_load_network_change(cfg,tmp_path):
    p={'wifi_ssid':'lab $` network','wifi_password':'secret','mqtt_host':'192.0.2.1','mqtt_password':'secret','mqtt_password_ui':'ui-secret','link_key_hex':'34'*16,'haris_key_hex':'12'*16}
    save(tmp_path,cfg,p);c2,p2=load(tmp_path);assert p2==p
    c2['broker_host']='192.0.2.2';p2['mqtt_host']='192.0.2.2';save(tmp_path,c2,p2)
    assert config_id(c2)==config_id(cfg);assert '192.0.2.2' in (tmp_path/'firmware/include/local_config.h').read_text()
    assert len(list((tmp_path/'config').glob('*.bak')))==2
    p['mqtt_host']='127.0.0.1'
    with pytest.raises(ValueError):render(cfg,p)
def ingest(store,p,at=10):
    p=deepcopy(p);p['request_id']=store.issue(at);return store.ingest(json.dumps(p).encode(),at=at+.1)
def test_store_live_record_stale_and_replay(cfg,packet,tmp_path):
    s=Store(cfg,tmp_path/'test.sqlite');s.mqtt_connected=True
    assert ingest(s,packet);assert s.status(at=10.2)['live'];assert len(s.history())==1
    # New MQTT reports must not invent new Raqib observations.
    p=deepcopy(packet);p['report_seq']=2;p['uptime_ms']+=1
    assert ingest(s,p,11);assert len(s.history())==1
    assert not ingest(s,p,12);assert s.reason=='repeated_report'
    stale=s.status(at=120);assert not stale['live'];assert stale['data']['water']['eta_minutes'] is None
    assert stale['data']['raw']['water_level'] is None;s.close()
def test_retained_unknown_nonce_and_simulation_rejected(cfg,packet,tmp_path):
    s=Store(cfg,tmp_path/'test.sqlite');p=deepcopy(packet);p['request_id']=s.issue(0)
    assert not s.ingest(json.dumps(p),retained=True,at=.1)
    p['test_fixture']=True;assert not s.ingest(json.dumps(p),at=.1);assert s.reason=='test_live_mismatch'
    p['test_fixture']=False;p['request_id']='0'*32;assert not s.ingest(json.dumps(p),at=.1)
    s.close()
@pytest.mark.parametrize('section,key,value',[
    ('water','eta_minutes',1),('water','level_cm',60),('water','uses_rainfall_intensity',True),
    ('rain','rainfall_mm_h',12),('alert','road_relay_command',True),('alert','observed_status','OVERFLOW'),
    ('haris','voice_confirmed',True),('units','water_level','distance_cm'),('link','fresh','yes'),
])
def test_inconsistent_results_rejected(cfg,packet,section,key,value):
    p=deepcopy(packet);p[section][key]=value
    with pytest.raises(ValueError):validate_packet(p,cfg)
def test_disconnect_holds_old_emergency(cfg,packet,tmp_path):
    s=Store(cfg,tmp_path/'test.sqlite');s.mqtt_connected=True
    p=deepcopy(packet);p['raw']['water_level']=51;p['water'].update(status='threshold_reached',level_cm=51,freeboard_cm=-1,eta_minutes=0)
    p['alert'].update(status='OVERFLOW',observed_status='OVERFLOW')
    assert ingest(s,p);s.mqtt_connected=False
    status=s.status(at=11);assert status['data']['alert']['status']=='OVERFLOW';assert status['data']['alert']['held']
    assert not status['data']['alert']['fresh'];assert status['data']['water']['level_cm'] is None
    s.close()
def test_trust_receipt_chain_and_audit_hashes(cfg,packet,tmp_path):
    s=Store(cfg,tmp_path/'receipts.sqlite');s.mqtt_connected=True
    assert ingest(s,packet)
    sec=s.security(at=10.2)
    assert sec['receipt_chain']['valid'] and sec['receipt_chain']['count']>=1
    assert sec['receipts'] and sec['receipts'][-1]['decision']['status']==packet['alert']['status']
    # Packet fixture carries no AES provenance fields -> integrity is not AES-GCM.
    assert sec['trust']['state']=='UNTRUSTED'
    count=sec['receipt_chain']['count']
    # Same alert decision again: no new receipt.
    p=deepcopy(packet);p['report_seq']=2;p['uptime_ms']+=1
    assert ingest(s,p,11)
    assert s.verify_receipt_chain()['count']==count
    # A rejected packet extends the hash-chained audit log, which stays valid.
    assert not s.ingest(json.dumps({'bogus':True}).encode(),at=12)
    assert s.security(at=12.1)['audit_chain']['valid']
    # Editing a stored receipt breaks the chain verification.
    path=tmp_path/'trust_receipts.jsonl';records=[json.loads(x) for x in path.read_text().splitlines() if x.strip()]
    records[0]['decision']['status']='MONITORING'
    path.write_text(''.join(json.dumps(r)+'\n' for r in records))
    assert s.verify_receipt_chain()['valid'] is False
    s.close()

def test_test_fixture_only_in_test_config(cfg,packet):
    cfg={**cfg,'test_mode':True,'topic_prefix':'oued/demo/markaz'}
    p=deepcopy(packet);p.update(test_fixture=True,config_id=config_id(cfg));p['link']['transport']='USB_TEST'
    validate_packet(p,cfg)
