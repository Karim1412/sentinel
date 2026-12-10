"""Real local MQTT/HTTP using a snapshot produced by the new C++ sender and Markaz parser."""
import json
import os
from pathlib import Path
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
from test_link import ROOT, native
import configure_link as link

sys.path.insert(0, str(ROOT / "markaz"))
from markaz_server import Store, Bridge, handler

def wait_for(predicate):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(0.05)
    raise AssertionError("Expected MQTT/HTTP state was not reached")

def test_new_raqib_packet_through_mqtt_and_dashboard(native, tmp_path):
    raw = subprocess.check_output([str(native), "trend"], text=True,
        env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    packet = json.loads(raw.splitlines()[0])
    module = link.load_markaz_module()
    c = link.adapt_markaz(module.DEFAULTS, link.make_profile(868, "high"))
    c.update(sensor_datum_cm=100, warning_cm=20, high_warning_cm=40, urgent_cm=60, overflow_cm=80)
    c["config_id"] = module.config_id(c)
    packet["config_id"] = c["config_id"]
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    password = secrets.token_hex(16)
    password_file = tmp_path / "passwords"
    # Loopback-only test broker over plaintext TCP (TLS production path is
    # covered in markaz/tests/test_mqtt_http.py::test_real_mqtt_tls_and_http).
    hashed = passwords.hash(password)
    password_file.write_text("oued_lab:" + hashed + "\noued_ui:" + hashed + "\n")
    c.update(mqtt_tls=False)
    broker_config = {
        "listeners": {"default": {"type": "tcp", "bind": f"127.0.0.1:{port}"}},
        "plugins": {
            "amqtt.plugins.authentication.AnonymousAuthPlugin": {"allow_anonymous": False},
            "amqtt.plugins.authentication.FileAuthPlugin": {"password_file": str(password_file)},
        },
    }
    config_file = tmp_path / "broker.json"
    config_file.write_text(json.dumps(broker_config))
    broker_code = ("import asyncio,json,sys\nfrom amqtt.broker import Broker\n"
                   "async def main():\n b=Broker(json.load(open(sys.argv[1])))\n"
                   " await b.start()\n await asyncio.Event().wait()\nasyncio.run(main())")
    with (tmp_path / "broker.log").open("w") as log:
        proc = subprocess.Popen([sys.executable, "-c", broker_code, str(config_file)],
                                stdout=log, stderr=subprocess.STDOUT)
        store = bridge = server = node = None
        try:
            def listening():
                assert proc.poll() is None
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=0.1):
                        return True
                except OSError:
                    return False
            wait_for(listening)
            c.update(broker_host="127.0.0.1", broker_port=port)
            store = Store(c, tmp_path / "records.sqlite")
            bridge = Bridge(store, password)
            server = ThreadingHTTPServer(("127.0.0.1", 0), handler(store, ROOT / "markaz/dashboard"))
            threading.Thread(target=server.serve_forever, daemon=True).start()
            node = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="SIMULATED_MARKAZ_RAW_CONTRACT_TEST")
            node.username_pw_set("oued_lab", password)
            ready = threading.Event()
            node.on_connect = lambda client, *_: client.subscribe(c["topic_prefix"] + "/request")
            node.on_subscribe = lambda *_: ready.set()
            sequence = [0]
            def respond(client, userdata, message):
                request = json.loads(message.payload)
                p = json.loads(json.dumps(packet))
                sequence[0] += 1
                p.update(request_id=request["request_id"], report_seq=sequence[0],
                         uptime_ms=121005 + sequence[0] * 1000,
                         computed_uptime_ms=121005 + sequence[0] * 1000)
                client.publish(c["topic_prefix"] + "/state", json.dumps(p), retain=False)
            node.on_message = respond
            node.connect("127.0.0.1", port)
            node.loop_start()
            assert ready.wait(4)
            bridge.start()
            wait_for(lambda: store.status()["live"])
            base = f"http://127.0.0.1:{server.server_port}"
            d = json.load(urlopen(base + "/api/status"))
            assert d["mqtt_connected"] and d["markaz_connected"] and d["live"]
            assert d["data"]["raw"]["humidity"] == 2300
            assert d["data"]["raw"]["water_level"] == 78
            assert d["data"]["units"]["water_level"] == "distance_cm"
            assert d["data"]["water"]["level_cm"] == 22
            assert abs(d["data"]["water"]["eta_minutes"] - 58 / 6) < 0.001
            assert d["data"]["rain"]["rainfall_mm_h"] is None
            assert d["data"]["haris"]["enabled"] is False
            assert len(json.load(urlopen(base + "/api/history"))) == 1
            node.disconnect()
            node.loop_stop()
            node = None
            proc.terminate()
            proc.wait(4)
            wait_for(lambda: not store.status()["mqtt_connected"])
            d = json.load(urlopen(base + "/api/status"))
            assert not d["live"] and d["data"]["water"]["eta_minutes"] is None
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
