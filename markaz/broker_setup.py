"""Provision the Mosquitto broker for MQTT over TLS.

Generates a local CA + broker certificate (SANs cover localhost, 127.0.0.1
and the configured LAN broker addresses), writes the least-privilege ACL,
and builds the password file with mosquitto_passwd (native or Docker).
Never touches a broker that is already listening: stop it first, or point
your existing broker at broker/mosquitto.conf + broker/certs/ yourself.

Usage (from the markaz folder):
    python broker_setup.py --generate-certs   # certs + ACL only
    python broker_setup.py                     # certs + passwords + start (Compose)
    python broker_setup.py --check             # verify existing provisioning
"""
from __future__ import annotations
import argparse
import ipaddress
import shutil
import socket
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path

from configure import ROOT, load

CERTS = ROOT / "broker" / "certs"
acl_path = ROOT / "broker" / "acl.conf"
passwords_path = ROOT / "broker" / "passwords"


def acl_text(device_user, ui_user):
    lines = [
        "# Least-privilege MQTT ACL. Everything not listed is denied.",
        "# Markaz device: publish its state/presence, subscribe only to requests.",
        f"user {device_user}",
        "topic write oued/v3/markaz/state",
        "topic write oued/v3/markaz/presence",
        "topic read oued/v3/markaz/request",
    ]
    lines += [
        "topic write oued/demo/markaz/state",
        "topic write oued/demo/markaz/presence",
        "topic read oued/demo/markaz/request",
    ]
    if device_user != "oued_lab":
        lines += [
            "# Legacy device username used by pre-TLS installs (same minimal rights).",
            "user oued_lab",
            "topic write oued/v3/markaz/state",
            "topic write oued/v3/markaz/presence",
            "topic read oued/v3/markaz/request",
            "topic write oued/demo/markaz/state",
            "topic write oued/demo/markaz/presence",
            "topic read oued/demo/markaz/request",
        ]
    lines += [
        "# Dashboard: reads state, publishes only requests.",
        f"user {ui_user}",
        "topic read oued/v3/markaz/state",
        "topic write oued/v3/markaz/request",
        "topic read oued/demo/markaz/state",
        "topic write oued/demo/markaz/request",
    ]
    return "\n".join(lines) + "\n"


