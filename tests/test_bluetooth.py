"""The Bluetooth handshake the desktop app finishes (protocol 2, `bluetooth_v2`), off-device.

The desktop's helper reads characteristic 0007 and accepts exactly
{"protocol":2,"deviceId":...,"firmwareVersion":...}: deviceId matching
^[a-zA-Z0-9._:-]{1,120}$ and the same id it names the Taby by over USB, the
version 1 to 80 characters. It then reads 0006 as exactly
{"signal":<count>,"choice":"left"|"right"|"none"}.

tests/host/ble_payload_driver.c links firmware/main/taby_ble_payload.c and
taby_build_info.c, built with AddressSanitizer and UndefinedBehaviorSanitizer
where the compiler has them, so a write past the buffer aborts the driver.
"""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MAIN = ROOT / "firmware/main"
SOURCES = [ROOT / "tests/host/ble_payload_driver.c"] + [MAIN / name for name in (
    "taby_ble_payload.c", "taby_build_info.c")]
FLAGS = ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-g", "-O1", "-fno-omit-frame-pointer",
         f"-I{ROOT / 'tests/host/stubs'}", f"-I{MAIN}"]
SANITIZERS = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
DEVICE_ID = re.compile(r"[a-zA-Z0-9._:-]{1,120}")


def desktop_usb_id(device_id):
    """How the desktop names a USB Taby from INFO's device_id (safeIdentifier)."""
    return re.sub(r"[^a-zA-Z0-9._:-]+", "-", device_id)[:120]


def strict_object(raw):
    """A JSON object whose keys appear once each, as the desktop's strict schema needs."""
    def pairs(items):
        keys = [key for key, _ in items]
        if len(keys) != len(set(keys)):
            raise AssertionError(f"duplicate keys in {raw!r}")
        return dict(items)
    return json.loads(raw, object_pairs_hook=pairs)


class BluetoothPayloadTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
        if not compiler:
            raise unittest.SkipTest("A C compiler is needed to test the Bluetooth payloads off-device")
        cls.build = Path(tempfile.mkdtemp(prefix="taby-bluetooth-"))
        cls.driver = cls.build / "ble_payload_driver"
        base = [compiler, *FLAGS, "-o", str(cls.driver), *map(str, SOURCES)]
        built = subprocess.run(base[:1] + SANITIZERS + base[1:], capture_output=True, text=True)
        if built.returncode != 0:
            built = subprocess.run(base, capture_output=True, text=True)
        if built.returncode != 0:
            raise AssertionError(f"host build of the Bluetooth payloads failed:\n{built.stderr}")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.build, ignore_errors=True)

    def run_driver(self, mode, lines=()):
        result = subprocess.run([str(self.driver), mode], input="".join(f"{line}\n" for line in lines).encode(),
                                capture_output=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
        got = [json.loads(line) for line in result.stdout.decode().splitlines()]
        for entry in got:
            self.assertTrue(entry["terminated"], "the buffer must end where the payload ends")
            entry["text"] = bytes.fromhex(entry["payload"]).decode()
        return got

    def info(self, device_id, version, room=192):
        hexed = lambda text: text.encode().hex() or "-"
        return self.run_driver("info", [f"{hexed(device_id)} {hexed(version)} {room}"])[0]

    def test_this_build_names_itself_as_the_desktop_reads_it(self):
        got = self.run_driver("shipped")[0]
        info = strict_object(got["text"])
        self.assertEqual(set(info), {"protocol", "deviceId", "firmwareVersion"})
        self.assertIs(type(info["protocol"]), int)
        self.assertEqual(info["protocol"], 2)
        self.assertEqual(info["deviceId"], "taby_a0f262e49588")
        source = (MAIN / "taby_build_info.c").read_text()
        self.assertEqual(info["firmwareVersion"], re.search(r'TABY_FIRMWARE_VERSION = "([^"]+)"', source)[1])

    def test_the_id_is_the_one_the_desktop_names_the_usb_taby_by(self):
        for device_id in ("taby_a0f262e49588", "A0:F2:62:E4:95:88", "taby-1.64_x", "taby a0 f2",
                          'a"b\\c', "café 1", "!!!", "x" * 31):
            with self.subTest(device_id=device_id):
                info = strict_object(self.info(device_id, "1.4.4")["text"])
                self.assertEqual(info["deviceId"], desktop_usb_id(device_id))
                self.assertRegex(info["deviceId"], DEVICE_ID)

    def test_no_id_or_an_unreadable_version_is_no_payload(self):
        for device_id, version in (("", "1.4.4"), ("taby_a0", ""), ("taby_a0", '1.4"4'),
                                   ("taby_a0", "1.4\\4"), ("taby_a0", "1.4\n"), ("taby_a0", "v" * 81)):
            with self.subTest(device_id=device_id, version=version):
                self.assertEqual(self.info(device_id, version)["length"], 0)
        self.assertEqual(strict_object(self.info("taby_a0", "v" * 80)["text"])["firmwareVersion"], "v" * 80)

    def test_too_little_room_is_no_payload_never_a_cut_one(self):
        whole = self.info("taby_a0f262e49588", "1.4.4")
        lines = [f"{'taby_a0f262e49588'.encode().hex()} {'1.4.4'.encode().hex()} {room}"
                 for room in range(0, whole["length"] + 3)]
        for got in self.run_driver("info", lines):
            if got["room"] > whole["length"]:
                self.assertEqual(got["text"], whole["text"])
            else:
                self.assertEqual((got["length"], got["text"]), (0, ""))

    def test_the_choice_reads_as_the_desktop_maps_usb_choice_signal(self):
        # 0 none, 1 choice_1, 2 choice_2, 3 action (taby_reusable_ui.h)
        cases = [(0, 0, "none"), (1, 1, "left"), (2, 2, "right"), (3, 3, "none"), (4294967295, 2, "right")]
        got = self.run_driver("choice", [f"{signal} {selection} 64" for signal, selection, _ in cases])
        for (signal, _, choice), entry in zip(cases, got):
            with self.subTest(signal=signal, choice=choice):
                state = strict_object(entry["text"])
                self.assertEqual(state, {"signal": signal, "choice": choice})
                self.assertIs(type(state["signal"]), int)

    def test_a_choice_with_too_little_room_is_no_payload(self):
        whole = self.run_driver("choice", ["4294967295 1 64"])[0]
        got = self.run_driver("choice", [f"4294967295 1 {room}" for room in range(0, whole["length"] + 2)])
        for entry in got:
            if entry["room"] > whole["length"]:
                self.assertEqual(entry["text"], whole["text"])
            else:
                self.assertEqual((entry["length"], entry["text"]), (0, ""))


if __name__ == "__main__":
    unittest.main()
