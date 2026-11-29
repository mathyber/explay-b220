"""The actual editor, compiled for the host, including card failure recovery."""
import subprocess
import unittest

from tools.build_editor import build_host
from tools.setup_arm_toolchain import EXECUTABLE


@unittest.skipUnless(EXECUTABLE.exists(), 'Pinned compiler is not installed')
class EditorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.host = build_host()

    def test_editor(self):
        for case in ('roundtrip', 'input', 'navigation', 'limits', 'save',
                     'failure0', 'failure1', 'failure2', 'failure3', 'failure4',
                     'confirm', 'failed_exit', 'overwrite', 'browser', 'fonts', 'font_render',
                     'reader_md', 'reader_txt', 'stream_txt', 'stream_enc', 'stream_md', 'stream_index',
                     'stream_choice'):
            with self.subTest(case=case):
                result = subprocess.run([str(self.host), case], capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 0, result.stdout+result.stderr)
                self.assertEqual(result.stdout.strip(), 'OK')


if __name__ == '__main__':
    unittest.main()
