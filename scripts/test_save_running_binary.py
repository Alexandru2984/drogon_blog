import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from save_running_binary import save_running_binary


class RollbackBinaryTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        root = Path(self.directory.name)
        self.binary = root / "blog"
        self.previous = root / "blog.prev"
        self.binary.write_bytes(b"new image")
        self.previous.write_bytes(b"previous image")
        # A non-existent PID simulates an inaccessible /proc/PID/exe.
        self.state = (2147483647, "invocation", str(self.binary))

    def test_verified_disk_image_can_be_saved(self):
        started = self.binary.stat().st_ctime_ns // 1000 + 1_000_000
        with patch("save_running_binary.service_state", return_value=self.state), patch(
            "save_running_binary.service_start_usec", return_value=started
        ):
            save_running_binary(self.binary, self.previous)
        self.assertEqual(self.previous.read_bytes(), b"new image")

    def test_image_changed_after_start_cannot_overwrite_rollback(self):
        started = self.binary.stat().st_ctime_ns // 1000 - 1_000_000
        with patch("save_running_binary.service_state", return_value=self.state), patch(
            "save_running_binary.service_start_usec", return_value=started
        ):
            with self.assertRaisesRegex(RuntimeError, "changed since service start"):
                save_running_binary(self.binary, self.previous)
        self.assertEqual(self.previous.read_bytes(), b"previous image")

    def test_changed_invocation_cannot_overwrite_rollback(self):
        started = self.binary.stat().st_ctime_ns // 1000 + 1_000_000
        changed = (2147483646, "new invocation", str(self.binary))
        with patch("save_running_binary.service_state", side_effect=[self.state, changed]), patch(
            "save_running_binary.service_start_usec", return_value=started
        ):
            with self.assertRaisesRegex(RuntimeError, "invocation changed"):
                save_running_binary(self.binary, self.previous)
        self.assertEqual(self.previous.read_bytes(), b"previous image")


if __name__ == "__main__":
    unittest.main()
