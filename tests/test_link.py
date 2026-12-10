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

@pytest.fixture(scope="session")
def native(tmp_path_factory):
    candidates = [
        ROOT / "raqib/.pio/libdeps/raqib/ArduinoJson/src",
        ROOT / "markaz/firmware/.pio/libdeps/markaz/ArduinoJson/src",
        ROOT.parent / "markaz_reference/OUED_SENTINEL_Markaz_v3/firmware/.pio/libdeps/markaz/ArduinoJson/src",
    ]
    inc = next((p for p in candidates if p.is_dir()), None)
    assert inc is not None, "Install firmware dependencies first."
    binary = tmp_path_factory.mktemp("native_link") / "test"
    subprocess.run([
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-g",
        "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
        "-I" + str(inc), "-I" + str(ROOT / "raqib/include"),
        "-I" + str(ROOT / "markaz/firmware/include"),
        str(ROOT / "tests/native_link.cpp"), "-o", str(binary),
    ], check=True, capture_output=True, text=True)
    return binary

@pytest.mark.parametrize("mode", ["wire", "echo", "audio", "trend", "airtime"])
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
    assert module.airtime_seconds(c, 255) * 100 < 10

@pytest.mark.parametrize("band,frequency", [
    ("high", 433.92), ("low", 868), ("high", float("nan")),
    ("low", float("inf")), ("unknown", 868),
])
def test_mismatched_hardware_rejected(band, frequency):
    with pytest.raises(ValueError):
        link.make_profile(frequency, band)

@pytest.mark.parametrize("field,value", [
    ("spreading_factor", 7), ("crc", False), ("bandwidth_khz", 125), ("rain_sound_unit", "index"),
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

def test_write_pair_and_credential_separation(tmp_path):
    (tmp_path / "markaz").mkdir()
    shutil.copyfile(ROOT / "markaz/configure.py", tmp_path / "markaz/configure.py")
    module = link.load_markaz_module(tmp_path)
    profile = link.make_profile(868, "high")
    c = link.adapt_markaz(module.DEFAULTS, profile)
    private = dict(wifi_ssid="PRIVATE_SSID_TEST", wifi_password="PRIVATE_WIFI_PASSWORD_TEST",
                   mqtt_host="192.0.2.42", mqtt_password="PRIVATE_MQTT_PASSWORD_TEST",
                   haris_key_hex="12" * 32)
    link.write_pair(tmp_path, c, private, profile)
    assert link.check_pair(tmp_path)[0] == profile
    header = (tmp_path / "raqib/include/local_config.h").read_text()
    assert not any(value in header for value in private.values())
    c["broker_host"] = "localhost"  # PC connection is independent from ESP32 address
    link.write_pair(tmp_path, c, private, profile)
    assert list((tmp_path / "markaz/config").glob("*.bak"))
    header_path = tmp_path / "raqib/include/local_config.h"
    header_path.write_text(header + "// manual edit\n")
    with pytest.raises(ValueError):
        link.check_pair(tmp_path)

def test_four_field_compatibility_mode():
    module = link.load_markaz_module()
    profile = link.make_profile(868, "high", metadata=False)
    c = link.adapt_markaz(module.DEFAULTS, profile)
    assert c["allow_legacy_json"] and link.verify_pair(c, profile)
    assert "INCLUDE_METADATA = false" in link.render_raqib(profile)
