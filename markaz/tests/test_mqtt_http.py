"""Real authenticated TCP MQTT + HTTP (plaintext loopback and TLS variants);
the Markaz packet comes from the compiled C++ engine."""
import json
import secrets
import socket
import ssl
import subprocess
import sys
import threading
import time
from urllib.request import urlopen
from http.server import ThreadingHTTPServer
import pytest
import paho.mqtt.client as mqtt
from passlib.apps import custom_app_context as passwords
from conftest import ROOT
from markaz_server import Store, Bridge, handler


def wait_for(predicate, seconds=10):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if predicate():
            return
        time.sleep(.05)
    raise AssertionError('Expected state was not reached')


def make_broker_certs(tmp_path):
    crypto = pytest.importorskip('cryptography')
    from cryptography import x509
    from cryptography.x509.oid import NameOID
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import rsa
    import ipaddress
    from datetime import datetime, timedelta, timezone
    now = datetime.now(timezone.utc)
    ca_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'Test CA')])
    ca_cert = (x509.CertificateBuilder().subject_name(ca_name).issuer_name(ca_name)
               .public_key(ca_key.public_key()).serial_number(x509.random_serial_number())
               .not_valid_before(now - timedelta(days=1)).not_valid_after(now + timedelta(days=30))
               .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
               .sign(ca_key, hashes.SHA256()))
    broker_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    broker_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'Test Broker')])
    broker_cert = (x509.CertificateBuilder().subject_name(broker_name).issuer_name(ca_name)
                   .public_key(broker_key.public_key()).serial_number(x509.random_serial_number())
                   .not_valid_before(now - timedelta(days=1)).not_valid_after(now + timedelta(days=30))
                   .add_extension(x509.SubjectAlternativeName([
                       x509.DNSName('localhost'),
                       x509.IPAddress(ipaddress.ip_address('127.0.0.1'))]), critical=False)
                   .add_extension(x509.ExtendedKeyUsage([x509.oid.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
                   .sign(ca_key, hashes.SHA256()))
    key_pem = lambda key: key.private_bytes(serialization.Encoding.PEM,
                                            serialization.PrivateFormat.PKCS8,
                                            serialization.NoEncryption())
    (tmp_path / 'ca.crt').write_bytes(ca_cert.public_bytes(serialization.Encoding.PEM))
    (tmp_path / 'broker.crt').write_bytes(broker_cert.public_bytes(serialization.Encoding.PEM))
    (tmp_path / 'broker.key').write_bytes(key_pem(broker_key))
    return tmp_path / 'ca.crt', tmp_path / 'broker.crt', tmp_path / 'broker.key'


def run_scenario(cfg, packet, tmp_path, use_tls):
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        port = sock.getsockname()[1]
    password = secrets.token_hex(16)
    passwd = tmp_path / 'passwords'
    hashed = passwords.hash(password)
    passwd.write_text('oued_lab:' + hashed + '\noued_ui:' + hashed + '\n')
    listener = {'type': 'tcp', 'bind': f'127.0.0.1:{port}'}
    ca = None
    if use_tls:
        ca, certfile, keyfile = make_broker_certs(tmp_path)
        listener.update({'ssl': True, 'certfile': str(certfile), 'keyfile': str(keyfile)})
    broker = {'listeners': {'default': listener},
              'plugins': {'amqtt.plugins.authentication.AnonymousAuthPlugin': {'allow_anonymous': False},
                          'amqtt.plugins.authentication.FileAuthPlugin': {'password_file': str(passwd)}}}
    configfile = tmp_path / 'broker.json'
    configfile.write_text(json.dumps(broker))
    code = 'import asyncio,json,sys\nfrom amqtt.broker import Broker\nasync def main():\n b=Broker(json.load(open(sys.argv[1])))\n await b.start()\n await asyncio.Event().wait()\nasyncio.run(main())'
    with (tmp_path / 'broker.log').open('w') as log:
        proc = subprocess.Popen([sys.executable, '-c', code, str(configfile)], stdout=log, stderr=subprocess.STDOUT)
        store = bridge = server = node = None
        try:
            def listening():
                assert proc.poll() is None
                try:
                    with socket.create_connection(('127.0.0.1', port), timeout=.1):
                        return True
                except OSError:
                    return False
            wait_for(listening)
            c = {**cfg, 'broker_host': '127.0.0.1', 'broker_port': port, 'mqtt_tls': use_tls}
            if use_tls:
                c['mqtt_ca_file'] = str(ca)
            store = Store(c, tmp_path / 'records.sqlite')
            bridge = Bridge(store, password)
            server = ThreadingHTTPServer(('127.0.0.1', 0), handler(store, ROOT / 'dashboard'))
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            node = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id='SIMULATED_MARKAZ_TEST')
            node.username_pw_set('oued_lab', password)
            if use_tls:
                node.tls_set_context(ssl.create_default_context(cafile=str(ca)))
            ready = threading.Event()
            seq = [0]
            node.on_connect = lambda client, *_: client.subscribe(c['topic_prefix'] + '/request')
            node.on_subscribe = lambda *a: ready.set()

            def message(client, u, m):
                q = json.loads(m.payload)
                p = json.loads(json.dumps(packet))
                seq[0] += 1
                p.update(request_id=q['request_id'], report_seq=seq[0],
                         uptime_ms=181000 + seq[0] * 1000, computed_uptime_ms=181000 + seq[0] * 1000)
                client.publish(c['topic_prefix'] + '/state', json.dumps(p), retain=False)
            node.on_message = message
            node.connect('127.0.0.1', port)
            node.loop_start()
            assert ready.wait(4)
            bridge.start()
            wait_for(lambda: store.status()['live'])
            base = f'http://127.0.0.1:{server.server_port}'
            status = json.load(urlopen(base + '/api/status'))
            assert status['data']['water']['eta_minutes'] == 17
            assert status['data']['water']['computed_on'] == 'markaz_esp32'
            assert len(json.load(urlopen(base + '/api/history'))) == 1
            assert 'received_utc' in urlopen(base + '/api/export.csv').read().decode()
            assert 'MARKAZ' in urlopen(base + '/').read().decode()
            node.disconnect()
            node.loop_stop()
            node = None
            proc.terminate()
            proc.wait(4)
            wait_for(lambda: not store.status()['mqtt_connected'])
            status = json.load(urlopen(base + '/api/status'))
            assert not status['live']
            assert status['data']['water']['eta_minutes'] is None
        finally:
            if node:
                node.disconnect()
                node.loop_stop()
            if server:
                server.shutdown()
                server.server_close()
            if bridge:
                bridge.close()
            if store:
                store.close()
            if proc.poll() is None:
                proc.terminate()
                proc.wait(4)


def test_real_mqtt_and_http(cfg, packet, tmp_path):
    # Loopback plaintext test broker only; production uses the TLS variant.
    run_scenario(cfg, packet, tmp_path, use_tls=False)


def test_real_mqtt_tls_and_http(cfg, packet, tmp_path):
    run_scenario(cfg, packet, tmp_path, use_tls=True)
