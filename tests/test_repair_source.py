"""Tests for layout-driven ECNVM repair-source maintenance."""

import importlib.util
from pathlib import Path
import tempfile
from unittest.mock import Mock, patch
import unittest


BRIDGE_PATH = Path(__file__).resolve().parents[1] / "platform_flash_bridge.py"
SPEC = importlib.util.spec_from_file_location("gd32h77x_repair_source_bridge", BRIDGE_PATH)
bridge = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(bridge)


class RepairSourceTests(unittest.TestCase):
    def _report(self, required=True):
        return {
            "layout": {
                "devices": [{
                    "id": "internal_ecnvm",
                    "region": "ECNVM",
                    "cpu_base": 0x08200000,
                    "capacity_bytes": 0x780000,
                    "erase_bytes": 0x1000,
                    "swd_erase_bytes": 0x10000,
                    "swd_program_bytes": 32,
                }],
                "cnvm_repair_source": {
                    "base": 0x08700000,
                    "size": 0x00020000,
                    "required_disabled": required,
                },
            },
        }

    def test_plan_uses_layout_fields(self):
        plan = bridge._repair_source_plan(self._report())
        self.assertEqual(plan["base"], 0x08700000)
        self.assertEqual(plan["size"], 0x00020000)
        self.assertEqual(plan["erase_bytes"], 0x1000)

    def test_plan_skips_when_not_required(self):
        self.assertIsNone(bridge._repair_source_plan(self._report(False)))
        self.assertIsNone(bridge._repair_source_plan({"layout": {}}))

    def test_dfu_erase_verifies_blank(self):
        protocol = Mock()
        protocol.read.return_value = b"\xFF" * 0x20000
        with patch.object(bridge, "_dfuse_module") as module:
            module.return_value.erase_plan.return_value = [0x08700000, 0x08710000]
            plan = bridge._erase_repair_source_dfu(protocol, self._report())
        self.assertEqual(plan["size"], 0x20000)
        self.assertEqual(protocol.erase.call_count, 2)
        protocol.read.assert_called_once_with(0x08700000, 0x20000)

    def test_dfu_erase_rejects_non_blank_readback(self):
        protocol = Mock()
        protocol.read.return_value = b"\x00" * 0x20000
        with patch.object(bridge, "_dfuse_module") as module:
            module.return_value.erase_plan.return_value = [0x08700000]
            with self.assertRaisesRegex(RuntimeError, "verification failed"):
                bridge._erase_repair_source_dfu(protocol, self._report())

    def test_swd_erase_verifies_blank(self):
        calls = []

        def fake_run_pyocd(command, _logger, _cwd, _env):
            calls.append(command)
            if "savemem" in command[-1]:
                filename = command[-1].split(maxsplit=3)[3]
                self.assertEqual(filename, "repair-source-readback.bin")
                path = Path(_cwd) / filename
                path.write_bytes(b"\xFF" * 0x20000)
            return 0, ""

        with tempfile.TemporaryDirectory() as temp, \
             patch.object(bridge, "_run_pyocd", side_effect=fake_run_pyocd):
            plan = bridge._erase_repair_source_swd(
                ["pyocd"], [], "pack", "GD32H77EIW", "5000000", "probe",
                Path(temp), {}, self._report())
        self.assertEqual(plan["size"], 0x20000)
        self.assertEqual(len(calls), 2)
        self.assertIn("0x08700000", " ".join(calls[0]))

    def test_uart_rejects_unimplemented_repair_erase(self):
        with patch.object(bridge, "_uart_isp_module") as module:
            with self.assertRaisesRegex(ValueError, "use SWD or DFU"):
                bridge._flash_uart(
                    {}, self._report(), None, Path("image.bin"), [],
                    "/dev/ttyUSB0", None, 0x08000000, 0x080E0000,
                    0x000E0000, {"erase_bytes": 0x10000}, None)
        module.assert_not_called()


if __name__ == "__main__":
    unittest.main()
