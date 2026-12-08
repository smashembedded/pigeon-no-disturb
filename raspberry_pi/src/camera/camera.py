"""Picamera2 based image acquisition."""

from pathlib import Path
import time
from typing import Any


class Camera:
    """Manage the lifecycle and image capture of a Picamera2 camera.

    Picamera2 is imported lazily so this module and its unit tests can be used
    on systems without Raspberry Pi camera libraries installed.
    """

    def __init__(
        self,
        width: int = 640,
        height: int = 480,
        image_format: str = "RGB888",
        camera_factory: Any = None,
        warmup_seconds: float = 2.0,
    ) -> None:
        """Create a camera controller with the requested still configuration."""
        if width <= 0 or height <= 0:
            raise ValueError("Camera width and height must be positive")
        if not image_format:
            raise ValueError("Camera format must not be empty")

        self.width = width
        self.height = height
        self.image_format = image_format
        self._camera_factory = camera_factory
        self._warmup_seconds = warmup_seconds
        self.camera: Any = None
        self.started = False

    def start(self) -> None:
        """Initialize, configure, and start Picamera2."""
        if self.started:
            return

        try:
            factory = self._camera_factory
            if factory is None:
                from picamera2 import Picamera2

                factory = Picamera2

            self.camera = factory()
            config = self.camera.create_still_configuration(
                main={"size": (self.width, self.height), "format": self.image_format}
            )
            self.camera.configure(config)
            self.camera.start()
            if self._warmup_seconds > 0:
                time.sleep(self._warmup_seconds)
            self.started = True
        except Exception as exc:
            self._release_after_error()
            raise RuntimeError(f"Could not initialize camera: {exc}") from exc

    def capture(self, output_path: str | Path) -> Path:
        """Capture an image to ``output_path`` and return its path."""
        if not self.started or self.camera is None:
            raise RuntimeError("Camera is not running")

        output = Path(output_path)
        try:
            output.parent.mkdir(parents=True, exist_ok=True)
            self.camera.capture_file(str(output))
        except Exception as exc:
            raise RuntimeError(f"Could not capture image to {output}: {exc}") from exc
        return output

    def stop(self) -> None:
        """Stop the camera if running and always close its resources."""
        camera = self.camera
        self.camera = None
        was_started = self.started
        self.started = False
        if camera is None:
            return

        errors = []
        if was_started:
            try:
                camera.stop()
            except Exception as exc:  # still close even when stopping fails
                errors.append(exc)
        try:
            camera.close()
        except Exception as exc:
            errors.append(exc)
        if errors:
            raise RuntimeError(f"Could not cleanly release camera: {errors[0]}") from errors[0]

    def _release_after_error(self) -> None:
        """Best-effort cleanup after a partially completed start operation."""
        camera = self.camera
        self.camera = None
        self.started = False
        if camera is not None:
            try:
                camera.stop()
            except Exception:
                pass
            try:
                camera.close()
            except Exception:
                pass

    def __enter__(self) -> "Camera":
        """Start the camera and return this controller as a context manager."""
        self.start()
        return self

    def __exit__(self, exc_type: Any, exc: Any, traceback: Any) -> None:
        """Release camera resources when leaving a context manager."""
        self.stop()
