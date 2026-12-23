import struct
import sys
import unittest
from pathlib import Path
from unittest.mock import Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import ampcat


class Measurements(unittest.TestCase):
    def test_adc_block(self):
        dev = Mock()
        header = struct.pack('<IBBBBffff', 42, 6, 10, 1, 2, 100, 0.8, 0, 1)
        payload = header + struct.pack('<60H', *range(60))
        dev.cmd.return_value = payload
        block = ampcat.get_adc_block(dev)
        dev.cmd.assert_called_once_with(0x0f)
        self.assertEqual(block['blank'], 2)
        self.assertEqual(block['frames'][9], (54, 55, 56, 57, 58, 59))
        for invalid in (payload[:-1], payload[:4] + b'\x05' + payload[5:]):
            dev.cmd.return_value = invalid
            with self.assertRaises(ValueError):
                ampcat.get_adc_block(dev)

    def test_stream(self):
        header = struct.pack('<HHIHHHBB', 0xac01, 9, 500, 1000, 5128, 3303, 0, 10)
        base = header + struct.pack('<10i', *range(-5, 5)) + bytes([0x55] * 3)
        self.assertIsNone(ampcat.parse_stream_pkt(base)['settling'])
        self.assertIsNone(ampcat.parse_stream_pkt(base[:-1]))
        self.assertIsNone(ampcat.parse_stream_pkt(base + b'\x01'))
        p = ampcat.parse_stream_pkt(base + b'\x01\x02')
        self.assertEqual(p['ranges'], [1] * 10)
        self.assertEqual(p['samples_ua'][0], -0.5)
        self.assertEqual(p['settling'], [1] + [0] * 8 + [1])


if __name__ == '__main__':
    unittest.main()
