"""Gateway/broker security controls: ACL scope, TLS context, audit trail,
firmware signing, and secret hygiene for the tracked tree."""
import hashlib
import importlib.util
import json
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "markaz"))
sys.path.insert(0, str(ROOT))


def load_broker_setup():
    spec = importlib.util.spec_from_file_location("broker_setup_under_test", ROOT / "markaz/broker_setup.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_acl_is_least_privilege():
    setup = load_broker_setup()
    acl = setup.acl_text("oued_markaz", "oued_ui")
    assert "user oued_markaz" in acl and "user oued_ui" in acl
    # Device may publish state/presence and read requests only.
    device = acl.split("user oued_ui")[0]
    assert "topic write oued/v3/markaz/state" in device
    assert "topic write oued/v3/markaz/presence" in device
    assert "topic read oued/v3/markaz/request" in device
    assert "topic write oued/v3/markaz/request" not in device
    # Dashboard may read state and write requests only.
    ui = acl.split("user oued_ui")[1]
    assert "topic read oued/v3/markaz/state" in ui
    assert "topic write oued/v3/markaz/request" in ui
    assert "topic write oued/v3/markaz/state" not in ui
    assert "topic write oued/v3/markaz/presence" not in ui
    shipped = (ROOT / "markaz/broker/acl.conf").read_text()
    assert "user oued_ui" in shipped and "user oued_markaz" in shipped


def test_mosquitto_conf_is_tls_only():
    conf = (ROOT / "markaz/broker/mosquitto.conf").read_text()
    assert "listener 8883" in conf
    assert "listener 1883" not in conf
    assert "cafile" in conf and "certfile" in conf and "keyfile" in conf
    assert "allow_anonymous false" in conf
    assert "acl_file" in conf
    compose = (ROOT / "markaz/compose.yaml").read_text()
    assert "8883:8883" in compose and "1883:1883" not in compose


def test_tls_context_requires_real_ca(tmp_path):
    pytest.importorskip("cryptography")
    from markaz_server import tls_context, ROOT as server_root
    with pytest.raises(ValueError):
        tls_context({"mqtt_tls": True, "mqtt_ca_file": "/nonexistent/ca.crt"})
    # A generated CA yields a verifying context.
    sys.path.insert(0, str(ROOT / "markaz/tests"))
    from test_mqtt_http import make_broker_certs
    ca, _, _ = make_broker_certs(tmp_path)
    context = tls_context({"mqtt_tls": True, "mqtt_ca_file": str(ca)})
    assert context is not None and context.verify_mode.name == "CERT_REQUIRED"


def test_audit_log_records_rejections_without_secrets(tmp_path):
    from markaz_server import Store
    import configure as markaz_configure
    c = {**markaz_configure.DEFAULTS,
         "test_mode": True, "topic_prefix": "oued/demo/markaz"}
    c["config_id"] = markaz_configure.config_id(c)
    audit_path = tmp_path / "security_audit.jsonl"
    store = Store(c, tmp_path / "audit.sqlite", audit_path=audit_path)
    try:
        assert not store.ingest(b"not json at all", at=1.0, topic="oued/demo/markaz/state")
    finally:
        store.close()
    lines = audit_path.read_text().strip().splitlines()
    assert lines
    record = json.loads(lines[-1])
    assert record["event"] == "mqtt_packet_rejected"
    assert "password" not in audit_path.read_text().lower()
    # Hash chain: valid as written, invalid after a one-field edit.
    from markaz_server import verify_audit_chain
    chain = verify_audit_chain(audit_path)
    assert chain["valid"] and chain["count"] == 1 and not chain["signed"]
    tampered = json.loads(audit_path.read_text().strip())
    tampered["reason"] = "rewritten_after_the_fact"
    audit_path.write_text(json.dumps(tampered) + "\n")
    assert verify_audit_chain(audit_path)["valid"] is False


def test_cyber_range_scenarios_cover_channels():
    spec = importlib.util.spec_from_file_location(
        "run_cyber_range_under_test", ROOT / "security/run_cyber_range.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    labels = " ".join(label for label, _ in module.SCENARIOS).lower()
    assert len(module.SCENARIOS) >= 8
    for needle in ("aes-gcm", "replay", "mqtt", "acl", "trust receipt", "signing"):
        assert needle in labels


def test_flash_scripts_offer_signed_mode():
    for script, cwd in ((ROOT / "flash_node.py", ROOT), (ROOT / "markaz/flash.py", ROOT / "markaz")):
        result = subprocess.run([sys.executable, str(script), "--help"],
                                capture_output=True, text=True, cwd=str(cwd))
        assert result.returncode == 0, result.stdout + result.stderr
        assert "--signed" in result.stdout
    helper = ROOT / "security/flash_signed.py"
    assert helper.is_file()
    direct = subprocess.run([sys.executable, str(helper), "--help"],
                            capture_output=True, text=True, cwd=str(ROOT))
    assert direct.returncode == 0 and "--dry-run" in direct.stdout


def digests_match(*paths):
    return len({hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}) == 1


def test_example_configs_have_no_provisioned_keys():
    for path in (ROOT / "raqib/include/config.example.h",
                 ROOT / "markaz/firmware/include/config.example.h"):
        text = path.read_text()
        if "LINK_KEY" in text:
            assert "{0,0,0" in text.replace(" ", "") or "{0, 0, 0" in text
        assert "PRIVATE" not in text


def test_no_local_secrets_tracked():
    tracked = subprocess.run(["git", "-C", str(ROOT), "ls-files"],
                             capture_output=True, text=True, check=True).stdout.splitlines()
    banned = ("local_config.h", "haris_local_config.h", "config/private.json",
              "config/local.json", "config/link.json", "signing_key.pem", "broker/certs/")
    for name in tracked:
        for fragment in banned:
            assert not name.endswith(fragment), f"secret-bearing file tracked: {name}"


def find_mosquitto():
    import shutil as _shutil
    found = _shutil.which("mosquitto")
    if found:
        return Path(found)
    candidate = Path(r"C:\Program Files\mosquitto\mosquitto.exe")
    return candidate if candidate.is_file() else None


@pytest.mark.skipif(find_mosquitto() is None, reason="mosquitto broker not installed")
def test_real_mosquitto_tls_acl(tmp_path):
    """Real Mosquitto over TLS: allowed publish is delivered, ACL-forbidden
    publishes are denied and logged. Skipped where Mosquitto is absent."""
    import shutil as _shutil
    import socket as _socket
    import ssl as _ssl
    import time as _time
    pytest.importorskip("cryptography")
    sys.path.insert(0, str(ROOT / "markaz/tests"))
    from test_mqtt_http import make_broker_certs
    import paho.mqtt.client as mqtt_client

    exe = find_mosquitto()
    passwd_exe = _shutil.which("mosquitto_passwd") or r"C:\Program Files\mosquitto\mosquitto_passwd.exe"
    if not Path(passwd_exe).is_file():
        pytest.skip("mosquitto_passwd not available alongside mosquitto")
    ca, certfile, keyfile = make_broker_certs(tmp_path)
    device_pw, ui_pw = "device-test-pw", "ui-test-pw"
    plain = tmp_path / "plain.txt"
    plain.write_text(f"oued_markaz:{device_pw}\noued_ui:{ui_pw}\n")
    subprocess.run([str(passwd_exe), "-U", str(plain)], check=True, capture_output=True)
    passwords_file = tmp_path / "passwords"
    passwords_file.write_bytes(plain.read_bytes())
    setup = load_broker_setup()
    acl = tmp_path / "acl.conf"
    acl.write_text(setup.acl_text("oued_markaz", "oued_ui"))
    with _socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    log = tmp_path / "mosquitto.log"
    conf = tmp_path / "mosquitto.conf"
    conf.write_text(
        "per_listener_settings true\n"
        f"listener {port} 127.0.0.1\n"
        f"cafile {ca}\ncertfile {certfile}\nkeyfile {keyfile}\n"
        "require_certificate false\nallow_anonymous false\n"
        f"password_file {passwords_file}\nacl_file {acl}\n"
        "persistence false\nconnection_messages true\n"
        f"log_dest file {log}\nlog_type all\n"
    )
    broker = subprocess.Popen([str(exe), "-c", str(conf)], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True)
    clients = []
    try:
        deadline = _time.monotonic() + 10
        while _time.monotonic() < deadline:
            assert broker.poll() is None, "mosquitto exited early"
            try:
                with _socket.create_connection(("127.0.0.1", port), timeout=.2):
                    break
            except OSError:
                _time.sleep(.1)
        else:
            raise AssertionError("mosquitto did not start listening")

        def client(name, user, pw):
            c = mqtt_client.Client(mqtt_client.CallbackAPIVersion.VERSION2, client_id=name)
            c.username_pw_set(user, pw)
            c.tls_set_context(_ssl.create_default_context(cafile=str(ca)))
            clients.append(c)
            return c

        received = []
        ui = client("acl_ui", "oued_ui", ui_pw)
        ui.on_message = lambda c, u, m: received.append((m.topic, m.payload))
        ui.connect("127.0.0.1", port)
        ui.loop_start()
        _time.sleep(.5)
        ui.subscribe("oued/v3/markaz/state")
        device = client("acl_device", "oued_markaz", device_pw)
        device.connect("127.0.0.1", port)
        device.loop_start()
        _time.sleep(.5)
        # Allowed: device publishes state, UI receives it over TLS.
        device.publish("oued/v3/markaz/state", b"telemetry-ok")
        deadline = _time.monotonic() + 5
        while _time.monotonic() < deadline and not received:
            _time.sleep(.05)
        assert received == [("oued/v3/markaz/state", b"telemetry-ok")]
        # Forbidden: device publishes requests; UI forges state. Both denied.
        device.publish("oued/v3/markaz/request", b"forged-request")
        ui.publish("oued/v3/markaz/state", b"forged-state")
        _time.sleep(1.5)
        log_text = log.read_text(errors="ignore").lower()
        assert "denied" in log_text
    finally:
        for c in clients:
            try:
                c.disconnect()
                c.loop_stop()
            except Exception:
                pass
        broker.terminate()
        try:
            broker.wait(5)
        except subprocess.TimeoutExpired:
            broker.kill()


def find_espsecure():
    candidates = sorted((Path.home() / ".platformio").glob("packages/tool-esptoolpy*/espsecure.py"))
    return candidates[0] if candidates else None


@pytest.mark.skipif(find_espsecure() is None, reason="espsecure.py not available (run setup_windows.bat)")
def test_firmware_signing_roundtrip(tmp_path):
    key = tmp_path / "signing_key.pem"
    script = ROOT / "security/sign_firmware.py"
    env_key = {"ESPSECURE_PY": str(find_espsecure())}
    import os
    env = {**os.environ, **env_key}
    gen = subprocess.run([sys.executable, str(script), "--generate-key",
                          "--key", str(key)], capture_output=True, text=True, env=env)
    assert gen.returncode == 0, gen.stdout + gen.stderr
    image = tmp_path / "firmware.bin"
    image.write_bytes(bytes(range(256)) * 64)
    signed = tmp_path / "firmware.signed.bin"
    sign = subprocess.run([sys.executable, str(script), "--input", str(image),
                           "--key", str(key), "--output", str(signed), "--verify"],
                          capture_output=True, text=True, env=env)
    assert sign.returncode == 0, sign.stdout + sign.stderr
    assert "verification passed" in sign.stdout.lower()
    assert signed.stat().st_size > image.stat().st_size
    # Refuses to overwrite an existing signing key.
    again = subprocess.run([sys.executable, str(script), "--generate-key", "--key", str(key)],
                           capture_output=True, text=True, env=env)
    assert again.returncode != 0
