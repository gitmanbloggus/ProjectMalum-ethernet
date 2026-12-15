import shutil
import struct
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "malum-xlate"))
import inject_el1_shim as m  # noqa: E402


@unittest.skipUnless(shutil.which("aarch64-linux-gnu-as"), "needs aarch64-linux-gnu binutils")
class HwCryptTest(unittest.TestCase):
    def test_slots_branch_to_corecrypto(self):
        with TemporaryDirectory() as td:
            code = m.assemble_hw_crypt(Path(td))
        self.assertEqual(len(code), m.HW_CRYPT_SIZE)
        self.assertEqual(struct.unpack_from("<I", code, 0)[0], 0xD503245F)
        bls = {m.branch_target(m.HW_CRYPT_VA + o, struct.unpack_from("<I", code, o)[0])
               for o in range(0, len(code), 4)
               if struct.unpack_from("<I", code, o)[0] >> 26 == 0x25}
        self.assertEqual(bls, set(m.HW_CRYPT_CALLS.values()))


if __name__ == "__main__":
    unittest.main()
