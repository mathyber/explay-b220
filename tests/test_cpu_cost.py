import json
import unittest

from emulator import cpu_cost
from emulator.board import ROOT


class CpuCostTests(unittest.TestCase):
    def test_features_of_common_instructions(self):
        f = lambda code, address, thumb: cpu_cost.features(bytes.fromhex(code), address, thumb)[0]
        # Thumb add in RAM: one fetch.
        self.assertEqual(f('1c40', 0x04000000, True), {'fetch_thumb_ram': 1.0})
        # Thumb ldr from the literal pool in NOR: data read from flash, one internal cycle.
        self.assertEqual(f('4801', 0x100000, True), {'fetch_thumb_flash': 1.0, 'data_flash': 2.0, 'internal': 1.0})
        # ARMv4T Thumb BL: prefix is a plain fetch, the second half refills the pipeline.
        self.assertEqual(cpu_cost.features(bytes.fromhex('f000'), 0x100000, True), ({'fetch_thumb_flash': 1.0}, 2))
        self.assertEqual(f('f800', 0x100002, True), {'fetch_thumb_flash': 3.0})
        # ARM ldmia r1!, {r3, r4, ip, lr} in NOR: 4 words of RAM data.
        self.assertEqual(f('e8b15018', 0x6a18c8, False), {'fetch_arm_flash': 1.0, 'data_ram': 8.0, 'internal': 1.0})
        # ARM umull: long multiply.
        self.assertEqual(f('e0821493', 0x04000000, False), {'fetch_arm_ram': 1.0, 'internal': 5.0})
        # Backward conditional branch counts as taken.
        self.assertEqual(f('1afffffe', 0x04000000, False), {'fetch_arm_ram': 3.0})

    def test_profile_weights_and_missing_regions_fall_back_to_ram(self):
        cpu = json.loads((ROOT/'emulator/profiles/b220-l7a.json').read_text(encoding='utf-8'))['cpu']
        weights = cpu_cost.parameters(cpu['cost'])
        self.assertGreater(cpu['cycles_per_ms'], 0)
        for place in cpu_cost.REGIONS:
            for mode in ('thumb', 'arm'):
                self.assertGreaterEqual(weights[f'fetch_{mode}_{place}'], 1)
        self.assertEqual(weights['data_sram'], cpu['cost'].get('data_sram', cpu['cost']['data_ram']))


if __name__ == '__main__':
    unittest.main()
