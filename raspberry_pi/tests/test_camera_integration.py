"""Optional integration test; requires Raspberry Pi OS and a real camera."""

import os
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from camera import Camera  # noqa: E402


@unittest.skipUnless(os.environ.get("RUN_CAMERA_INTEGRATION") == "1", "requires a real camera")
class CameraIntegrationTests(unittest.TestCase):
    def test_capture_creates_nonempty_image(self):
        with TemporaryDirectory() as temporary_directory:
            output = Path(temporary_directory) / "capture.jpg"
            with Camera(width=640, height=480, image_format="RGB888") as camera:
                camera.capture(output)
            self.assertTrue(output.is_file())
            self.assertGreater(output.stat().st_size, 0)


if __name__ == "__main__":
    unittest.main()
