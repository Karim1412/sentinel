import copy
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import configure_link as link

def select_compiler(workdir):
    """Pick a host C++ compiler that supports C++17 std::clamp (the engine
    needs it). Honors OUED_CXX, then g++, MinGW-w64 and clang++ names."""
    candidates = []
    if os.environ.get("OUED_CXX"):
        candidates.append(os.environ["OUED_CXX"])
    for name in ("g++", "x86_64-w64-mingw32-g++", "clang++"):
        found = shutil.which(name)
        if found and found not in candidates:
            candidates.append(found)
    probe = workdir / "probe.cpp"
    out = workdir / "probe"
    probe.write_text("#include <algorithm>\nint main(){return std::clamp(1,0,2)-1;}\n")
    for cxx in candidates:
        result = subprocess.run([cxx, "-std=c++17", str(probe), "-o", str(out)],
                                capture_output=True, text=True)
        if result.returncode == 0:
            return cxx
    raise AssertionError(
        "No C++17 host compiler found (g++ >= 7 required for std::clamp; "
        "set OUED_CXX to override). Tried: " + ", ".join(candidates or ["none on PATH"]))

def compile_native(sources, includes, defines, libs, workdir):
    cxx = select_compiler(workdir)
    binary = workdir / "test"
    base = [cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-g"]
    base += ["-D" + d for d in defines]
    base += ["-I" + str(p) for p in includes]
    base += [str(s) for s in sources] + list(libs) + ["-o", str(binary)]
    last_error = None
    # Prefer sanitizers where the toolchain supports them (Linux GCC/Clang);
    # MinGW-w64 typically cannot link libasan, so retry without them.
    flag_sets = [["-fsanitize=address,undefined", "-fno-omit-frame-pointer"], []]
    if os.environ.get("OUED_NO_SANITIZE"):
        flag_sets = [[]]
    for flags in flag_sets:
        result = subprocess.run(base + flags, capture_output=True, text=True)
        if result.returncode == 0:
            return binary
        last_error = result.stderr
    raise AssertionError(f"Native test compilation failed with {cxx}:\n{last_error}")

@pytest.fixture(scope="session")
def native(tmp_path_factory):
    candidates = [
        ROOT / "raqib/.pio/libdeps/raqib/ArduinoJson/src",
        ROOT / "markaz/firmware/.pio/libdeps/markaz/ArduinoJson/src",
        ROOT.parent / "markaz_reference/OUED_SENTINEL_Markaz_v3/firmware/.pio/libdeps/markaz/ArduinoJson/src",
    ]
    inc = next((p for p in candidates if p.is_dir()), None)
    assert inc is not None, "Install firmware dependencies first."
    workdir = tmp_path_factory.mktemp("native_link")
    return compile_native(
        [ROOT / "tests/native_link.cpp", ROOT / "tests/secure_crypto_host.cpp"],
        [inc, ROOT / "raqib/include", ROOT / "markaz/firmware/include"],
        [], [], workdir)

@pytest.mark.parametrize("mode", ["wire", "secure", "echo", "audio", "trend", "airtime"])
def test_actual_cpp_sender_and_receiver(native, mode):
    result = subprocess.run([str(native), mode], text=True, capture_output=True,
                            env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    assert result.returncode == 0, result.stdout + result.stderr
    assert "PASS " + mode in result.stdout
    if mode == "trend":
        p = json.loads(result.stdout.splitlines()[0])
        assert p["raw"]["water_level"] == 78
        assert p["water"]["level_cm"] == 22
        assert p["rain"]["rainfall_mm_h"] is None
        assert p["water"]["uses_rainfall_intensity"] is False

@pytest.mark.parametrize("band,frequency", [("low", 433.92), ("low", 470.0), ("high", 868.0), ("high", 915.0)])
def test_shared_hardware_profiles(band, frequency):
    module = link.load_markaz_module()
    profile = link.make_profile(frequency, band)
    c = link.adapt_markaz(module.DEFAULTS, profile)
    module.validate(c)
    assert link.verify_pair(c, profile)
    assert c["water_unit"] == "distance_cm" and c["sensor_datum_cm"] is None
    assert c["rain_sound_unit"] == "dbfs"
    assert c["radio_confirmed"] and not c["test_mode"] and not c["haris_enabled"]
    assert c["expected_interval_seconds"] * 3 <= c["stale_seconds"]
    # Largest secure frame on the link: 11-byte header + 20-byte alert payload + 16-byte GCM tag.
    assert module.airtime_seconds(c, 11 + 20 + 16) * 100 < 10

@pytest.mark.parametrize("band,frequency", [
    ("high", 433.92), ("low", 868), ("high", float("nan")),
    ("low", float("inf")), ("unknown", 868),
])
def test_mismatched_hardware_rejected(band, frequency):
    with pytest.raises(ValueError):
        link.make_profile(frequency, band)

@pytest.mark.parametrize("field,value", [
    ("spreading_factor", 9), ("crc", False), ("bandwidth_khz", 250), ("rain_sound_unit", "index"),
    ("water_unit", "depth_cm"), ("test_mode", True), ("frequency_mhz", 915),
    ("allow_legacy_json", True),
])
def test_config_drift_rejected(field, value):
    module = link.load_markaz_module()
    profile = link.make_profile(868, "high")
    c = link.adapt_markaz(module.DEFAULTS, profile)
    c[field] = value
    with pytest.raises(ValueError):
        link.verify_pair(c, profile)

def test_old_calibration_and_network_settings():
    module = link.load_markaz_module()
    old = copy.deepcopy(module.DEFAULTS)
    old.update(test_mode=True, water_unit="depth_cm", sensor_datum_cm=90,
               warning_cm=20, high_warning_cm=30, urgent_cm=40, overflow_cm=50,
               rain_dry=0, rain_wet=100, sound_quiet=10, sound_strong=90,
               broker_host="10.0.0.2", mqtt_username="existing_user")
    c = link.adapt_markaz(old, link.make_profile(868, "high"))
    assert all(c[k] is None for k in ("sensor_datum_cm", "overflow_cm", "rain_dry", "sound_quiet"))
    assert c["broker_host"] == "10.0.0.2" and c["mqtt_username"] == "existing_user"
    assert old["test_mode"] is True and old["overflow_cm"] == 50  # input not mutated

def _dummy_ca(tmp_path):
    certs = tmp_path / "markaz/broker/certs"
    certs.mkdir(parents=True, exist_ok=True)
    (certs / "ca.crt").write_text("-----BEGIN CERTIFICATE-----\ndummy-test-ca\n-----END CERTIFICATE-----\n")

def test_write_pair_and_credential_separation(tmp_path):
    (tmp_path / "markaz").mkdir()
    _dummy_ca(tmp_path)
    shutil.copyfile(ROOT / "markaz/configure.py", tmp_path / "markaz/configure.py")
    module = link.load_markaz_module(tmp_path)
    profile = link.make_profile(868, "high")
    c = link.adapt_markaz(module.DEFAULTS, profile)
    private = dict(wifi_ssid="PRIVATE_SSID_TEST", wifi_password="PRIVATE_WIFI_PASSWORD_TEST",
                   mqtt_host="192.0.2.42", mqtt_password="PRIVATE_MQTT_PASSWORD_TEST",
                   mqtt_password_ui="PRIVATE_UI_PASSWORD_TEST",
                   link_key_hex="34" * 16, haris_key_hex="56" * 16)
    link.write_pair(tmp_path, c, private, profile)
    assert link.check_pair(tmp_path)[0] == profile
    header = (tmp_path / "raqib/include/local_config.h").read_text()
    # Raqib holds only its pairwise link key: no network credentials at all,
    # and not the Markaz-Harris key (neither hex nor decimal byte form).
    assert not any(value in header for value in private.values()
                   if value not in (private["link_key_hex"],))
    assert ",".join(str(b) for b in bytes.fromhex(private["haris_key_hex"])) not in header
    assert "LINK_KEY[16]" in header and "52,52" in header  # 0x34 = 52 decimal
    markaz_header = (tmp_path / "markaz/firmware/include/local_config.h").read_text()
    assert "LINK_KEY_WITH_RAQIB" in markaz_header and "LINK_KEY_WITH_HARRIS" in markaz_header
    assert "MQTT_TLS=true" in markaz_header and "MQTT_PORT=8883" in markaz_header or "8883" in markaz_header
    haris_header = (tmp_path / "markaz/firmware/include/haris_local_config.h").read_text()
    assert ",".join(str(b) for b in bytes.fromhex(private["haris_key_hex"])) in haris_header
    assert "PRIVATE_SSID_TEST" not in haris_header and "PRIVATE_MQTT_PASSWORD_TEST" not in haris_header
    assert ",".join(str(b) for b in bytes.fromhex(private["link_key_hex"])) not in haris_header
    c["broker_host"] = "localhost"  # PC connection is independent from ESP32 address
    link.write_pair(tmp_path, c, private, profile)
    assert list((tmp_path / "markaz/config").glob("*.bak"))
    header_path = tmp_path / "raqib/include/local_config.h"
    header_path.write_text(header + "// manual edit\n")
    with pytest.raises(ValueError):
        link.check_pair(tmp_path)

def test_legacy_json_radio_mode_removed():
    module = link.load_markaz_module()
    profile = link.make_profile(868, "high", metadata=False)
    c = link.adapt_markaz(module.DEFAULTS, profile)
    assert c["allow_legacy_json"] is False and link.verify_pair(c, profile)
    rendered = link.render_raqib(profile, "34" * 16)
    assert "INCLUDE_METADATA" not in rendered
    c["allow_legacy_json"] = True
    with pytest.raises(ValueError):
        link.verify_pair(c, profile)

def test_key_rotation(tmp_path):
    (tmp_path / "markaz").mkdir()
    _dummy_ca(tmp_path)
    shutil.copyfile(ROOT / "markaz/configure.py", tmp_path / "markaz/configure.py")
    module = link.load_markaz_module(tmp_path)
    profile = link.make_profile(868, "high")
    c = link.adapt_markaz(module.DEFAULTS, profile)
    private = dict(wifi_ssid="S", wifi_password="W", mqtt_host="192.0.2.42",
                   mqtt_password="D", mqtt_password_ui="U",
                   link_key_hex="34" * 16, haris_key_hex="56" * 16)
    first = link.write_pair(tmp_path, c, private, profile)
    second = link.write_pair(tmp_path, c, first, profile, rotate_keys=True)
    assert second["link_key_hex"] != first["link_key_hex"]
    assert second["haris_key_hex"] != first["haris_key_hex"]
    assert second["link_key_hex"] != second["haris_key_hex"]
    link.check_pair(tmp_path)

def test_secure_copies_are_identical():
    import hashlib
    def digest(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()
    assert digest(ROOT / "raqib/include/secure_frame.h") == digest(ROOT / "markaz/firmware/include/secure_frame.h")
    assert digest(ROOT / "raqib/src/secure_crypto.cpp") == digest(ROOT / "markaz/firmware/src/secure_crypto.cpp")

def test_gcm_vector_matches_openssl(native):
    crypto = pytest.importorskip("cryptography")
    from cryptography.hazmat.primitives.ciphers.aead import AESGCM
    output = subprocess.run([str(native), "vector"], text=True, capture_output=True)
    assert output.returncode == 0, output.stderr
    fields = dict(line.split("=", 1) for line in output.stdout.splitlines() if "=" in line)
    key = bytes(range(16))
    nonce = bytes.fromhex(fields["NONCE"])
    aad = bytes.fromhex(fields["FRAME"])[:11]
    plain = bytes(range(16))
    expected = AESGCM(key).encrypt(nonce, plain, aad)
    assert fields["CT"] == expected[:16].hex()
    assert fields["TAG"] == expected[16:24].hex()  # slide: 8-byte telemetry tag (truncated GCM tag)
    assert len(bytes.fromhex(fields["FRAME"])) == 11 + 16 + 8  # 35-byte secure frame
