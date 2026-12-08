"""Command line entry point for a single camera capture."""

import argparse
from pathlib import Path

from camera import Camera


def load_config(config_path: Path) -> dict:
    """Load camera settings from a YAML configuration file."""
    with config_path.open("r", encoding="utf-8") as config_file:
        # This small config has a fixed, documented shape. Parse its scalar keys
        # directly so the Raspberry Pi implementation needs no YAML dependency.
        values = {}
        for line in config_file:
            if ":" not in line:
                continue
            key, value = line.strip().split(":", 1)
            if key in {"width", "height"}:
                values[key] = int(value.strip())
            elif key in {"format", "capture_directory"}:
                values[key] = value.strip()

    required = {"width", "height", "format", "capture_directory"}
    if not required.issubset(values):
        raise ValueError(f"Invalid camera configuration: {config_path}")
    return {
        "resolution": {"width": values["width"], "height": values["height"]},
        "format": values["format"],
        "capture_directory": values["capture_directory"],
    }


def capture_from_config(config_path: Path, output_path: Path | None = None) -> Path:
    """Capture one image using settings from ``config_path``."""
    settings = load_config(config_path)
    resolution = settings["resolution"]
    directory = Path(settings["capture_directory"])
    if not directory.is_absolute():
        directory = config_path.resolve().parent.parent / directory
    destination = output_path or directory / "capture.jpg"

    with Camera(
        width=int(resolution["width"]),
        height=int(resolution["height"]),
        image_format=str(settings["format"]),
    ) as camera:
        return camera.capture(destination)


def main() -> None:
    """Parse command line arguments and capture one image."""
    parser = argparse.ArgumentParser(description="Capture one image with Picamera2")
    parser.add_argument(
        "--config",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "config" / "camera.yaml",
        help="Path to camera YAML configuration",
    )
    parser.add_argument("--output", type=Path, help="Optional output image path")
    args = parser.parse_args()
    output = capture_from_config(args.config, args.output)
    print(f"Image captured: {output.resolve()} ({output.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
