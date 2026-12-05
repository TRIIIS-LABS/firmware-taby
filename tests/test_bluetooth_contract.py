"""Everything a USB Taby does, over Bluetooth (1.4.4, the full contract), off-device.

The desktop writes one command to characteristic 0002 and reads one reply on
0003: the USB reply with "TABY:" dropped and "OK " put in front when it has no
OK/ERR word of its own. 0008 says what the Taby can do with USB INFO's key
names; 0009 is the face's latest gesture as GESTURE_SIGNAL reports it.

tests/host/ble_commands_driver.c links firmware/main/taby_ble_commands.c, built
with AddressSanitizer and UndefinedBehaviorSanitizer where the compiler has
them, so a write past a buffer aborts the driver.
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
SOURCES = [ROOT / "tests/host/ble_commands_driver.c", MAIN / "taby_ble_commands.c"]
FLAGS = ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-g", "-O1", "-fno-omit-frame-pointer",
         f"-I{ROOT / 'tests/host/stubs'}", f"-I{MAIN}"]
SANITIZERS = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all"]

# USB INFO's capabilities on a 1.64 board running 1.4.4, in INFO's order.
USB_CAPABILITIES = ["info", "diag", "logs", "brightness", "display_orientation", "display_orientation_auto",
                    "transport_default", "reusable_ui", "touch", "gesture", "wifi_setup",
                    "unsupported_animation", "clear", "eye_motion", "season", "voice_motion", "bluetooth_v2",
                    "bluetooth_off"]
PETERS = dict(device_id="taby_0b92d3e80ee246d744e54c8b", firmware_version="1.4.4", assets_version="0.4.1",
              hardware_target="amoled-1.64", display_shape="rectangle")
# The contract's own example for 0008 (CONTRACT.md §2), which the app side tests against.
CONTRACT_ABILITIES = (
    '{"schema":"taby_ble_abilities_v1","device_id":"taby_0b92d3e80ee246d744e54c8b","firmware_version":"1.4.4",'
    '"assets_version":"0.4.1","hardware_target":"amoled-1.64","display_shape":"rectangle","capabilities":['
    '"brightness","display_orientation","display_orientation_auto","transport_default","reusable_ui","touch",'
    '"gesture","unsupported_animation","clear","eye_motion","season","voice_motion","bluetooth_v2",'
    '"bluetooth_off"]}')


def hexed(text):
    if text is None:
        return "~"
    return text.encode().hex() or "-"


def strict_object(raw):
    """A JSON object whose keys appear once each, in the order written."""
    def pairs(items):
        keys = [key for key, _ in items]
        if len(keys) != len(set(keys)):
            raise AssertionError(f"duplicate keys in {raw!r}")
        return dict(items)
    return json.loads(raw, object_pairs_hook=pairs)


class BluetoothContractTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = os.environ.get("CC") or shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
        if not compiler:
            raise unittest.SkipTest("A C compiler is needed to test the Bluetooth contract off-device")
        cls.build = Path(tempfile.mkdtemp(prefix="taby-bluetooth-contract-"))
        cls.driver = cls.build / "ble_commands_driver"
        base = [compiler, *FLAGS, "-o", str(cls.driver), *map(str, SOURCES)]
        built = subprocess.run(base[:1] + SANITIZERS + base[1:], capture_output=True, text=True)
        if built.returncode != 0:
            built = subprocess.run(base, capture_output=True, text=True)
        if built.returncode != 0:
            raise AssertionError(f"host build of the Bluetooth contract failed:\n{built.stderr}")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.build, ignore_errors=True)

    def run_lines(self, lines):
        result = subprocess.run([str(self.driver)], input="".join(f"{line}\n" for line in lines).encode(),
                                capture_output=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
        got = [json.loads(line) for line in result.stdout.decode().splitlines()]
        for entry in got:
            if "payload" in entry:
                self.assertTrue(entry["terminated"], "the buffer must end where the payload ends")
                entry["text"] = bytes.fromhex(entry["payload"]).decode()
        return got

    def one(self, line):
        return self.run_lines([line])[0]

    def kinds(self, commands):
        return [entry["kind"] for entry in self.run_lines([f"kind {hexed(c)}" for c in commands])]

    def abilities(self, room=481, capabilities=USB_CAPABILITIES, **fields):
        values = {**PETERS, **fields}
        args = " ".join(hexed(values[k]) for k in
                        ("device_id", "firmware_version", "assets_version", "hardware_target", "display_shape"))
        caps = " ".join(hexed(c) for c in capabilities)
        return self.one(f"abilities {args} {room} {len(capabilities)} {caps}".rstrip())

    # Commands ---------------------------------------------------------------

    def test_every_contract_command_goes_where_the_contract_says(self):
        cases = {
            "idle_01_loop": "DISPLAY", "working_in>working_loop": "DISPLAY", "S": "DISPLAY",
            "UI/choice_2?taby_choice:LEFT OR RIGHT|LEFT|RIGHT": "UI",
            "BRIGHTNESS 60": "BRIGHTNESS", "BRIGHTNESS?": "BRIGHTNESS", "BRIGHTNESS": "BRIGHTNESS",
            "DISPLAY_ORIENTATION?": "ORIENTATION", "DISPLAY_ORIENTATION auto": "ORIENTATION",
            "EYE_MOTION calm": "EYE_MOTION", "EYE_MOTION?": "EYE_MOTION",
            "SEASON christmas hat 43200": "SEASON", "SEASON off": "SEASON", "SEASON?": "SEASON",
            "VOICE_MOTION 7 0 0 aAA": "VOICE_MOTION",
            "GESTURE_SIGNAL": "GESTURE_SIGNAL", "CHOICE_SIGNAL": "CHOICE_SIGNAL", "PING": "PING",
            "TRANSPORT_DEFAULT usb": "BLUETOOTH_OFF", "TRANSPORT_DEFAULT  usb ": "BLUETOOTH_OFF",
            "TRANSPORT_DEFAULT bluetooth": "BLUETOOTH_KEEP", "TRANSPORT_MODE bluetooth": "BLUETOOTH_KEEP",
            "TRANSPORT_DEFAULT wifi": "USB_ONLY", "TRANSPORT_MODE usb": "USB_ONLY", "TRANSPORT_DEFAULT": "USB_ONLY",
            "INFO": "USB_ONLY", "DIAG": "USB_ONLY", "LOGS 20": "USB_ONLY", "WIFI_FORGET home": "USB_ONLY",
            "PROVISION {}": "USB_ONLY", "CLAIM x": "USB_ONLY", "FACTORY_RESET": "USB_ONLY",
            "ONBOARDING_RESET": "USB_ONLY", "SETUP_INFO": "USB_ONLY", "TOUCH_SIGNAL": "USB_ONLY",
            # Near misses stay clip ids, as they always were.
            "BRIGHTNESSX": "DISPLAY", "PINGS": "DISPLAY", "VOICE_MOTION": "DISPLAY", "INFOX": "DISPLAY",
            "SEASONAL": "DISPLAY", "": "DISPLAY",
        }
        for command, kind in zip(cases, self.kinds(cases)):
            with self.subTest(command=command):
                self.assertEqual(kind, cases[command])

    def test_an_unsupported_command_names_its_first_word(self):
        for command, word in (("WIFI_FORGET home", "WIFI_FORGET"), ("INFO", "INFO"), ("DIAG?", "DIAG"),
                              ("TRANSPORT_DEFAULT wifi", "TRANSPORT_DEFAULT")):
            with self.subTest(command=command):
                self.assertEqual(self.one(f"word {hexed(command)} 40")["text"], word)
                reply = self.one(f"err {hexed('unsupported_command')} {hexed(word)} 201")["text"]
                self.assertEqual(reply, f"ERR unsupported_command {word}")

    # Replies ----------------------------------------------------------------

    def test_replies_are_usb_replies_without_the_prefix(self):
        # USB prints these with cJSON, unformatted, in this key order (taby_usb_serial.c).
        usb = {
            "BRIGHTNESS": ("brightness 60 153 201", '{"percent":60,"raw":153}'),
            "EYE_MOTION": (f"eye {hexed('calm')} 201 3 {hexed('normal')} {hexed('calm')} {hexed('still')}",
                           '{"mode":"calm","modes":["normal","calm","still"]}'),
            "SEASON": (f"season {hexed('christmas')} {hexed('hat')} 43200 43200 201",
                       '{"season":"christmas","look":"hat","seconds_left":43200,"max_seconds":43200}'),
            "GESTURE_SIGNAL": ("gesture 7 2 201", '{"signal":7,"gesture":"hold_start"}'),
            "CHOICE_SIGNAL": (f"choicesig 3 {hexed('choice_1')} 201", '{"signal":3,"selection":"choice_1"}'),
        }
        for word, (line, json_text) in usb.items():
            with self.subTest(word=word):
                body = self.one(line)["text"]
                self.assertEqual(body, json_text)
                strict_object(body)
                reply = self.one(f"ok {hexed(word)} {hexed(body)} 201")["text"]
                self.assertEqual(reply, f"OK {word} {json_text}")
                self.assertLessEqual(len(reply), 200)
        self.assertEqual(self.one(f"ok {hexed('VOICE_MOTION')} ~ 201")["text"], "OK VOICE_MOTION")
        self.assertEqual(self.one(f"ok {hexed('PONG')} - 201")["text"], "OK PONG")
        self.assertEqual(self.one(f"err {hexed('runtime_unavailable')} {hexed('VOICE_MOTION')} 201")["text"],
                         "ERR runtime_unavailable VOICE_MOTION")

    def test_season_off_and_every_gesture_read_as_usb_says_them(self):
        off = self.one(f"season {hexed('off')} {hexed('off')} 0 43200 201")["text"]
        self.assertEqual(strict_object(off), {"season": "off", "look": "off", "seconds_left": 0, "max_seconds": 43200})
        names = ["none", "tap", "hold_start", "hold_end", "none"]
        got = self.run_lines([f"gesture 4294967295 {g} 64" for g in range(5)])
        for gesture, entry in enumerate(got):
            with self.subTest(gesture=gesture):
                self.assertEqual(strict_object(entry["text"]), {"signal": 4294967295, "gesture": names[gesture]})

    def test_a_reply_too_long_for_one_notify_is_no_reply_never_a_cut_one(self):
        long_json = '{"x":"' + "y" * 300 + '"}'
        self.assertEqual(self.one(f"ok {hexed('SEASON')} {hexed(long_json)} 1024")["length"], 0)
        body = hexed('{"percent":60,"raw":153}')
        whole = self.one(f"ok {hexed('BRIGHTNESS')} {body} 201")
        for room in range(0, whole["length"] + 2):
            got = self.one(f"ok {hexed('BRIGHTNESS')} {body} {room}")
            if room > whole["length"]:
                self.assertEqual(got["text"], whole["text"])
            else:
                self.assertEqual((got["length"], got["text"]), (0, ""))

    def test_a_reply_word_with_quotes_or_controls_is_no_reply(self):
        for word in ("", 'SE"ASON', "SEA\\SON", "SEA\nSON"):
            with self.subTest(word=word):
                self.assertEqual(self.one(f"ok {hexed(word)} ~ 201")["length"], 0)

    # 0008 abilities ----------------------------------------------------------

    def test_abilities_say_what_usb_info_says_with_its_key_names(self):
        got = self.abilities()
        self.assertEqual(got["text"], CONTRACT_ABILITIES)
        abilities = strict_object(got["text"])
        self.assertEqual(list(abilities), ["schema", "device_id", "firmware_version", "assets_version",
                                           "hardware_target", "display_shape", "capabilities"])
        self.assertEqual(abilities["capabilities"],
                         [c for c in USB_CAPABILITIES if c not in ("info", "diag", "logs", "wifi_setup")])
        for capability in ("voice_motion", "eye_motion", "season", "gesture", "brightness", "bluetooth_v2",
                           "bluetooth_off"):
            self.assertIn(capability, abilities["capabilities"])

    def test_usb_serial_only_capabilities_are_left_out_and_nothing_else(self):
        got = self.run_lines([f"offered {hexed(c)}" for c in USB_CAPABILITIES + ["future_thing"]])
        offered = {c for c, entry in zip(USB_CAPABILITIES + ["future_thing"], got) if entry["offered"]}
        self.assertEqual(set(USB_CAPABILITIES + ["future_thing"]) - offered, {"info", "diag", "logs", "wifi_setup"})

    def test_abilities_fit_one_long_read_even_with_room_to_grow(self):
        # Today 421 bytes for Peter's Taby; three more capabilities still fit.
        self.assertEqual(self.abilities()["length"], 421)
        many = USB_CAPABILITIES + ["future_one", "future_two", "future_three"]
        got = self.abilities(capabilities=many)
        self.assertGreater(got["length"], 421)
        self.assertLessEqual(got["length"], 480)
        too_many = self.abilities(capabilities=many + [f"another_long_capability_name_{n}" for n in range(10)])
        self.assertEqual(too_many["length"], 0, "over 480 bytes is no payload, never a cut one")

    def test_abilities_with_too_little_room_are_no_payload_never_cut(self):
        whole = self.abilities()
        for room in range(whole["length"] - 3, whole["length"] + 3):
            got = self.abilities(room=room)
            if room > whole["length"]:
                self.assertEqual(got["text"], whole["text"])
            else:
                self.assertEqual((got["length"], got["text"]), (0, ""))

    def test_an_unprintable_fact_is_no_payload(self):
        for field, value in (("device_id", ""), ("device_id", 'ta"by'), ("firmware_version", ""),
                             ("hardware_target", "amoled\\1.64"), ("display_shape", "rect\nangle")):
            with self.subTest(field=field, value=value):
                self.assertEqual(self.abilities(**{field: value})["length"], 0)
        # A Taby without a pack says so with an empty version, as INFO does.
        self.assertEqual(strict_object(self.abilities(assets_version="")["text"])["assets_version"], "")

    # Advertising name -----------------------------------------------------------

    def test_the_advertised_name_lets_the_app_pick_the_taby_it_just_turned_on(self):
        self.assertEqual(self.one(f"name {hexed('taby_0b92d3e80ee246d744e54c8b')} 32")["text"], "Taby e54c8b")
        self.assertEqual(self.one(f"name {hexed('abc')} 32")["text"], "Taby abc")
        self.assertEqual(self.one("name - 32")["text"], "Taby")
        self.assertEqual(self.one("name ~ 32")["text"], "Taby")

    # The GATT table -------------------------------------------------------------

    def test_the_gatt_table_keeps_old_handles_and_adds_0008_and_0009_after_them(self):
        source = (MAIN / "taby_ble_transport.c").read_text()
        uuid_byte = {name: int(byte, 16) for name, byte in re.findall(
            r"k_taby_(\w+)_uuid =\s*BLE_UUID128_INIT\((0x[0-9A-Fa-f]{2})", source)}
        table = source[source.index("k_gatt_services[] = {"):]
        table = table[:table.index("{0},\n        },\n    },")]
        order = re.findall(r"\.uuid = &k_taby_(\w+)_uuid\.u", table)
        self.assertEqual([uuid_byte[name] for name in order], list(range(1, 10)))
        self.assertIn("BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,\n                .val_handle = &s_gesture_value_handle",
                      table)


if __name__ == "__main__":
    unittest.main()
