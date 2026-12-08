"""Hardware-free unit tests for the camera controller and entry point."""

import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src"))

from camera import Camera  # noqa: E402
from main import capture_from_config  # noqa: E402


class CameraTests(unittest.TestCase):
    def setUp(self):
        self.device = Mock()
        self.camera = Camera(
            width=640,
            height=480,
            image_format="RGB888",
            camera_factory=Mock(return_value=self.device),
            warmup_seconds=0,
        )

    def test_start_configures_and_starts_camera(self):
        self.camera.start()
        self.device.create_still_configuration.assert_called_once_with(
            main={"size": (640, 480), "format": "RGB888"}
        )
        self.device.configure.assert_called_once()
        self.device.start.assert_called_once()
        self.assertTrue(self.camera.started)

    def test_capture_creates_parent_and_writes_file(self):
        with TemporaryDirectory() as temporary_directory:
            destination = Path(temporary_directory) / "nested" / "image.jpg"
            self.camera.start()
            result = self.camera.capture(destination)
            self.assertEqual(result, destination)
            self.assertTrue(destination.parent.is_dir())
            self.device.capture_file.assert_called_once_with(str(destination))

    def test_capture_failure_is_reported(self):
        self.camera.start()
        self.device.capture_file.side_effect = OSError("disk error")
        with self.assertRaisesRegex(RuntimeError, "Could not capture image"):
            self.camera.capture("image.jpg")

    def test_start_failure_closes_partial_device(self):
        self.device.configure.side_effect = OSError("configuration error")
        with self.assertRaisesRegex(RuntimeError, "Could not initialize camera"):
            self.camera.start()
        self.device.close.assert_called_once()
        self.assertFalse(self.camera.started)
        self.assertIsNone(self.camera.camera)

    def test_stop_stops_and_closes(self):
        self.camera.start()
        self.camera.stop()
        self.device.stop.assert_called_once()
        self.device.close.assert_called_once()
        self.assertIsNone(self.camera.camera)
        self.assertFalse(self.camera.started)

    def test_stop_closes_even_if_device_stop_fails(self):
        self.camera.start()
        self.device.stop.side_effect = OSError("stop error")
        with self.assertRaisesRegex(RuntimeError, "release camera"):
            self.camera.stop()
        self.device.close.assert_called_once()


class EntryPointTests(unittest.TestCase):
    def test_configuration_drives_capture_and_closes_camera(self):
        with TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            config = root / "config" / "camera.yaml"
            config.parent.mkdir()
            config.write_text(
                "camera:\n  resolution:\n    width: 640\n    height: 480\n"
                "  format: RGB888\n  capture_directory: data/captures\n",
                encoding="utf-8",
            )
            fake = SimpleNamespace(capture=Mock(return_value=root / "out.jpg"))
            with patch("main.Camera") as camera_class:
                camera_class.return_value.__enter__.return_value = fake
                camera_class.return_value.__exit__.return_value = None
                result = capture_from_config(config)

            camera_class.assert_called_once_with(width=640, height=480, image_format="RGB888")
            fake.capture.assert_called_once_with(root / "data" / "captures" / "capture.jpg")
            self.assertEqual(result, root / "out.jpg")
            camera_class.return_value.__exit__.assert_called_once()


if __name__ == "__main__":
    unittest.main()
