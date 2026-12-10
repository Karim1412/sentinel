"""Real authenticated TCP MQTT + HTTP; the Markaz packet comes from the compiled C++ engine."""
import asyncio
import json
import secrets
import socket
import subprocess
import sys
import threading
import time
from urllib.request import urlopen
from http.server import ThreadingHTTPServer
import paho.mqtt.client as mqtt
from passlib.apps import custom_app_context as passwords
from conftest import ROOT
from markaz_server import Store,Bridge,handler

def wait_for(predicate,seconds=10):
    end=time.monotonic()+seconds
    while time.monotonic()<end:
        if predicate():return
        time.sleep(.05)
    raise AssertionError('Expected state was not reached')

def test_real_mqtt_and_http(cfg,packet,tmp_path):
    with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
    password=secrets.token_hex(16);passwd=tmp_path/'passwords';passwd.write_text('oued_lab:'+passwords.hash(password)+'\n')
    broker={'listeners':{'default':{'type':'tcp','bind':f'127.0.0.1:{port}'}},
            'plugins':{'amqtt.plugins.authentication.AnonymousAuthPlugin':{'allow_anonymous':False},
                       'amqtt.plugins.authentication.FileAuthPlugin':{'password_file':str(passwd)}}}
    configfile=tmp_path/'broker.json';configfile.write_text(json.dumps(broker))
    code='import asyncio,json,sys\nfrom amqtt.broker import Broker\nasync def main():\n b=Broker(json.load(open(sys.argv[1])))\n await b.start()\n await asyncio.Event().wait()\nasyncio.run(main())'
    with (tmp_path/'broker.log').open('w') as log:
        proc=subprocess.Popen([sys.executable,'-c',code,str(configfile)],stdout=log,stderr=subprocess.STDOUT)
        store=bridge=server=node=None
        try:
            def listening():
                assert proc.poll() is None
                try:
                    with socket.create_connection(('127.0.0.1',port),timeout=.1):return True
                except OSError:return False
            wait_for(listening)
            c={**cfg,'broker_host':'127.0.0.1','broker_port':port}
            store=Store(c,tmp_path/'records.sqlite');bridge=Bridge(store,password)
            server=ThreadingHTTPServer(('127.0.0.1',0),handler(store,ROOT/'dashboard'))
            thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
            node=mqtt.Client(mqtt.CallbackAPIVersion.VERSION2,client_id='SIMULATED_MARKAZ_TEST')
            node.username_pw_set('oued_lab',password);ready=threading.Event();seq=[0]
            node.on_connect=lambda client,*_:client.subscribe(c['topic_prefix']+'/request')
            node.on_subscribe=lambda *a:ready.set()
            def message(client,u,m):
                q=json.loads(m.payload);p=json.loads(json.dumps(packet));seq[0]+=1
                p.update(request_id=q['request_id'],report_seq=seq[0],uptime_ms=181000+seq[0]*1000,computed_uptime_ms=181000+seq[0]*1000)
                client.publish(c['topic_prefix']+'/state',json.dumps(p),retain=False)
            node.on_message=message;node.connect('127.0.0.1',port);node.loop_start();assert ready.wait(4)
            bridge.start();wait_for(lambda:store.status()['live'])
            base=f'http://127.0.0.1:{server.server_port}'
            status=json.load(urlopen(base+'/api/status'));assert status['data']['water']['eta_minutes']==17
            assert status['data']['water']['computed_on']=='markaz_esp32'
            assert len(json.load(urlopen(base+'/api/history')))==1
            assert 'received_utc' in urlopen(base+'/api/export.csv').read().decode()
            assert 'MARKAZ' in urlopen(base+'/').read().decode()
            node.disconnect();node.loop_stop();node=None
            proc.terminate();proc.wait(4);wait_for(lambda:not store.status()['mqtt_connected'])
            status=json.load(urlopen(base+'/api/status'));assert not status['live'];assert status['data']['water']['eta_minutes'] is None
        finally:
            if node:node.disconnect();node.loop_stop()
            if server:server.shutdown();server.server_close()
            if bridge:bridge.close()
            if store:store.close()
            if proc.poll() is None:proc.terminate();proc.wait(4)