def generate_certs(c, p):
    try:
        from cryptography import x509
        from cryptography.x509.oid import NameOID
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import rsa
    except ImportError as e:
        raise ValueError(
            "The 'cryptography' package is required to generate certificates "
            "(install the project requirements)."
        ) from e
    CERTS.mkdir(parents=True, exist_ok=True)
    now = datetime.now(timezone.utc)
    ca_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Oued Sentinel Local CA")])
    ca_cert = (
        x509.CertificateBuilder()
        .subject_name(ca_name).issuer_name(ca_name)
        .public_key(ca_key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(now - timedelta(days=1))
        .not_valid_after(now + timedelta(days=1825))
        .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
        .add_extension(x509.KeyUsage(
            digital_signature=False, content_commitment=False, key_encipherment=False,
            data_encipherment=False, key_agreement=False, key_cert_sign=True,
            crl_sign=True, encipher_only=False, decipher_only=False), critical=True)
        .add_extension(x509.SubjectKeyIdentifier.from_public_key(ca_key.public_key()), critical=False)
        .sign(ca_key, hashes.SHA256())
    )
    broker_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    sans = [x509.DNSName("localhost"), x509.IPAddress(ipaddress.ip_address("127.0.0.1"))]
    for host in (p.get("mqtt_host", ""), c.get("broker_host", "")):
        host = host.strip()
        if not host or host.lower() == "localhost":
            continue
        try:
            sans.append(x509.IPAddress(ipaddress.ip_address(host)))
        except ValueError:
            sans.append(x509.DNSName(host))
    seen, unique_sans = set(), []
    for san in sans:
        if san.value not in seen:
            seen.add(san.value)
            unique_sans.append(san)
    broker_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Oued Sentinel Broker")])
    broker_cert = (
        x509.CertificateBuilder()
        .subject_name(broker_name).issuer_name(ca_name)
        .public_key(broker_key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(now - timedelta(days=1))
        .not_valid_after(now + timedelta(days=825))
        .add_extension(x509.SubjectAlternativeName(unique_sans), critical=False)
        .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        .add_extension(x509.KeyUsage(
            digital_signature=True, content_commitment=False, key_encipherment=True,
            data_encipherment=False, key_agreement=False, key_cert_sign=False,
            crl_sign=False, encipher_only=False, decipher_only=False), critical=True)
        .add_extension(x509.ExtendedKeyUsage([x509.oid.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
        .sign(ca_key, hashes.SHA256())
    )

    def pem_key(key):
        return key.private_bytes(serialization.Encoding.PEM,
                                 serialization.PrivateFormat.PKCS8,
                                 serialization.NoEncryption())

    files = {
        "ca.key": pem_key(ca_key),
        "ca.crt": ca_cert.public_bytes(serialization.Encoding.PEM),
        "broker.key": pem_key(broker_key),
        "broker.crt": broker_cert.public_bytes(serialization.Encoding.PEM),
    }
    for name, data in files.items():
        path = CERTS / name
        path.write_bytes(data)
        if name.endswith(".key"):
            try:
                path.chmod(0o600)
            except OSError:
                pass
    acl_path.write_text(acl_text(c["mqtt_username"], c.get("mqtt_username_ui") or "oued_ui"), encoding="utf-8")
    print("Certificates written to broker/certs/ (ca.key + broker.key are private: back them up offline, never commit them).")


def verify_chain():
    from cryptography import x509
    from cryptography.hazmat.primitives.asymmetric import padding
    ca = x509.load_pem_x509_certificate((CERTS / "ca.crt").read_bytes())
    broker = x509.load_pem_x509_certificate((CERTS / "broker.crt").read_bytes())
    if broker.issuer != ca.subject:
        raise ValueError("Broker certificate issuer does not match the local CA.")
    ca.public_key().verify(broker.signature, broker.tbs_certificate_bytes,
                           padding.PKCS1v15(), broker.signature_hash_algorithm)
    return "CA -> broker certificate chain OK"


def init_passwords_native(c, p):
    exe = shutil.which("mosquitto_passwd")
    if not exe:
        candidates = [Path(r"C:\Program Files\mosquitto\mosquitto_passwd.exe")]
        exe = next((str(x) for x in candidates if x.is_file()), None)
    if not exe:
        return False
    plain = CERTS / "passwords.plain"
    users = [(c["mqtt_username"], p["mqtt_password"]),
             (c.get("mqtt_username_ui") or "oued_ui", p["mqtt_password_ui"])]
    if any(not pw for _, pw in users):
        raise ValueError("Both device and dashboard MQTT passwords are required.")
    plain.write_text("".join(f"{u}:{pw}\n" for u, pw in users), encoding="utf-8")
    try:
        subprocess.run([exe, "-U", str(plain)], check=True, capture_output=True, text=True)
        # mosquitto_passwd -U rewrites the file in place with hashed entries.
        passwords_path.write_bytes(plain.read_bytes())
    finally:
        plain.unlink(missing_ok=True)
    return True


def init_passwords_docker(c, p):
    if not shutil.which("docker"):
        return False
    users = [(c["mqtt_username"], p["mqtt_password"]),
             (c.get("mqtt_username_ui") or "oued_ui", p["mqtt_password_ui"])]
    payload = "".join(f"{u}:{pw}\n" for u, pw in users)
    # The compose service mounts broker/passwords read-only (and Docker turns a
    # missing bind source into a directory), so write the file through a
    # one-off container that mounts the broker folder read-write instead.
    if passwords_path.is_dir():
        shutil.rmtree(passwords_path)
    script = ("umask 077; cat > /work/passwords.new && "
              "mosquitto_passwd -U /work/passwords.new && "
              "chown mosquitto:mosquitto /work/passwords.new && "
              "mv /work/passwords.new /work/passwords")
    command = ["docker", "run", "--rm", "-i", "-v", f"{passwords_path.parent}:/work",
               "eclipse-mosquitto:2.0.22", "sh", "-c", script]
    result = subprocess.run(command, cwd=ROOT, input=payload, text=True)
    return result.returncode == 0 and passwords_path.is_file()


def listening(port):
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=1):
            return True
    except OSError:
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generate-certs", action="store_true", help="Only (re)generate certificates and the ACL.")
    parser.add_argument("--check", action="store_true", help="Verify existing certificates, ACL and password file.")
    args = parser.parse_args()
    c, p = load()
    if args.check:
        print(verify_chain())
        if not acl_path.is_file():
            raise ValueError("broker/acl.conf is missing.")
        if not passwords_path.is_file():
            print("broker/passwords not created yet (native/Compose provisioning pending).")
        print("Broker provisioning check passed.")
        return
    if listening(8883) or listening(1883):
        print("A broker is already listening. Keep using your existing broker; point it at "
              "broker/mosquitto.conf + broker/certs/ (TLS 8883) yourself, or stop it and re-run.")
        if not (CERTS / "ca.crt").is_file():
            generate_certs(c, p)
            print("Certificates generated for when you switch the broker to TLS.")
        return
    generate_certs(c, p)
    if args.generate_certs:
        print("Next: set mqtt_tls=true in Markaz configuration (the wizard does this) and restart the broker with broker/mosquitto.conf.")
        return
    if not init_passwords_native(c, p):
        if not init_passwords_docker(c, p):
            raise ValueError(
                "Password file not created: install Mosquitto (mosquitto_passwd) or Docker, or run "
                "mosquitto_passwd -U broker/passwords after writing 'user:password' lines yourself."
            )
        print("Broker passwords installed via Docker.")
        subprocess.run(["docker", "compose", "up", "-d", "broker"], cwd=ROOT, check=True)
    else:
        print("Broker passwords installed (native mosquitto_passwd).")
        print("Start the broker with broker/mosquitto.conf (TLS listener 8883), then configure_link.bat.")
    print("Done. The ESP32 embeds broker/certs/ca.crt via mqtt_ca_file at configure time.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as e:
        print("Broker setup not completed:", e, file=sys.stderr)
        raise SystemExit(1)
