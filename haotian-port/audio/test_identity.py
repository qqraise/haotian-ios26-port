#!/usr/bin/env python3
"""Host check that the audio identity shim matches the 23G90 D27AP system image.

The D27AP (iPhone14,7) device tree in the supplied 26.6.2/23G90 IPSW has
/product/product-id c495d34c...cb1f and /product/audio/acoustic-id 8008
(0x1f48).  The 23G90 MobileGestalt product table maps that product-id to
product type 0x557f4651, and the system image ships /Library/Audio/Tunings/AID8008.
A D84AP/8023 identity makes VirtualAudio fail with "Could not construct" because
AID8023 is absent, so changing the shim back makes system routing fail again.
"""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parent


class TestAudioIdentity(unittest.TestCase):
    def test_identity_matches_d27ap_system_image(self):
        source = (ROOT / 'audio_identity.c').read_text()
        required = [
            '"iPhone14,7"',
            '"D27AP"',
            '"iPhone 14"',
            '"annibale: audio identity: iPhone14,7 / D27AP / MG 0x557f4651 ready\\n"',
            '"annibale: audio config: donor AcousticID 8008 enabled\\n"',
            'return 0x557f4651U; /* iPhone14,7 / D27AP, 23G90 table record */',
            'const unsigned char aid[] = {0x48, 0x1f, 0, 0}; /* little-endian 8008 */',
            'int aid = 8008;',
            'if (acoustic_question(key)) return 8008;',
            'return copy_identity("iPhone14,7", out, length);',
            'return copy_identity("D27AP", out, length);',
        ]
        for text in required:
            self.assertIn(text, source, text)
        for stale in ('8023', 'D84AP', 'iPhone16,2', 'af4ede83', 'iPhone 15 Pro Max'):
            self.assertNotIn(stale, source, stale)

    def test_artwork_probe_expects_iphone_14(self):
        probe = (ROOT / 'artwork_probe.c').read_text()
        self.assertIn('!strcmp(text,"iPhone 14")', probe)
        self.assertNotIn('iPhone 15 Pro Max', probe)


if __name__ == '__main__':
    unittest.main()
