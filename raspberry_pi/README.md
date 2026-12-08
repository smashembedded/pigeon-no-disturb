# Raspberry Pi image acquisition

This independent implementation captures a single JPEG image with Picamera2.
It does not change or depend on the ESP32 firmware. The module lives in
`src/camera`; resolution, pixel format, and capture directory are set in
`config/camera.yaml`.

## Ubuntu: unit tests

The unit tests use a mock camera and do not import or require Picamera2:

```bash
cd raspberry_pi
python3 -m unittest discover -s tests -p 'test_camera.py' -v
```

The optional integration test is skipped unless explicitly enabled and needs a
Raspberry Pi with Picamera2 and a connected camera:

```bash
RUN_CAMERA_INTEGRATION=1 python3 -m unittest discover -s tests -p 'test_camera_integration.py' -v
```

## Raspberry Pi: synchronize and capture

From the repository root on Ubuntu, replace `pi@raspberrypi.local` with the
SSH destination for the Raspberry Pi:

```bash
rsync -av --delete raspberry_pi/ pi@raspberrypi.local:~/pigeon-no-disturb/raspberry_pi/
```

On Raspberry Pi OS, ensure Picamera2 is already available in the system Python
environment. No project packages need to be installed. Run the capture from
the module root:

```bash
cd ~/pigeon-no-disturb/raspberry_pi
python3 src/main.py
```

The resulting file is `raspberry_pi/data/captures/capture.jpg` on the Pi. Check
that it exists and is non-empty with:

```bash
test -s data/captures/capture.jpg && ls -lh data/captures/capture.jpg
```

The default image dimensions are 640 × 480 with `RGB888` capture configuration.
Pass `--config` to select another YAML file or `--output` to choose another
output path. The camera is started for the capture and stopped/closed through a
context manager even if capture raises an error.
