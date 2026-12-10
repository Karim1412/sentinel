"""Oued Sentinel Cyber Range: run the channel-security attack scenarios and
write a scoreboard (reports/cyber_range.md).

Each scenario is an existing automated test executed against the real
implementations (native C++ secure-frame pipeline, real Mosquitto broker
over TLS, real espsecure signing). Nothing here injects into production
firmware; attacks run in the host test harness and a loopback broker.

Usage (repo root, venv active):
    python security/run_cyber_range.py
"""
from __future__ import annotations
import re
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

SCENARIOS = [
    ("AES-GCM wire format matches OpenSSL (NIST/OpenSSL vectors)",
     "tests/test_link.py::test_gcm_vector_matches_openssl"),
    ("Forged LoRa frame / tampered ciphertext rejected",
     "tests/test_link.py::test_actual_cpp_sender_and_receiver[secure]"),
    ("Replayed telemetry + old epoch rejected, epoch persists reboot",
     "tests/test_link.py::test_actual_cpp_sender_and_receiver[wire]"),
    ("Harris alert forgery / wrong pairwise key / hello fingerprint rejected",
     "tests/test_link.py::test_actual_cpp_sender_and_receiver[secure]"),
    ("MQTT over TLS: forged snapshot rejected, valid snapshot accepted",
     "markaz/tests/test_mqtt_http.py::test_real_mqtt_tls_and_http"),
    ("Mosquitto ACL: unauthorized publish denied and logged",
     "tests/test_security.py::test_real_mosquitto_tls_acl"),
    ("Audit hash chain + Trust Receipt chain/signature verify",
     "markaz/tests/test_markaz.py::test_trust_receipt_chain_and_audit_hashes"),
    ("Firmware signing key generate/sign/verify roundtrip",
     "tests/test_security.py::test_firmware_signing_roundtrip"),
]


def classify(result):
    tail = (result.stdout or "") + (result.stderr or "")
    summary = ""
    for line in reversed(tail.splitlines()):
        if "passed" in line or "failed" in line or "error" in line or "skipped" in line:
            summary = line.strip()
            break
    if result.returncode == 0:
        if "skipped" in summary and "passed" not in summary:
            return "SKIPPED", summary or "environment lacks required tool"
        return "BLOCKED", summary or "passed"
    return "FAILED", summary or f"exit {result.returncode}"


def main():
    rows = []
    for label, node in SCENARIOS:
        cmd = [sys.executable, "-m", "pytest", "-q", node]
        print(f"[range] {label} ...", flush=True)
        result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        status, summary = classify(result)
        rows.append((label, status, summary))
        print(f"[range] -> {status}: {summary}", flush=True)
    blocked = sum(1 for _, s, _ in rows if s == "BLOCKED")
    failed = sum(1 for _, s, _ in rows if s == "FAILED")
    skipped = sum(1 for _, s, _ in rows if s == "SKIPPED")
    lines = [
        "# Oued Sentinel Cyber Range — scoreboard",
        "",
        f"Generated: {datetime.now(timezone.utc).isoformat()}",
        f"Python: {sys.version.split()[0]}",
        "",
        "| # | Attack scenario | Result | Evidence (pytest summary) |",
        "|---|---|---|---|",
    ]
    for index, (label, status, summary) in enumerate(rows, 1):
        lines.append(f"| {index} | {label} | **{status}** | {summary} |")
    lines += ["",
              f"**Blocked: {blocked} · Failed: {failed} · Skipped: {skipped}** of {len(rows)} scenarios.",
              "",
              "Scenarios run against the host test harness and a loopback broker; "
              "they do not transmit over LoRa or touch production firmware.",
              ""]
    out = ROOT / "reports" / "cyber_range.md"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(lines), encoding="utf-8")
    print(f"Scoreboard written to {out}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
